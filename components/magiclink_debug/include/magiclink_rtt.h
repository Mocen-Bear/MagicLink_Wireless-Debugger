#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef void (*magiclink_rtt_callback_t)(uint32_t channel, const uint8_t *data, size_t length, void *context);
/* end is exclusive; fixed_cb may be zero. Callback executes synchronously under
 * the BMP lock and must not call debugger APIs or block. */
esp_err_t magiclink_rtt_start(uint32_t fixed_cb, uint32_t ram_start, uint32_t ram_end, uint32_t epoch, magiclink_rtt_callback_t callback, void *context);
esp_err_t magiclink_rtt_poll(void);
void magiclink_rtt_stop(void);
bool magiclink_rtt_found(void);
/* Select up channels before polling; bit 0/1 corresponds to channel 0/1. */
esp_err_t magiclink_rtt_set_channels(uint32_t mask);
/* Bit 0/1: selected, configured up channels. */
uint32_t magiclink_rtt_channel_mask(void);
