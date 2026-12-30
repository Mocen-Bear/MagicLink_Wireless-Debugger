#include "magiclink_execution.h"
#ifdef ESP_PLATFORM
#define magiclink_debug_flash_geometry magiclink_debug_flash_geometry_local
#define magiclink_debug_flash_sector magiclink_debug_flash_sector_local
#define magiclink_debug_ram_contains magiclink_debug_ram_contains_local
#endif
/* MagicLink adapter for the Farpatch Black Magic port. */
#include "cortexm.h"
#include "driver/gpio.h"
#include "exception.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gdb_main.h"
#include "gdb_main_farpatch.h"
#include "general.h"
#include "magiclink_debug.h"
#include "magiclink_execution.h"
#include "target_internal.h"

extern target_controller_s gdb_controller;
extern void bmp_core_init(void);
extern void gdb_net_task(void *);
extern void magiclink_debug_backend_state(bool, bool, bool);
extern bool magiclink_bmd_flash_flush(target_s *);
extern bool magiclink_bmd_flash_end(target_s *, bool);
static bool ready;
static struct gdb_wifi_instance api_context = {
    .magic = 0x55239912,
    .sock = -1,
    .is_shutting_down = true,
};

esp_err_t magiclink_bmd_init(void) {
#if CONFIG_MAGICLINK_SWCLK_GPIO < 0 || CONFIG_MAGICLINK_SWDIO_GPIO < 0
  return ESP_OK;
#else
  const int clk = CONFIG_MAGICLINK_SWCLK_GPIO, io = CONFIG_MAGICLINK_SWDIO_GPIO;
  if (ready)
    return ESP_OK;
  if (clk < 0 || io < 0 || clk == io || !GPIO_IS_VALID_OUTPUT_GPIO(clk) || !GPIO_IS_VALID_OUTPUT_GPIO(io))
    return ESP_OK; /* Explicitly unconfigured; do not drive any GPIO. */
#if CONFIG_FREERTOS_THREAD_LOCAL_STORAGE_POINTERS < 3
  return ESP_ERR_NOT_SUPPORTED;
#endif
  gpio_config_t pins = {.pin_bit_mask = (1ULL << clk) | (1ULL << io),
                        .mode = GPIO_MODE_INPUT_OUTPUT,
                        .pull_up_en = GPIO_PULLUP_DISABLE,
                        .pull_down_en = GPIO_PULLDOWN_DISABLE,
                        .intr_type = GPIO_INTR_DISABLE};
  esp_err_t result = gpio_config(&pins);
  if (result != ESP_OK)
    return result;
  esp_err_t executor = magiclink_bmp_executor_init();
  if (executor != ESP_OK)
    return executor;
  bmp_core_init();
  if (xTaskCreatePinnedToCore(gdb_net_task, "magiclink_gdb", 6144, NULL, 4, NULL, MAGICLINK_BMP_CORE) != pdPASS) {
    gpio_set_direction(clk, GPIO_MODE_INPUT);
    gpio_set_direction(io, GPIO_MODE_INPUT);
    return ESP_ERR_NO_MEM;
  }
  ready = true;
  magiclink_debug_backend_state(true, false, false);
  return ESP_OK;
#endif
}

