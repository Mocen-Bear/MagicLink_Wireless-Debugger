#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
/* Pure format checks; callers separately check target RAM membership. */
static inline bool magiclink_rtt_header_valid(const uint32_t h[6]) {
  static const uint8_t id[16] = "SEGGER RTT";
  return !memcmp(h, id, 16) && h[4] >= 1 && h[4] <= 16 && h[5] <= 16 - h[4];
}
static inline bool magiclink_rtt_buffer_valid(uint32_t address, uint32_t size, uint32_t head, uint32_t tail) {
  return address && size >= 2 && size <= 1048576 && head < size && tail < size &&
         (uint64_t)address + size + 3 <= UINT32_MAX;
}
