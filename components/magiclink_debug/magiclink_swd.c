#include "magiclink_debug.h"

/* Diagnostic report for the last failed target connect: bit 0 = SWD scan
 * found anything, bit 1 = an STM32F407 was among the discovered targets. */
extern bool magiclink_bmd_last_scan_found(void);
extern bool magiclink_bmd_last_scan_found_f407(void);

esp_err_t magiclink_debug_probe_dpidr(uint32_t *dpidr) {
  if (!dpidr)
    return ESP_ERR_INVALID_ARG;
  *dpidr = (magiclink_bmd_last_scan_found() ? 1u : 0u) | (magiclink_bmd_last_scan_found_f407() ? 2u : 0u);
  return ESP_OK;
}
