#include "magiclink_execution.h"
#ifdef ESP_PLATFORM
#define magiclink_rtt_start magiclink_rtt_start_local
#define magiclink_rtt_stop magiclink_rtt_stop_local
#define magiclink_rtt_found magiclink_rtt_found_local
#define magiclink_rtt_channel_mask magiclink_rtt_channel_mask_local
#define magiclink_rtt_set_channels magiclink_rtt_set_channels_local
#define magiclink_rtt_poll magiclink_rtt_poll_local
#endif
/* MagicLink integration for the MIT-licensed Black Magic RTT poller. */
#include "magiclink_debug.h"
#include "magiclink_rtt.h"
#include "sdkconfig.h"
#ifdef CONFIG_MAGICLINK_BMD_EXPERIMENTAL
#include "exception.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gdb_main.h"
#include "gdb_main_farpatch.h"
#include "general.h"
#include "rtt.h"
#include "rtt_validation.h"
#include "target_internal.h"
#include <string.h>

static struct gdb_wifi_instance api_context = {.magic = 0x55239912, .sock = -1, .is_shutting_down = true};
static uint32_t fixed_address, search_start, search_end, cursor, expected_epoch;
static magiclink_rtt_callback_t sink;
static void *sink_context;
static bool active;
static uint32_t channel_mask, selected_mask;
/* Channels whose descriptors were already validated during discovery since the
 * last set_channels()/start()/stop(). Only those may be polled upstream. */
static uint32_t validated_mask;
static const uint8_t ident[16] = "SEGGER RTT";

static bool in_ram(target_s *t, uint32_t address, size_t length) {
  if (!length || (uint64_t)address + length > UINT64_C(0x100000000))
    return false;
  for (const target_ram_s *r = t->ram; r; r = r->next)
    if (address >= r->start && (uint64_t)address + length <= (uint64_t)r->start + r->length)
      return true;
  return false;
}
/* Called on the same snapshot which the upstream poller consumes. Aligned
 * reads may touch at most three bytes on either side of the buffer. */
bool magiclink_rtt_channel_valid(target_s *t, const rtt_channel_s *c) {
  if (!magiclink_rtt_buffer_valid(c->buf_addr, c->buf_size, c->head, c->tail))
    return false;
  uint32_t begin = c->buf_addr & ~3U;
  uint64_t end = ((uint64_t)c->buf_addr + c->buf_size + 3U) & ~UINT64_C(3);
  return end <= UINT32_MAX && in_ram(t, begin, (size_t)(end - begin));
}
static bool candidate(target_s *t, uint32_t addr) {
  uint32_t header[6];
  if ((addr & 3U) || !in_ram(t, addr, sizeof(header)) || target_mem32_read(t, header, addr, sizeof(header)))
    return false;
  if (!magiclink_rtt_header_valid(header))
    return false;
  size_t bytes = (header[4] + header[5]) * sizeof(rtt_channel_s);
  if (!in_ram(t, addr, sizeof(header) + bytes))
    return false;
  rtt_channel_s channels[2] = {0};
  const uint32_t count = header[4] < 2 ? header[4] : (header[4] ? 2 : 0);
  if (target_mem32_read(t, channels, addr + sizeof(header), count * sizeof(channels[0])))
    return false;
  uint32_t ok_mask = 0, dirty_mask = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (!(selected_mask & (1U << i)) || (!channels[i].buf_addr && !channels[i].buf_size))
      continue;
    if (magiclink_rtt_channel_valid(t, &channels[i]))
      ok_mask |= 1U << i;
    else if (channels[i].buf_addr || channels[i].buf_size)
      dirty_mask |= 1U << i;
  }
  if (dirty_mask)
    return false;
  channel_mask = ok_mask;
  validated_mask = ok_mask;
  memset(rtt_channel, 0, sizeof(rtt_channel));
  memcpy(rtt_channel, channels, count * sizeof(channels[0]));
  rtt_magiclink_set_control_block(addr, header);
  return true;
}
uint32_t rtt_write(uint32_t channel, const char *buf, uint32_t len) {
  if (sink && channel < 2)
    sink(channel, (const uint8_t *)buf, len, sink_context);
  return len;
}
int32_t rtt_getchar(uint32_t channel) {
  (void)channel;
  return -1;
}
bool rtt_nodata(uint32_t channel) {
  (void)channel;
  return true;
}