typedef enum {
  OP_CONNECT,
  OP_DISCONNECT,
  OP_RUNNING,
  OP_HALT,
  OP_RESUME,
  OP_RESET,
  OP_READ,
  OP_WRITE,
  OP_FLASH_BEGIN,
  OP_FLASH_ERASE,
  OP_FLASH_WRITE,
  OP_FLASH_FLUSH,
  OP_FLASH_FINISH,
  OP_FLASH_ABORT
} operation_t;
static void find_f407(size_t index, target_s *target, void *context) {
  (void)index;
  target_s **found = context;
  if (!*found && target->part_id == 0x413)
    *found = target;
}
static bool s_swd_found;
static bool s_f407_found;
bool magiclink_bmd_connect_diag(void) { return s_swd_found; }
bool magiclink_bmd_connect_diag_has_f407(void) { return s_f407_found; }
static esp_err_t invoke_local(operation_t op, uint32_t address, void *data, size_t length) {
  if (!ready)
    return ESP_ERR_NOT_SUPPORTED;
  if (op == OP_RUNNING && !data)
    return ESP_ERR_INVALID_ARG;
  if ((op == OP_READ || op == OP_WRITE || op == OP_FLASH_WRITE) &&
      (!data || !length || (uint64_t)address + length > UINT64_C(0x100000000)))
    return ESP_ERR_INVALID_ARG;
  /* Farpatch's exception and packet contexts are per task. An API caller has
   * no socket; its dummy packet context discards upstream diagnostic output. */
  exception_s *exception_ptr = NULL;
  void *old_exception = pvTaskGetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX);
  void *old_gdb = pvTaskGetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX);
  bmp_core_lock();
  vTaskSetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX, &exception_ptr);
  vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, &api_context);
  volatile esp_err_t result = ESP_FAIL;
  TRY(EXCEPTION_ALL) {
    if (op == OP_CONNECT) {
      if (cur_target)
        result = ESP_OK; /* Already connected: make repeated connect idempotent. */
      else {
        s_swd_found = adiv5_swd_scan();
        s_f407_found = false;
        if (s_swd_found) {
          target_s *f407 = NULL;
          target_foreach(find_f407, &f407);
          s_f407_found = f407 != NULL;
          if (!f407)
            result = ESP_ERR_NOT_SUPPORTED;
          else if ((cur_target = target_attach(f407, &gdb_controller))) {
            magiclink_debug_backend_state(true, true, true);
            result = ESP_OK;
          }
        }
      }
    } else if (!cur_target)
      result = op == OP_DISCONNECT ? ESP_OK : ESP_ERR_INVALID_STATE;
    else if (op == OP_DISCONNECT) {
      if (cur_target->flash_mode)
        result = ESP_ERR_INVALID_STATE;
      else if (target_detach_preserve(cur_target)) {
        cur_target = NULL;
        gdb_target_running = false;
        target_list_free();
        magiclink_debug_backend_state(true, false, true);
        result = ESP_OK;
      } else {
        /* Cleanup can be partial even when the transport reports an error. */
        magiclink_debug_backend_state(true, true, true);
      }
    } else if (op == OP_READ)
      result = target_mem32_read(cur_target, data, address, length) ? ESP_FAIL : ESP_OK;
    else if (op == OP_WRITE)
      result = target_mem32_write(cur_target, address, data, length) ? ESP_FAIL : ESP_OK;
    else if (op == OP_HALT) {
      target_addr64_t watch;
      target_halt_request(cur_target);
      target_halt_reason_e state = TARGET_HALT_RUNNING;
      for (unsigned i = 0; i < 100 && state == TARGET_HALT_RUNNING; ++i) {
        platform_delay(10);
        state = target_halt_poll(cur_target, &watch);
      }
      if (state != TARGET_HALT_RUNNING && state != TARGET_HALT_ERROR) {
        gdb_target_running = false;
        result = ESP_OK;
      }
    } else if (op == OP_RESUME) {
      target_halt_resume(cur_target, false);
      if (!target_check_error(cur_target)) {
        gdb_target_running = true;
        result = ESP_OK;
      }
    } else if (op == OP_RESET) {
      target_reset(cur_target);
      if (!target_check_error(cur_target)) {
        gdb_target_running = false;
        magiclink_debug_backend_state(true, true, true);
        result = ESP_OK;
      } else
        magiclink_debug_backend_state(true, false, true);
    } else if (op == OP_RUNNING) {
      target_addr64_t watch;
      target_halt_reason_e state = target_halt_poll(cur_target, &watch);
      if (state == TARGET_HALT_ERROR)
        result = ESP_FAIL;
      else {
        *(bool *)data = state == TARGET_HALT_RUNNING;
        result = ESP_OK;
      }
    } else if (cur_target->part_id != 0x413 || !cur_target->flash)
      result = ESP_ERR_NOT_SUPPORTED;
    else if (op == OP_FLASH_BEGIN) {
      target_addr64_t watch;
      target_halt_reason_e state = target_halt_poll(cur_target, &watch);
      if (state == TARGET_HALT_RUNNING) {
        target_halt_request(cur_target);
        for (unsigned i = 0; i < 100 && state == TARGET_HALT_RUNNING; ++i) {
          platform_delay(10);
          state = target_halt_poll(cur_target, &watch);
        }
      }
      if (state == TARGET_HALT_ERROR || state == TARGET_HALT_RUNNING || cur_target->flash_mode)
        result = ESP_ERR_INVALID_STATE;
      else {
        cur_target->flash_mode = true; /* F407: skip generic reset-on-entry. */
        result = ESP_OK;
      }
    } else if (!cur_target->flash_mode)
      result = ESP_ERR_INVALID_STATE;
    else if (op == OP_FLASH_ERASE) {
      target_flash_s *f = target_flash_for_addr(cur_target, address);
      if (!f || !f->blocksize || address < f->start || (address - f->start) % f->blocksize || length != f->blocksize ||
          (uint64_t)address + length > (uint64_t)f->start + f->length)
        result = ESP_ERR_INVALID_ARG;
      else
        result = target_flash_erase(cur_target, address, length) ? ESP_OK : ESP_FAIL;
    } else if (op == OP_FLASH_WRITE) {
      if ((address & 1023U) || (length & 1023U))
        result = ESP_ERR_INVALID_ARG;
      else
        result = target_flash_write(cur_target, address, data, length) ? ESP_OK : ESP_FAIL;
    } else if (op == OP_FLASH_FLUSH)
      result = magiclink_bmd_flash_flush(cur_target) ? ESP_OK : ESP_FAIL;
    else if (op == OP_FLASH_FINISH)
      result = magiclink_bmd_flash_end(cur_target, true) ? ESP_OK : ESP_FAIL;
    else if (op == OP_FLASH_ABORT)
      result = magiclink_bmd_flash_end(cur_target, false) ? ESP_OK : ESP_FAIL;
  }
  CATCH() {
  default:
    /* A failed detach may have partially cleaned hardware; retain ownership
     * and invalidate observers until the caller retries or reconnects. */
    magiclink_debug_backend_state(true, op == OP_DISCONNECT && cur_target != NULL, true);
    result = ESP_FAIL;
  }
  vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, old_gdb);
  vTaskSetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX, old_exception);
  bmp_core_unlock();
  return result;
}

