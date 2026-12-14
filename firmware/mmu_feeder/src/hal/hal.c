/* The hardware abstraction layer owns board-wide startup and fault behavior.
 * SysTick is the Cortex-M timer used as a millisecond clock. The watchdog is
 * a separate countdown that resets the controller if software stops
 * refreshing it.
 */

#include <stdbool.h>
#include <stdint.h>

#include "board_pins.h"
#include "gpio.h"
#include "hal.h"
#include "stepper.h"

#define SYSTICK_CONTROL (*(volatile uint32_t *)0xE000E010u)
#define SYSTICK_RELOAD (*(volatile uint32_t *)0xE000E014u)
#define SYSTICK_CURRENT (*(volatile uint32_t *)0xE000E018u)
#define WATCHDOG_MODE (*(volatile uint32_t *)0x40000000u)
#define WATCHDOG_TIMER_CONSTANT (*(volatile uint32_t *)0x40000004u)
#define WATCHDOG_FEED (*(volatile uint32_t *)0x40000008u)
#define WATCHDOG_CLOCK_SELECT (*(volatile uint32_t *)0x40000010u)

/* The tick interrupt updates the time asynchronously. Volatile keeps
 * foreground reads tied to the shared value.
 */
static volatile uint32_t milliseconds;
static volatile bool fault_latched;

/* Drive the existing heater and fan output latches low; physical reset and
 * fault levels still require bench verification.
 */
static void force_outputs_off(void) {
  gpio_write(BOARD_HEATER_0_PIN, false);
  gpio_write(BOARD_HEATER_1_PIN, false);
  gpio_write(BOARD_HEATED_BED_PIN, false);
  gpio_write(BOARD_FAN_0_PIN, false);
}

void hal_initialize_safe_outputs(void) {
  /*
   * SKR MOSFET gates are active high. Set each output latch low before changing
   * its direction. This module only configures and drives these outputs low.
   * TODO: verify polarity on the exact board revision with loads disconnected.
   */
  gpio_configure_output(BOARD_HEATER_0_PIN, false);
  gpio_configure_output(BOARD_HEATER_1_PIN, false);
  gpio_configure_output(BOARD_HEATED_BED_PIN, false);
  gpio_configure_output(BOARD_FAN_0_PIN, false);
  fault_latched = false;
}

/* Prevent further step edges and shut down the load outputs. The default
 * exception handler parks after this call, with ordinary interrupts masked,
 * until the watchdog resets the board.
 */
void hal_fault(void) {
  __asm volatile("cpsid i" ::: "memory");
  stepper_stop();
  force_outputs_off();
  fault_latched = true;
}

/* Expose the recorded fault to foreground services.
 */
bool hal_fault_latched(void) { return fault_latched; }

/* Return the wrapping millisecond tick. Compare times using elapsed unsigned
 * arithmetic.
 */
uint32_t hal_milliseconds(void) { return milliseconds; }

void hal_initialize_tick(void) {
  /* An inclusive countdown needs a reload value one below the requested
   * cycle count. Control value seven enables the counter, interrupt and CPU
   * clock source.
   */
  SYSTICK_RELOAD = 120000u - 1u;
  SYSTICK_CURRENT = 0u;
  SYSTICK_CONTROL = 7u;
}

/* Keep the interrupt short. Scheduling runs in the foreground using this
 * counter.
 */
void SysTick_Handler(void) { milliseconds++; }

void hal_initialize_watchdog(void) {
  /* 4 MHz internal RC / 4, giving a conservative two-second timeout. */
  WATCHDOG_CLOCK_SELECT = 1u;
  WATCHDOG_TIMER_CONSTANT = 2000000u;
  /* Enable the watchdog and allow expiration to reset the microcontroller.
   */
  WATCHDOG_MODE = 3u;
  hal_feed_watchdog();
}

/* The watchdog refreshes only after receiving both bytes in order.
 */
void hal_feed_watchdog(void) {
  /* Both writes go to the same register in this order to reduce the chance
   * that an accidental register write resets the countdown.
   */
  WATCHDOG_FEED = 0xAAu;
  WATCHDOG_FEED = 0x55u;
}

/* Clear the processor interrupt mask after startup has configured the
 * peripherals.
 */
void hal_enable_interrupts(void) { __asm volatile("cpsie i" ::: "memory"); }
