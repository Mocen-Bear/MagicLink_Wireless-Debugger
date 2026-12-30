#include "magiclink_protocol.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>
int main(void) {
  uint8_t p[40];
  ml_envelope(p, 2, 0x12345678, 0x10203040, UINT64_C(0x0102030405060708), UINT64_C(0x1122334455667788), 0xabcdef12);
  const uint8_t expected[40] = {'M',  'L',  1,    2,    0,    0,    40,   0,    0x78, 0x56, 0x34, 0x12, 0x40, 0x30,
                                0x20, 0x10, 8,    7,    6,    5,    4,    3,    2,    1,    0x88, 0x77, 0x66, 0x55,
                                0x44, 0x33, 0x22, 0x11, 0x12, 0xef, 0xcd, 0xab, 0,    0,    0,    0};
  assert(!memcmp(p, expected, 40));
  uint32_t starts[] = {0x08000000, 0x08002000}, ends[] = {0x08001000, 0x08003000}, ids[] = {1, 2};
  assert(ml_segment_valid(0x08003000, 4, 3, starts, ends, ids, 2));
  assert(!ml_segment_valid(0x08002fff, 4, 3, starts, ends, ids, 2));
  assert(!ml_segment_valid(0x08003000, 4, 1, starts, ends, ids, 2));
  assert(!ml_segment_valid(0x08001000, 4, 3, starts, ends, ids, 2));
  assert(!ml_segment_valid(UINT32_MAX - 1, 4, 3, starts, ends, ids, 2));
  assert(!ml_segment_valid(0, 0, 3, starts, ends, ids, 2));
  uint32_t sectors[] = {0x08000000, 0x08004000};
  assert(ml_sector_seen(sectors, 2, 0x08004000));
  assert(!ml_sector_seen(sectors, 2, 0x08008000));
  assert(!ml_sector_seen(sectors, 0, 0x08000000));
  assert(ml_program_aligned(0x08000400, 4096));
  assert(ml_program_aligned(0x08000400, 1024));
  assert(!ml_program_aligned(0x08000401, 1024));
  assert(!ml_program_aligned(0x08000400, 1023));
  assert(!ml_program_aligned(0x08000400, 0));
  return 0;
}