esp_err_t magiclink_rtt_start(uint32_t fixed_cb, uint32_t ram_start, uint32_t ram_end, uint32_t epoch,
                              magiclink_rtt_callback_t callback, void *context) {
  if (!callback || ((ram_start || ram_end) && (ram_start >= ram_end || (uint64_t)ram_end - ram_start > 1048576 ||
                                               (ram_start & 3U) || (ram_end & 3U))))
    return ESP_ERR_INVALID_ARG;
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  bmp_core_lock();
  magiclink_debug_status_t status = magiclink_debug_status();
  if (!cur_target || !status.target_connected || status.target_epoch != epoch || cur_target->flash_mode) {
    bmp_core_unlock();
    return ESP_ERR_INVALID_STATE;
  }
  if (!ram_start && !ram_end) {
    for (const target_ram_s *r = cur_target->ram; r; r = r->next) {
      if (r->start == 0x20000000U && r->length >= 24 && r->length <= 1048576 &&
          (uint64_t)r->start + r->length <= UINT32_MAX) {
        ram_start = r->start;
        ram_end = (r->start + r->length) & ~3U;
        break;
      }
    }
    if (!ram_end) {
      bmp_core_unlock();
      return ESP_ERR_NOT_SUPPORTED;
    }
  }
  if (!in_ram(cur_target, ram_start, ram_end - ram_start)) {
    bmp_core_unlock();
    return ESP_ERR_INVALID_ARG;
  }
  fixed_address = fixed_cb;
  search_start = ram_start;
  search_end = ram_end;
  cursor = ram_start;
  expected_epoch = epoch;
  channel_mask = 0;
  selected_mask = 3;
  validated_mask = 0;
  sink = callback;
  sink_context = context;
  active = true;
  rtt_enabled = true;
  rtt_found = false;
  rtt_auto_channel = false;
  memset(rtt_channel_enabled, 0, sizeof(rtt_channel_enabled));
  rtt_channel_enabled[0] = rtt_channel_enabled[1] = true;
  rtt_min_poll_ms = 8;
  rtt_max_poll_ms = 100;
  rtt_max_poll_errs = 1;
  bmp_core_unlock();
  return ESP_OK;
}
void magiclink_rtt_stop(void) {
  if (!magiclink_debug_status().backend_available)
    return;
  bmp_core_lock();
  active = false;
  rtt_enabled = false;
  rtt_found = false;
  channel_mask = 0;
  validated_mask = 0;
  sink = NULL;
  sink_context = NULL;
  bmp_core_unlock();
}
bool magiclink_rtt_found(void) {
  if (!magiclink_debug_status().backend_available)
    return false;
  bmp_core_lock();
  bool found = active && rtt_found;
  bmp_core_unlock();
  return found;
}
esp_err_t magiclink_rtt_set_channels(uint32_t mask) {
  if (!mask || (mask & ~3U))
    return ESP_ERR_INVALID_ARG;
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  bmp_core_lock();
  if (!active) {
    bmp_core_unlock();
    return ESP_ERR_INVALID_STATE;
  }
  selected_mask = mask;
  rtt_channel_enabled[0] = (mask & 1U) != 0;
  rtt_channel_enabled[1] = (mask & 2U) != 0;
  /* Revalidate newly enabled descriptors before consuming them. */
  rtt_found = false;
  channel_mask = 0;
  validated_mask = 0;
  bmp_core_unlock();
  return ESP_OK;
}
uint32_t magiclink_rtt_channel_mask(void) {
  if (!magiclink_debug_status().backend_available)
    return 0;
  bmp_core_lock();
  uint32_t mask = active && rtt_found ? channel_mask & selected_mask : 0;
  bmp_core_unlock();
  return mask;
}
esp_err_t magiclink_rtt_poll(void) {
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  exception_s *exception_ptr = NULL;
  void *old_exception = pvTaskGetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX);
  void *old_gdb = pvTaskGetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX);
  bmp_core_lock();
  vTaskSetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX, &exception_ptr);
  vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, &api_context);
  volatile esp_err_t result = ESP_FAIL;
  TRY(EXCEPTION_ALL) {
    magiclink_debug_status_t status = magiclink_debug_status();
    if (!active || !status.target_connected || status.target_epoch != expected_epoch || !cur_target ||
        cur_target->flash_mode) {
      active = false;
      rtt_enabled = false;
      rtt_found = false;
      result = ESP_ERR_INVALID_STATE;
    } else {
      if (!rtt_found) {
        /* Re-entering discovery (including the implicit restart inside
         * poll_rtt after an error) must revalidate the selected channels. */
        validated_mask = 0;
        if (fixed_address)
          candidate(cur_target, fixed_address);
        /* Search bounded chunks; retain only a cursor, never target data. */
        if (!rtt_found) {
          uint32_t end = cursor + 512U;
          if (end < cursor || end > search_end)
            end = search_end;
          uint8_t chunk[512 + 16];
          size_t n = end - cursor;
          if (end < search_end)
            n += (search_end - end < 16 ? search_end - end : 16);
          if (in_ram(cur_target, cursor, n) && !target_mem32_read(cur_target, chunk, cursor, n)) {
            for (size_t off = 0; off < end - cursor && off + sizeof(ident) <= n; off += 4U)
              if (!memcmp(chunk + off, ident, sizeof(ident)) && candidate(cur_target, cursor + off))
                break;
          }
          cursor = end == search_end ? search_start : end;
        }
      }
      if (rtt_found) {
        /* Channels not yet validated by discovery stay masked out of the
         * upstream poller, which writes a channel's tail back as soon as it
         * has data. */
        uint32_t old_mask = selected_mask;
        selected_mask &= validated_mask;
        uint32_t checked = 0;
        poll_rtt_masked(cur_target, &checked);
        selected_mask = old_mask;
        /* Channels the poller actually revalidated on this snapshot keep
         * their identity; any that dropped out are not polled again until a
         * new discovery validates them. */
        validated_mask = rtt_found ? (checked & selected_mask) : 0;
        if (!rtt_found)
          channel_mask = 0;
        else
          channel_mask &= validated_mask;
      }
      if (!rtt_enabled) {
        rtt_enabled = true;
        rtt_found = false;
        validated_mask = 0;
      }
      result = ESP_OK;
    }
  }
  CATCH() {
  default:
    rtt_found = false;
    result = ESP_FAIL;
  }
  vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, old_gdb);
  vTaskSetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX, old_exception);
  bmp_core_unlock();
  return result;
}
#else
esp_err_t magiclink_rtt_start(uint32_t a, uint32_t b, uint32_t c, uint32_t d, magiclink_rtt_callback_t e, void *f) {
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  (void)e;
  (void)f;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_rtt_poll(void) { return ESP_ERR_NOT_SUPPORTED; }
void magiclink_rtt_stop(void) {}
bool magiclink_rtt_found(void) { return false; }
uint32_t magiclink_rtt_channel_mask(void) { return 0; }
esp_err_t magiclink_rtt_set_channels(uint32_t mask) {
  (void)mask;
  return ESP_ERR_NOT_SUPPORTED;
}
#endif

#ifdef ESP_PLATFORM
#undef magiclink_rtt_start
#undef magiclink_rtt_stop
#undef magiclink_rtt_found
#undef magiclink_rtt_channel_mask
#undef magiclink_rtt_set_channels
#undef magiclink_rtt_poll
typedef struct {
  uint32_t fixed_cb;
  uint32_t ram_start;
  uint32_t ram_end;
  uint32_t epoch;
  magiclink_rtt_callback_t callback;
  void *context;
  esp_err_t result;
} magiclink_rtt_start_args_t;
static void magiclink_rtt_start_dispatch(void *context) {
  magiclink_rtt_start_args_t *a = context;
  a->result = magiclink_rtt_start_local(a->fixed_cb, a->ram_start, a->ram_end, a->epoch, a->callback, a->context);
}
esp_err_t magiclink_rtt_start(uint32_t fixed_cb, uint32_t ram_start, uint32_t ram_end, uint32_t epoch,
                              magiclink_rtt_callback_t callback, void *context) {
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  magiclink_rtt_start_args_t a = {fixed_cb, ram_start, ram_end, epoch, callback, context, ESP_FAIL};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_start_dispatch, &a);
  return error == ESP_OK ? a.result : error;
}
typedef struct {
  int unused;
} magiclink_rtt_stop_args_t;
static void magiclink_rtt_stop_dispatch(void *context) {
  (void)context;
  magiclink_rtt_stop_local();
}
void magiclink_rtt_stop(void) {
  magiclink_rtt_stop_args_t a = {0};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_stop_dispatch, &a);
  (void)error;
}
typedef struct {
  int unused;
  bool result;
} magiclink_rtt_found_args_t;
static void magiclink_rtt_found_dispatch(void *context) {
  magiclink_rtt_found_args_t *a = context;
  a->result = magiclink_rtt_found_local();
}
bool magiclink_rtt_found(void) {
  magiclink_rtt_found_args_t a = {0};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_found_dispatch, &a);
  return error == ESP_OK ? a.result : 0;
}
typedef struct {
  int unused;
  uint32_t result;
} magiclink_rtt_channel_mask_args_t;
static void magiclink_rtt_channel_mask_dispatch(void *context) {
  magiclink_rtt_channel_mask_args_t *a = context;
  a->result = magiclink_rtt_channel_mask_local();
}
uint32_t magiclink_rtt_channel_mask(void) {
  magiclink_rtt_channel_mask_args_t a = {0};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_channel_mask_dispatch, &a);
  return error == ESP_OK ? a.result : 0;
}
typedef struct {
  uint32_t mask;
  esp_err_t result;
} magiclink_rtt_set_channels_args_t;
static void magiclink_rtt_set_channels_dispatch(void *context) {
  magiclink_rtt_set_channels_args_t *a = context;
  a->result = magiclink_rtt_set_channels_local(a->mask);
}
esp_err_t magiclink_rtt_set_channels(uint32_t mask) {
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  magiclink_rtt_set_channels_args_t a = {mask, ESP_FAIL};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_set_channels_dispatch, &a);
  return error == ESP_OK ? a.result : error;
}
typedef struct {
  int unused;
  esp_err_t result;
} magiclink_rtt_poll_args_t;
static void magiclink_rtt_poll_dispatch(void *context) {
  magiclink_rtt_poll_args_t *a = context;
  a->result = magiclink_rtt_poll_local();
}
esp_err_t magiclink_rtt_poll(void) {
  if (!magiclink_debug_status().backend_available)
    return ESP_ERR_NOT_SUPPORTED;
  magiclink_rtt_poll_args_t a = {0};
  esp_err_t error = magiclink_bmp_execute(magiclink_rtt_poll_dispatch, &a);
  return error == ESP_OK ? a.result : error;
}
#endif