typedef struct {
  operation_t op;
  uint32_t address;
  void *data;
  size_t length;
  esp_err_t result;
} invoke_args_t;
static void invoke_dispatch(void *context) {
  invoke_args_t *a = context;
  a->result = invoke_local(a->op, a->address, a->data, a->length);
}
static esp_err_t invoke(operation_t op, uint32_t address, void *data, size_t length) {
  if (!ready)
    return ESP_ERR_NOT_SUPPORTED;
  invoke_args_t args = {op, address, data, length, ESP_FAIL};
  esp_err_t error = magiclink_bmp_execute(invoke_dispatch, &args);
  return error == ESP_OK ? args.result : error;
}

esp_err_t magiclink_debug_connect(void) { return invoke(OP_CONNECT, 0, NULL, 0); }
bool magiclink_bmd_last_scan_found(void) { return s_swd_found; }
bool magiclink_bmd_last_scan_found_f407(void) { return s_f407_found; }
esp_err_t magiclink_debug_disconnect(void) { return invoke(OP_DISCONNECT, 0, NULL, 0); }
esp_err_t magiclink_debug_running(bool *running) { return invoke(OP_RUNNING, 0, running, 0); }
esp_err_t magiclink_debug_halt(void) { return invoke(OP_HALT, 0, NULL, 0); }
esp_err_t magiclink_debug_resume(void) { return invoke(OP_RESUME, 0, NULL, 0); }
esp_err_t magiclink_debug_reset(void) { return invoke(OP_RESET, 0, NULL, 0); }
esp_err_t magiclink_debug_read(uint32_t address, void *data, size_t length) {
  return invoke(OP_READ, address, data, length);
}
esp_err_t magiclink_debug_write(uint32_t address, const void *data, size_t length) {
  return invoke(OP_WRITE, address, (void *)data, length);
}
esp_err_t magiclink_debug_flash_begin(void) { return invoke(OP_FLASH_BEGIN, 0, NULL, 0); }
esp_err_t magiclink_debug_flash_erase(uint32_t a, size_t n) { return invoke(OP_FLASH_ERASE, a, NULL, n); }
esp_err_t magiclink_debug_flash_write(uint32_t a, const void *p, size_t n) {
  return invoke(OP_FLASH_WRITE, a, (void *)p, n);
}
esp_err_t magiclink_debug_flash_flush(void) { return invoke(OP_FLASH_FLUSH, 0, NULL, 0); }
esp_err_t magiclink_debug_flash_finish(void) { return invoke(OP_FLASH_FINISH, 0, NULL, 0); }
esp_err_t magiclink_debug_flash_abort(void) { return invoke(OP_FLASH_ABORT, 0, NULL, 0); }

