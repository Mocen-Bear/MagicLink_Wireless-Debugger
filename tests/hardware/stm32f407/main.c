#include <stdint.h>
extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
__attribute__((used)) const uint32_t validation_payload[2048]={0x12345678,0x87654321};
volatile uint32_t validation_counter;
volatile uint32_t validation_cookie=0x53443332;
void Default_Handler(void) { for (;;) {} }
__attribute__((noinline)) void validation_step(void) {
 validation_counter++;
 __asm volatile("nop");
}
void Reset_Handler(void) {
 uint32_t *s=&_sidata; for(uint32_t *d=&_sdata;d<&_edata;) *d++=*s++;
 for(uint32_t *d=&_sbss;d<&_ebss;) *d++=0;
 for(;;) validation_step();
}
__attribute__((section(".isr_vector"),used)) const uintptr_t vectors[16] = {
 (uintptr_t)&_estack,(uintptr_t)Reset_Handler,(uintptr_t)Default_Handler,(uintptr_t)Default_Handler
};
