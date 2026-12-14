/* The CPU starts from an oscillator, a circuit that generates a steady
 * clock. The phase-locked loop (PLL) multiplies that signal. Peripheral
 * drivers use the resulting CPU frequency to calculate baud rates and
 * timing.
 */

#include <stdint.h>

#include "clock.h"

/* These fixed addresses are memory-mapped registers. Volatile tells the
 * compiler to perform each access because hardware may change values
 * independently.
 */
#define LPC_FLASH_CONFIG (*(volatile uint32_t *)0x400FC000u)
#define LPC_PLL0_CONTROL (*(volatile uint32_t *)0x400FC080u)
#define LPC_PLL0_CONFIG (*(volatile uint32_t *)0x400FC084u)
#define LPC_PLL0_STATUS (*(volatile uint32_t *)0x400FC088u)
#define LPC_PLL0_FEED (*(volatile uint32_t *)0x400FC08Cu)
#define LPC_CPU_CLOCK_CONFIG (*(volatile uint32_t *)0x400FC104u)
#define LPC_CLOCK_SOURCE_SELECT (*(volatile uint32_t *)0x400FC10Cu)

#define LPC_PLL_ENABLE (1u << 0u)
#define LPC_PLL_CONNECT (1u << 1u)
#define LPC_PLL_LOCKED (1u << 26u)
#define LPC_FLASH_TIMING_MASK (0xFu << 12u)
#define LPC_FLASH_TIMING_6_CLOCKS (5u << 12u)

/* The two writes form the sequence that commits PLL control and
 * configuration changes.
 */
static void clock_feed_pll(void) {
  LPC_PLL0_FEED = 0xAAu;
  LPC_PLL0_FEED = 0x55u;
}

void clock_initialize(void) {
  /*
   * Use the LPC1769's internal 4 MHz oscillator to produce a 480 MHz PLL
   * output (M=60, N=1), then divide it by four for the rated 120 MHz CPU
   * clock. This does not depend on clock state left behind by the BTT
   * bootloader.
   */
  /* Disconnect and disable the PLL before changing its source and
   * multiplier.
   */
  LPC_PLL0_CONTROL = 0u;
  clock_feed_pll();

  /* Source zero selects the internal oscillator. The PLL register stores
   * multiplier and divider fields one below their respective factors.
   */
  LPC_CLOCK_SOURCE_SELECT = 0u;
  LPC_PLL0_CONFIG = 59u;
  clock_feed_pll();

  /* Give flash reads six CPU clocks and set the CPU divider before switching
   * to the faster clock. Flash needs more than one CPU cycle to supply an
   * instruction at full speed.
   */
  LPC_FLASH_CONFIG =
      (LPC_FLASH_CONFIG & ~LPC_FLASH_TIMING_MASK) | LPC_FLASH_TIMING_6_CLOCKS;
  LPC_CPU_CLOCK_CONFIG = 3u;

  /* Start the PLL and wait for its frequency to stabilize before connecting
   * it to the CPU clock. This startup wait has no timeout.
   */
  LPC_PLL0_CONTROL = LPC_PLL_ENABLE;
  clock_feed_pll();
  while ((LPC_PLL0_STATUS & LPC_PLL_LOCKED) == 0u) {
  }

  /* The connect bit switches the CPU to the stabilized, divided PLL clock. */
  LPC_PLL0_CONTROL = LPC_PLL_ENABLE | LPC_PLL_CONNECT;
  clock_feed_pll();
}