esp_err_t magiclink_debug_flash_geometry(uint32_t *base, uint32_t *size) {
  if (!base || !size)
    return ESP_ERR_INVALID_ARG;
  if (!ready)
    return ESP_ERR_NOT_SUPPORTED;
  bmp_core_lock();
  uint64_t end = 0;
  if (cur_target && cur_target->part_id == 0x413) {
    for (target_flash_s *f = cur_target->flash; f; f = f->next)
      if (f->start >= 0x08000000 && (uint64_t)f->start + f->length > end)
        end = (uint64_t)f->start + f->length;
  }
  bool valid = end > 0x08000000 && end <= 0x08100000;
  if (valid) {
    *base = 0x08000000;
    *size = (uint32_t)(end - *base);
  }
  bmp_core_unlock();
  return valid ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

esp_err_t magiclink_debug_flash_sector(uint32_t address, uint32_t *base, uint32_t *size) {
  if (!base || !size)
    return ESP_ERR_INVALID_ARG;
  if (!ready)
    return ESP_ERR_NOT_SUPPORTED;
  bmp_core_lock();
  bool found = false;
  if (cur_target && cur_target->part_id == 0x413) {
    target_flash_s *f = target_flash_for_addr(cur_target, address);
    if (f && f->blocksize && f->blocksize <= UINT32_MAX) {
      *size = (uint32_t)f->blocksize;
      *base = f->start + ((address - f->start) / *size) * *size;
      found = true;
    }
  }
  bmp_core_unlock();
  return found ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

bool magiclink_debug_ram_contains(uint32_t address, size_t length) {
  if (!ready || !length || (uint64_t)address + length > UINT64_C(0x100000000))
    return false;
  bmp_core_lock();
  bool found = false;
  if (cur_target && cur_target->part_id == 0x413) {
    for (target_ram_s *r = cur_target->ram; r; r = r->next)
      if (address >= r->start && (uint64_t)address + length <= (uint64_t)r->start + r->length) {
        found = true;
        break;
      }
  }
  bmp_core_unlock();
  return found;
}

#ifdef ESP_PLATFORM
#undef magiclink_debug_flash_geometry
#undef magiclink_debug_flash_sector
#undef magiclink_debug_ram_contains
typedef struct {
  uint32_t *base;
  uint32_t *size;
  esp_err_t result;
} magiclink_debug_flash_geometry_args_t;
static void magiclink_debug_flash_geometry_dispatch(void *context) {
  magiclink_debug_flash_geometry_args_t *a = context;
  a->result = magiclink_debug_flash_geometry_local(a->base, a->size);
}
esp_err_t magiclink_debug_flash_geometry(uint32_t *base, uint32_t *size) {
  magiclink_debug_flash_geometry_args_t a = {base, size, ESP_FAIL};
  esp_err_t error = magiclink_bmp_execute(magiclink_debug_flash_geometry_dispatch, &a);
  return error == ESP_OK ? a.result : error;
}
typedef struct {
  uint32_t address;
  uint32_t *base;
  uint32_t *size;
  esp_err_t result;
} magiclink_debug_flash_sector_args_t;
static void magiclink_debug_flash_sector_dispatch(void *context) {
  magiclink_debug_flash_sector_args_t *a = context;
  a->result = magiclink_debug_flash_sector_local(a->address, a->base, a->size);
}
esp_err_t magiclink_debug_flash_sector(uint32_t address, uint32_t *base, uint32_t *size) {
  magiclink_debug_flash_sector_args_t a = {address, base, size, ESP_FAIL};
  esp_err_t error = magiclink_bmp_execute(magiclink_debug_flash_sector_dispatch, &a);
  return error == ESP_OK ? a.result : error;
}
typedef struct {
  uint32_t address;
  size_t length;
  bool result;
} magiclink_debug_ram_contains_args_t;
static void magiclink_debug_ram_contains_dispatch(void *context) {
  magiclink_debug_ram_contains_args_t *a = context;
  a->result = magiclink_debug_ram_contains_local(a->address, a->length);
}
bool magiclink_debug_ram_contains(uint32_t address, size_t length) {
  magiclink_debug_ram_contains_args_t a = {address, length, false};
  esp_err_t error = magiclink_bmp_execute(magiclink_debug_ram_contains_dispatch, &a);
  return error == ESP_OK ? a.result : 0;
}
#endif
