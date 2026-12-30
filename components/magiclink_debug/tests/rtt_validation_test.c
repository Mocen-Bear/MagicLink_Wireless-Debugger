#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../rtt_validation.h"
int main(void) {
  uint32_t h[6] = {0}; memcpy(h, "SEGGER RTT", 10); h[4] = 2; h[5] = 1;
  assert(magiclink_rtt_header_valid(h));
  h[0] ^= 1; assert(!magiclink_rtt_header_valid(h)); h[0] ^= 1;
  h[4] = 1; assert(magiclink_rtt_header_valid(h)); h[4] = 0; assert(!magiclink_rtt_header_valid(h)); h[4] = 17; assert(!magiclink_rtt_header_valid(h));
  h[4] = 2; h[5] = 15; assert(!magiclink_rtt_header_valid(h));
  assert(magiclink_rtt_buffer_valid(0x20000000, 64, 63, 0));
  assert(!magiclink_rtt_buffer_valid(0, 64, 0, 0));
  assert(!magiclink_rtt_buffer_valid(0x20000000, 1, 0, 0));
  assert(!magiclink_rtt_buffer_valid(0x20000000, 64, 64, 0));
  assert(!magiclink_rtt_buffer_valid(0x20000000, 64, 0, 64));
  assert(!magiclink_rtt_buffer_valid(0xfffffff0, 64, 0, 0));
  return 0;
}
