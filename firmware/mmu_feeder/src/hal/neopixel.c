/* The panel backlight uses addressable LEDs in a daisy chain. Each LED
 * consumes its own 24 bits, with each bit encoded as a short or long high
 * pulse. A long low interval resets the receiver for a new frame and allows
 * a completed frame to take effect.
 */

#include <stdint.h>

#include "clock.h"
#include "gpio.h"
#include "neopixel.h"

#define LPC_FAST_GPIO_BASE_ADDRESS (0x2009C000u)
#define LPC_FAST_GPIO_PORT_STRIDE_BYTES (0x20u)
#define LPC_FAST_GPIO_SET_OFFSET (0x18u)
#define LPC_FAST_GPIO_CLEAR_OFFSET (0x1Cu)

/* The Cortex-M Data Watchpoint and Trace unit has a free-running cycle
 * counter used here to time GPIO edges without a peripheral timer.
 */
#define CORE_DEMCR (*(volatile uint32_t *)0xE000EDFCu)
#define CORE_DEMCR_TRCENA (1u << 24u)
#define DWT_CTRL (*(volatile uint32_t *)0xE0001000u)
#define DWT_CTRL_CYCCNTENA (1u << 0u)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)

/* Convert pulse lengths to CPU cycles. Both bit values occupy the same time
 * slot, and the high pulse is longer for a one. The low reset interval is
 * much longer than a single bit. TODO: verify on hardware.
 */
#define CORE_CYCLES_PER_US (MMU_FEEDER_CORE_CLOCK_HZ / 1000000u)
#define NEOPIXEL_ZERO_HIGH_CYCLES (CORE_CYCLES_PER_US * 3u / 10u)
#define NEOPIXEL_ONE_HIGH_CYCLES (CORE_CYCLES_PER_US * 7u / 10u)
#define NEOPIXEL_BIT_CYCLES (CORE_CYCLES_PER_US * 6u / 5u)
#define NEOPIXEL_RESET_CYCLES (CORE_CYCLES_PER_US * 300u)

/* Compare elapsed cycles so the short wait also works if the counter wraps.
 */
static inline void wait_cycles(uint32_t start, uint32_t cycles) {
  while ((uint32_t)(DWT_CYCCNT - start) < cycles) {
  }
}

void neopixel_write_rgb_chain(uint32_t pin, uint8_t red, uint8_t green,
                              uint8_t blue, uint32_t pixel_count) {
  /* Compute the direct set and clear register addresses once to keep each
   * bit operation short.
   */
  uint32_t const port = pin / 32u;
  uint32_t const mask = 1u << (pin % 32u);
  uint32_t const port_address =
      LPC_FAST_GPIO_BASE_ADDRESS + (port * LPC_FAST_GPIO_PORT_STRIDE_BYTES);
  volatile uint32_t *const set_register =
      (volatile uint32_t *)(port_address + LPC_FAST_GPIO_SET_OFFSET);
  volatile uint32_t *const clear_register =
      (volatile uint32_t *)(port_address + LPC_FAST_GPIO_CLEAR_OFFSET);

  /* Start low, enable the cycle counter and exit if it fails to advance
   * rather than waiting indefinitely.
   */
  gpio_configure_output(pin, false);
  CORE_DEMCR |= CORE_DEMCR_TRCENA;
  DWT_CTRL |= DWT_CTRL_CYCCNTENA;
  uint32_t const reset_start = DWT_CYCCNT;
  if (DWT_CYCCNT == reset_start) {
    return;
  }
  wait_cycles(reset_start, NEOPIXEL_RESET_CYCLES);

  /* On the connected panel, a green command sent in GRB order lit red. */
  uint32_t const rgb = ((uint32_t)red << 16u) | ((uint32_t)green << 8u) | blue;
  uint32_t primask;
  /* A tick between edges would corrupt the frame. Leave the line low to latch. */
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) :: "memory");
  /* Send identical RGB values to every LED, most significant bit first. Hold
   * the total bit time constant while varying the high time.
   */
  for (uint32_t pixel = 0u; pixel < pixel_count; ++pixel) {
    for (uint32_t bit = 1u << 23u; bit != 0u; bit >>= 1u) {
      uint32_t const high_cycles = (rgb & bit) != 0u ?
          NEOPIXEL_ONE_HIGH_CYCLES : NEOPIXEL_ZERO_HIGH_CYCLES;
      uint32_t const start = DWT_CYCCNT;
      *set_register = mask;
      wait_cycles(start, high_cycles);
      *clear_register = mask;
      wait_cycles(start, NEOPIXEL_BIT_CYCLES);
    }
  }
  /* Restore the caller's interrupt mask after the last edge.
   */
  __asm volatile("msr primask, %0" :: "r"(primask) : "memory");
}
