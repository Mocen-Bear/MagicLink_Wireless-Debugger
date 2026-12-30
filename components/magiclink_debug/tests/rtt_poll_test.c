#include <assert.h>
#include <string.h>
#include "general.h"
#include "target.h"
#include "rtt.h"
#include "../rtt_validation.h"
#define BASE 0x20000000U
static uint8_t mem[4096], received[2][128];
static unsigned used[2], reads, writes;
static uint32_t now = 1000;
uint32_t platform_time_ms(void) { return now += 1000; }
uint32_t target_mem32_read(target_s *t, void *out, uint32_t addr, size_t n) {
  (void)t; ++reads; assert(addr >= BASE && (uint64_t)addr + n <= BASE + sizeof(mem)); memcpy(out, mem + addr - BASE, n); return 0;
}
uint32_t target_mem32_write(target_s *t, uint32_t addr, const void *in, size_t n) {
  (void)t; ++writes; assert(addr >= BASE && (uint64_t)addr + n <= BASE + sizeof(mem)); memcpy(mem + addr - BASE, in, n); return 0;
}
uint32_t rtt_write(uint32_t ch, const char *buf, uint32_t n) { assert(ch < 2); memcpy(received[ch] + used[ch], buf, n); used[ch] += n; return n; }
int32_t rtt_getchar(uint32_t c) { (void)c; assert(0); return -1; }
bool rtt_nodata(uint32_t c) { (void)c; return true; }
bool magiclink_rtt_channel_valid(target_s *t, const rtt_channel_s *c) {
  (void)t; return magiclink_rtt_buffer_valid(c->buf_addr,c->buf_size,c->head,c->tail) && c->buf_addr >= BASE && (uint64_t)c->buf_addr + c->buf_size <= BASE + sizeof(mem);
}
int main(void) {
  target_s target = {0}; uint32_t *h = (uint32_t *)mem;
  memcpy(h,"SEGGER RTT",10); h[4] = 2; h[5] = 1;
  rtt_channel_s *c = (rtt_channel_s *)(mem + 24);
  c[0] = (rtt_channel_s){.buf_addr=BASE+512,.buf_size=8,.head=3,.tail=6};
  c[1] = (rtt_channel_s){.buf_addr=BASE+520,.buf_size=8,.head=2,.tail=0};
  c[2] = (rtt_channel_s){.buf_addr=BASE+528,.buf_size=8,.head=0,.tail=0};
  memcpy(mem+512,"ABC...XY",8); memcpy(mem+520,"12",2);
  rtt_enabled=true; rtt_channel_enabled[0]=rtt_channel_enabled[1]=true;
  rtt_min_poll_ms=1; rtt_max_poll_ms=100; rtt_magiclink_set_control_block(BASE,h); memcpy(rtt_channel,c, sizeof(rtt_channel_s)*2);
  poll_rtt(&target);
  assert(used[0]==5 && !memcmp(received[0],"XYABC",5)); assert(used[1]==2 && !memcmp(received[1],"12",2));
  assert(c[0].tail==3 && c[1].tail==2 && c[2].head==0 && writes==2);
  unsigned before;
  /* A descriptor change ends the binding before any channel is consumed. */
  c[0].buf_addr=BASE+536; c[0].head=1; c[0].tail=0; unsigned oldwrites=writes;
  poll_rtt(&target); assert(!rtt_found && writes==oldwrites && c[0].tail==0);
  /* An inactive second channel must be skipped without being reported lost. */
  c[0].head = c[0].tail; c[1] = (rtt_channel_s){0}; rtt_magiclink_set_control_block(BASE,h); memcpy(rtt_channel,c, sizeof(rtt_channel_s)*2);
  before = writes; poll_rtt(&target); assert(rtt_found && writes == before);
  /* A single up channel followed by a down descriptor must never read/write down. */
  h[4] = 1; h[5] = 1; c[1] = (rtt_channel_s){.buf_addr=0xfffffff0U,.buf_size=8,.head=1};
  rtt_magiclink_set_control_block(BASE,h); memcpy(rtt_channel,c, sizeof(rtt_channel_s)*2); before = writes; poll_rtt(&target);
  assert(rtt_found && writes == before);
  h[4] = 2; h[5] = 1; c[0] = (rtt_channel_s){0}; c[1] = (rtt_channel_s){0};
  rtt_magiclink_set_control_block(BASE,h); memcpy(rtt_channel,c, sizeof(rtt_channel_s)*2); before = writes; poll_rtt(&target);
  assert(rtt_found && writes == before);
  c[0] = (rtt_channel_s){.buf_size=8};
  c[0].buf_addr=0xfffffff0U; c[0].head=1; c[0].tail=0; before=writes;
  poll_rtt(&target); assert(writes==before && !rtt_found);
  return 0;
}
