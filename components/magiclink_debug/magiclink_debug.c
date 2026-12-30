#include "magiclink_debug.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "sdkconfig.h"

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static magiclink_owner_t current_owner = MAGICLINK_OWNER_NONE;
static uint64_t current_id;
static magiclink_owner_t exclusive_owner = MAGICLINK_OWNER_NONE;
static uint64_t exclusive_id;
static bool maintenance;
static unsigned operations;
static bool backend_available;
static bool target_connected;
static uint32_t target_epoch;
static magiclink_debug_maintenance_callback_t maintenance_callback;

void magiclink_debug_backend_state(bool available, bool connected, bool change_epoch) {
  portENTER_CRITICAL(&lock);
  backend_available = available;
  target_connected = connected;
  if (change_epoch)
    ++target_epoch;
  portEXIT_CRITICAL(&lock);
}

#ifdef CONFIG_MAGICLINK_BMD_EXPERIMENTAL
esp_err_t magiclink_bmd_init(void);
#endif
esp_err_t magiclink_debug_init(void) {
#ifdef CONFIG_MAGICLINK_BMD_EXPERIMENTAL
  return magiclink_bmd_init();
#else
  return ESP_OK;
#endif
}

esp_err_t magiclink_debug_control_acquire(magiclink_owner_t owner, uint64_t id) {
  if ((owner != MAGICLINK_OWNER_WS && owner != MAGICLINK_OWNER_GDB) || id == 0)
    return ESP_ERR_INVALID_ARG;
  portENTER_CRITICAL(&lock);
  bool available = !maintenance && current_owner == MAGICLINK_OWNER_NONE && exclusive_owner == MAGICLINK_OWNER_NONE;
  if (available) {
    current_owner = owner;
    current_id = id;
  }
  portEXIT_CRITICAL(&lock);
  return available ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t magiclink_debug_exclusive_acquire(magiclink_owner_t owner, uint64_t id) {
  portENTER_CRITICAL(&lock);
  bool available = !maintenance && owner != MAGICLINK_OWNER_NONE && id != 0 && current_owner == owner &&
                   current_id == id && exclusive_owner == MAGICLINK_OWNER_NONE;
  if (available) {
    exclusive_owner = owner;
    exclusive_id = id;
  }
  portEXIT_CRITICAL(&lock);
  return available ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void magiclink_debug_exclusive_release(magiclink_owner_t owner, uint64_t id) {
  portENTER_CRITICAL(&lock);
  if (owner != MAGICLINK_OWNER_NONE && id != 0 && exclusive_owner == owner && exclusive_id == id) {
    exclusive_owner = MAGICLINK_OWNER_NONE;
    exclusive_id = 0;
  }
  portEXIT_CRITICAL(&lock);
}

bool magiclink_debug_control_is_owner(magiclink_owner_t owner, uint64_t id) {
  portENTER_CRITICAL(&lock);
  bool match = owner != MAGICLINK_OWNER_NONE && id != 0 && current_owner == owner && current_id == id;
  portEXIT_CRITICAL(&lock);
  return match;
}

void magiclink_debug_control_release(magiclink_owner_t owner, uint64_t id) {
  portENTER_CRITICAL(&lock);
  if (owner != MAGICLINK_OWNER_NONE && id != 0 && current_owner == owner && current_id == id) {
    current_owner = MAGICLINK_OWNER_NONE;
    current_id = 0;
  }
  portEXIT_CRITICAL(&lock);
}

magiclink_debug_status_t magiclink_debug_status(void) {
  magiclink_debug_status_t status = {0};
  portENTER_CRITICAL(&lock);
  status.backend_available = backend_available;
  status.target_connected = target_connected;
  status.target_epoch = target_epoch;
  status.owner = current_owner;
  status.owner_id = current_id;
  portEXIT_CRITICAL(&lock);
  return status;
}

#ifndef CONFIG_MAGICLINK_BMD_EXPERIMENTAL
esp_err_t magiclink_debug_connect(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_disconnect(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_running(bool *running) {
  (void)running;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_debug_halt(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_resume(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_reset(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_read(uint32_t address, void *data, size_t length) {
  (void)address;
  (void)data;
  (void)length;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_debug_write(uint32_t address, const void *data, size_t length) {
  (void)address;
  (void)data;
  (void)length;
  return ESP_ERR_NOT_SUPPORTED;
}
#endif
#ifndef CONFIG_MAGICLINK_BMD_EXPERIMENTAL
esp_err_t magiclink_debug_flash_geometry(uint32_t *base, uint32_t *size) {
  (void)base;
  (void)size;
  return ESP_ERR_NOT_SUPPORTED;
}
bool magiclink_debug_ram_contains(uint32_t address, size_t length) {
  (void)address;
  (void)length;
  return false;
}
esp_err_t magiclink_debug_flash_sector(uint32_t address, uint32_t *base, uint32_t *size) {
  (void)address;
  (void)base;
  (void)size;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_debug_flash_begin(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_flash_erase(uint32_t address, size_t length) {
  (void)address;
  (void)length;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_debug_flash_write(uint32_t address, const void *data, size_t length) {
  (void)address;
  (void)data;
  (void)length;
  return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t magiclink_debug_flash_finish(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_flash_flush(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t magiclink_debug_flash_abort(void) { return ESP_ERR_NOT_SUPPORTED; }
#endif

/* Admission and drain share the owner lock: no new target work can race OTA. */
esp_err_t magiclink_debug_maintenance_begin(uint64_t id) {
  magiclink_debug_maintenance_callback_t notify = NULL;
  portENTER_CRITICAL(&lock);
  bool ok = !maintenance && current_owner == MAGICLINK_OWNER_WS && current_id == id && id != 0 &&
            exclusive_owner == MAGICLINK_OWNER_NONE;
  if (ok) {
    maintenance = true;
    notify = maintenance_callback;
  }
  portEXIT_CRITICAL(&lock);
  if (notify)
    notify(true);
  return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}
void magiclink_debug_maintenance_end(void) {
  magiclink_debug_maintenance_callback_t notify = NULL;
  portENTER_CRITICAL(&lock);
  bool changed = maintenance;
  maintenance = false;
  notify = changed ? maintenance_callback : NULL;
  portEXIT_CRITICAL(&lock);
  if (notify)
    notify(false);
}
bool magiclink_debug_maintenance_active(void) {
  portENTER_CRITICAL(&lock);
  bool value = maintenance;
  portEXIT_CRITICAL(&lock);
  return value;
}
void magiclink_debug_set_maintenance_callback(magiclink_debug_maintenance_callback_t callback) {
  portENTER_CRITICAL(&lock);
  maintenance_callback = callback;
  portEXIT_CRITICAL(&lock);
}
bool magiclink_debug_operations_idle(void) {
  portENTER_CRITICAL(&lock);
  bool idle = operations == 0;
  portEXIT_CRITICAL(&lock);
  return idle;
}
bool magiclink_debug_operation_begin(void) {
  portENTER_CRITICAL(&lock);
  bool ok = !maintenance;
  if (ok)
    ++operations;
  portEXIT_CRITICAL(&lock);
  return ok;
}
void magiclink_debug_operation_end(void) {
  portENTER_CRITICAL(&lock);
  --operations;
  portEXIT_CRITICAL(&lock);
}
