#include <assert.h>
#include <string.h>
#include "general.h"
#include "target.h"
#include "magiclink_debug.h"
#include "magiclink_rtt.h"
#include "rtt.h"
#define BASE 0x20000000U
static uint8_t mem[4096];
static uint32_t largest_read, scan_reads, deliveries, delivered_channel;
static magiclink_debug_status_t status = {true,true,7};
static target_ram_s ram = {BASE,sizeof(mem),0};
static target_s target = {&ram,false};
target_s *cur_target = &target;
static void *tls[3] = {0,(void *)0x1234,(void *)0x5678};
static int locked;
void bmp_core_lock(void) { assert(!locked); locked=1; }
void bmp_core_unlock(void) { assert(locked); locked=0; }
magiclink_debug_status_t magiclink_debug_status(void) { return status; }
void *pvTaskGetThreadLocalStoragePointer(void *task,int idx) { (void)task; return tls[idx]; }
void vTaskSetThreadLocalStoragePointer(void *task,int idx,void *p) { (void)task; tls[idx]=p; }
uint32_t target_mem32_read(target_s *t, void *dst,uint32_t addr,size_t n) {
  (void)t; assert(locked && addr>=BASE && (uint64_t)addr+n<=BASE+sizeof(mem));
  if(n>largest_read) largest_read=n;
  if(n>=512) ++scan_reads;
  memcpy(dst,mem+addr-BASE,n); return 0;
}
uint32_t target_mem32_write(target_s *t,uint32_t addr,const void *src,size_t n) {
  (void)t; assert(locked && addr>=BASE && (uint64_t)addr+n<=BASE+sizeof(mem)); memcpy(mem+addr-BASE,src,n); return 0;
}
static uint32_t now;
uint32_t platform_time_ms(void) { return now+=1000; }
static void receive(uint32_t c,const uint8_t *p,size_t n,void *ctx) { (void)p;(void)n;(void)ctx; delivered_channel=c; ++deliveries; }
static void block(uint32_t address, uint32_t buffer) {
  uint32_t *h=(uint32_t *)(mem+address-BASE); memcpy(h,"SEGGER RTT",10); h[4]=1; h[5]=0;
  rtt_channel_s *c=(rtt_channel_s *)(h+6); *c=(rtt_channel_s){.buf_addr=buffer,.buf_size=8};
}
int main(void) {
  block(BASE+1024,BASE+3000); block(BASE+2048,BASE+3020);
  assert(magiclink_rtt_start(BASE+2048,BASE,BASE+4096,7,receive,0)==ESP_OK);
  assert(magiclink_rtt_poll()==ESP_OK); assert(magiclink_rtt_found()); assert(rtt_cbaddr==BASE+2048);
  assert(!scan_reads && magiclink_rtt_channel_mask()==1);
  assert(tls[1]==(void *)0x1234 && tls[2]==(void *)0x5678 && !locked);
  uint32_t *fixed_h = (uint32_t *)(mem+2048);
  fixed_h[4] = 2;
  rtt_channel_s *fixed_c = (rtt_channel_s *)(fixed_h+6);
  fixed_c[0].head=1; fixed_c[1]=(rtt_channel_s){.buf_addr=BASE+3040,.buf_size=8,.head=1};
  assert(magiclink_rtt_set_channels(2)==ESP_OK);
  assert(magiclink_rtt_poll()==ESP_OK && magiclink_rtt_found());
  assert(magiclink_rtt_channel_mask()==2 && deliveries==1 && delivered_channel==1);
  assert(fixed_c[0].tail==0 && fixed_c[1].tail==1);
  magiclink_rtt_stop();
  assert(magiclink_rtt_start(0,BASE,BASE+4096,7,receive,0)==ESP_OK);
  assert(magiclink_rtt_poll()==ESP_OK && !magiclink_rtt_found());
  assert(magiclink_rtt_poll()==ESP_OK && !magiclink_rtt_found());
  assert(magiclink_rtt_poll()==ESP_OK && magiclink_rtt_found());
  assert(rtt_cbaddr==BASE+1024 && largest_read<=528 && scan_reads==3);
  status.target_epoch=8; assert(magiclink_rtt_poll()==ESP_ERR_INVALID_STATE && !magiclink_rtt_found());
  assert(tls[1]==(void *)0x1234 && tls[2]==(void *)0x5678 && !locked);
  status.target_epoch=7; assert(magiclink_rtt_start(BASE+2048,BASE,BASE+4096,7,receive,0)==ESP_OK);
  target.flash_mode=true; assert(magiclink_rtt_poll()==ESP_ERR_INVALID_STATE && !magiclink_rtt_found()); target.flash_mode=false;
  assert(magiclink_rtt_start(BASE+2048,BASE,BASE+4096,7,receive,0)==ESP_OK);
  status.target_connected=false; assert(magiclink_rtt_poll()==ESP_ERR_INVALID_STATE && !magiclink_rtt_found());
  assert(tls[1]==(void *)0x1234 && tls[2]==(void *)0x5678 && !locked);
  return 0;
}
