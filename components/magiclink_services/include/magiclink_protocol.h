#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
static inline void ml_put16(uint8_t *p, uint16_t n) {
  p[0] = n;
  p[1] = n >> 8;
}
static inline void ml_put32(uint8_t *p, uint32_t n) {
  for (unsigned i = 0; i < 4; i++)
    p[i] = n >> (8 * i);
}
static inline void ml_put64(uint8_t *p, uint64_t n) {
  for (unsigned i = 0; i < 8; i++)
    p[i] = n >> (8 * i);
}
static inline void ml_envelope(uint8_t *p, uint8_t kind, uint32_t stream, uint32_t sequence, uint64_t time,
                               uint64_t position, uint32_t length) {
  for (unsigned i = 0; i < 40; i++)
    p[i] = 0;
  p[0] = 'M';
  p[1] = 'L';
  p[2] = 1;
  p[3] = kind;
  ml_put16(p + 6, 40);
  ml_put32(p + 8, stream);
  ml_put32(p + 12, sequence);
  ml_put64(p + 16, time);
  ml_put64(p + 24, position);
  ml_put32(p + 32, length);
}
static inline bool ml_segment_valid(uint32_t start, uint32_t length, uint32_t id, const uint32_t *starts,
                                    const uint32_t *ends, const uint32_t *ids, size_t count) {
  uint64_t end = (uint64_t)start + length;
  if (!length || end > UINT32_MAX || (count && start < starts[count - 1]))
    return false;
  for (size_t i = 0; i < count; i++)
    if (ids[i] == id || (start < ends[i] && starts[i] < end))
      return false;
  return true;
}
static inline bool ml_sector_seen(const uint32_t *sectors, size_t count, uint32_t base) {
  for (size_t i = 0; i < count; i++)
    if (sectors[i] == base)
      return true;
  return false;
}

static inline bool ml_program_aligned(uint32_t address, size_t length) {
  return length && !(address % 1024) && !(length % 1024);
}
