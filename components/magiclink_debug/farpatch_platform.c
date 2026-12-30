/* Minimal ESP-IDF platform services for the Farpatch Black Magic port. */
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "general.h"

uint32_t target_delay_us;
void debug_serial_send_stdout(const uint8_t *data, size_t length) {
  (void)data;
  (void)length;
}
void platform_init(void) {}
void platform_nrst_set_val(bool asserted) { (void)asserted; }
bool platform_nrst_get_val(void) { return false; }
uint32_t platform_target_voltage_sense(void) { return 0; }
const char *platform_target_voltage(void) { return "unknown"; }
uint32_t platform_time_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void platform_delay(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
int platform_hwversion(void) { return 0; }
void platform_target_clk_output_enable(bool enabled) { (void)enabled; }
void platform_max_frequency_set(uint32_t freq) { target_delay_us = freq && freq < 1000000 ? 1000000 / freq : 0; }
uint32_t platform_max_frequency_get(void) { return target_delay_us ? 1000000 / target_delay_us : 0; }
void platform_buffer_flush(void) {}
void platform_set_baud(uint32_t baud) { (void)baud; }
bool platform_spi_init(spi_bus_e bus) {
  (void)bus;
  return false;
}
bool platform_spi_deinit(spi_bus_e bus) {
  (void)bus;
  return false;
}
bool platform_spi_chip_select(uint8_t device) {
  (void)device;
  return false;
}
uint8_t platform_spi_xfer(spi_bus_e bus, uint8_t value) {
  (void)bus;
  (void)value;
  return 0;
}
