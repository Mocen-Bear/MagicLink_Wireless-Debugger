#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { MAGICLINK_OWNER_NONE = 0, MAGICLINK_OWNER_WS, MAGICLINK_OWNER_GDB } magiclink_owner_t;
typedef struct {
  bool backend_available;
  bool target_connected;
  uint32_t target_epoch;
  magiclink_owner_t owner;
  uint64_t owner_id;
} magiclink_debug_status_t;

esp_err_t magiclink_debug_init(void);
esp_err_t magiclink_debug_control_acquire(magiclink_owner_t owner, uint64_t id);
bool magiclink_debug_control_is_owner(magiclink_owner_t owner, uint64_t id);
void magiclink_debug_control_release(magiclink_owner_t owner, uint64_t id);
/* Retain exclusivity until an in-flight operation reaches its safe boundary. */
esp_err_t magiclink_debug_exclusive_acquire(magiclink_owner_t owner, uint64_t id);
void magiclink_debug_exclusive_release(magiclink_owner_t owner, uint64_t id);
magiclink_debug_status_t magiclink_debug_status(void);
/* Callers must validate the controller before operations. */
esp_err_t magiclink_debug_connect(void);
esp_err_t magiclink_debug_disconnect(void);
/* Query Cortex-M execution state without halting or resuming the target. */
esp_err_t magiclink_debug_running(bool *running);
esp_err_t magiclink_debug_halt(void);
esp_err_t magiclink_debug_resume(void);
esp_err_t magiclink_debug_reset(void);
esp_err_t magiclink_debug_read(uint32_t address, void *data, size_t length);
esp_err_t magiclink_debug_write(uint32_t address, const void *data, size_t length);
/* Experimental transport-only probe, not target attach. */
esp_err_t magiclink_debug_probe_dpidr(uint32_t *dpidr);
/* Flash methods are unavailable until the target geometry is identified and
 * failure-safe flash mode is implemented. */
esp_err_t magiclink_debug_flash_geometry(uint32_t *base, uint32_t *size);
esp_err_t magiclink_debug_flash_sector(uint32_t address, uint32_t *base, uint32_t *size);
bool magiclink_debug_ram_contains(uint32_t address, size_t length);
esp_err_t magiclink_debug_flash_begin(void);
esp_err_t magiclink_debug_flash_erase(uint32_t address, size_t length);
/* F407: address and length are multiples of 1024. Flush before readback. */
esp_err_t magiclink_debug_flash_write(uint32_t address, const void *data, size_t length);
esp_err_t magiclink_debug_flash_flush(void);
esp_err_t magiclink_debug_flash_finish(void);
esp_err_t magiclink_debug_flash_abort(void);

/* Device-wide maintenance holds admission even if the controlling socket closes. */
esp_err_t magiclink_debug_maintenance_begin(uint64_t owner_id);
void magiclink_debug_maintenance_end(void);
bool magiclink_debug_maintenance_active(void);
/* Invoked after a real maintenance transition and outside the debug lock.
 * Register once during service startup; NULL disables notifications. */
typedef void (*magiclink_debug_maintenance_callback_t)(bool active);
void magiclink_debug_set_maintenance_callback(magiclink_debug_maintenance_callback_t callback);
bool magiclink_debug_operations_idle(void);
bool magiclink_debug_operation_begin(void);
void magiclink_debug_operation_end(void);
