#include <stdint.h>

/* "Safe/quiet" firmware for RoboMaster Type-C board.
 *
 * Why this version: the earlier one drove PA6/PA7/PF9/PF10/PD12..PD15 as
 * outputs, which on this board energises the buzzer net (the board buzzed
 * continuously). This version touches ONLY the documented Type-C RGB LED
 * pins and never configures the buzzer pin as an output.
 *
 *   RGB LED (common anode, HIGH = ON):
 *     PH10 = Blue, PH11 = Green, PH12 = Red
 *
 * Behaviour: single blue LED blink (1 Hz), everything else off.
 */

#define REG(a) (*(volatile uint32_t *)(a))

#define RCC_AHB1ENR REG(0x40023830u)
#define GPIOH_MODER REG(0x40021C00u)
#define GPIOH_ODR   REG(0x40021C14u)

volatile uint32_t blink_cookie = 0x11A7C0DEu;
volatile uint32_t blink_counter;

extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
void Default_Handler(void) { for (;;) {} }

static void delay(unsigned loops) {
  for (volatile unsigned i = 0; i < loops; ++i) __asm volatile("nop");
}

void Reset_Handler(void) {
  uint32_t *s = &_sidata;
  for (uint32_t *d = &_sdata; d < &_edata;) *d++ = *s++;
  for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;

  /* Only enable GPIOH clock. */
  RCC_AHB1ENR |= (1u << 7);

  /* PH10/PH11/PH12 -> general purpose output (MODER bits 20..25 = 01). */
  GPIOH_MODER = (GPIOH_MODER & ~((3u << 20) | (3u << 22) | (3u << 24)))
              | (1u << 20) | (1u << 22) | (1u << 24);
  /* All three LED channels off initially. */
  GPIOH_ODR &= ~((1u << 10) | (1u << 11) | (1u << 12));

  for (;;) {
    blink_counter++;
    if (blink_counter & 1u)
      GPIOH_ODR |= (1u << 10);            /* blue on  */
    else
      GPIOH_ODR &= ~(1u << 10);           /* blue off */
    delay(800000u);
  }
}

__attribute__((section(".isr_vector"), used)) const uintptr_t vectors[64] = {
    (uintptr_t)&_estack,
    (uintptr_t)Reset_Handler,
    (uintptr_t)Default_Handler,
};
