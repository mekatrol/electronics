/* LPC1769 STEP/DIR backend for finite motor jogs and continuous stall
 * tests. Timer 0 uses one-shot matches to schedule each STEP edge without
 * shortening a pulse when an interrupt is delayed. A single socket can
 * hold ENABLE at a time and its idle timeout uses the same timer.
 */
#include "stepper.h"

#include "board_pins.h"
#include "clock.h"
#include "feeder_state.h"
#include "gpio.h"
#include "hal.h"
#include "tmc2209.h"

/* Registers from NXP UM10360, Timer 0 and system control. The Cortex-M3
 * NVIC (Nested Vectored Interrupt Controller) registers use one bit per IRQ.
 */
#define LPC_PCONP (*(volatile uint32_t *)0x400FC0C4u)
#define LPC_PCLKSEL0 (*(volatile uint32_t *)0x400FC1A8u)
#define TIMER0_IR (*(volatile uint32_t *)0x40004000u)
#define TIMER0_TCR (*(volatile uint32_t *)0x40004004u)
#define TIMER0_PR (*(volatile uint32_t *)0x4000400Cu)
#define TIMER0_MCR (*(volatile uint32_t *)0x40004014u)
#define TIMER0_MR0 (*(volatile uint32_t *)0x40004018u)
#define TIMER0_CTCR (*(volatile uint32_t *)0x40004070u)
#define NVIC_ISER0 (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR0 (*(volatile uint32_t *)0xE000E280u)

enum {
  TIMER0_POWER = 1u << 1u, /* PCONP bit supplying Timer 0 power. */
  TIMER0_CLOCK_MASK = 3u << 2u, /* PCLKSEL0 divider field for Timer 0. */
  TIMER0_CLOCK_CPU = 1u << 2u, /* Divider encoding for full CPU clock. */
  TIMER0_IRQ = 1u << 1u, /* External interrupt number 1. */
  TIMER_STOP = 0u, /* TCR disables the counter. */
  TIMER_RUN = 1u, /* TCR enables the counter. */
  TIMER_RESET = 2u, /* TCR holds the timer and prescale counters at zero. */
  TIMER_COUNT_CLOCKS = 0u, /* CTCR selects peripheral clocks as input. */
  TIMER_INTERRUPT_FLAGS = 0x3Fu, /* Clear all implemented match/capture flags. */
  TIMER_MATCH0_FLAG = 1u, /* IR bit for match register zero. */
  TIMER_MATCH0_ONE_SHOT = (1u << 0u) | (1u << 2u), /* Interrupt and stop. */
  MICROSECONDS_PER_SECOND = 1000000u, /* Convert clock hertz to ticks/us. */
  STEP_HIGH_US = 20u, /* STEP high interval in microseconds, ample for driver sampling. */
  STEP_SETUP_US = 1000u, /* Allow DIR and ENABLE to settle before stepping. */
  MIN_STEP_PERIOD_US = 500u, /* Limit CPU interrupt rate to 4000 edges/sec. */
  MAX_STEP_PERIOD_US = 20000u, /* Bound the time between steps to 20 ms. */
  STALL_SETTLE_US = 20000u, /* Give StealthChop time to regulate at standstill. */
  STEP_RAMP_DIVISOR = 32u, /* Change the period by at most about 3% per pulse. */
  JOG_MAX_PULSES = FEEDER_JOG_MAX * FEEDER_JOG_PULSES_PER_UNIT, /* Maximum finite edge count. */
};

/* Each descriptor maps one logical channel to three GPIO-encoded pins. */
typedef struct {
  uint32_t step; /* Active-high pulse output, idle low. */
  uint32_t dir; /* Electrical direction, held at the last requested level. */
  uint32_t enable; /* Expected active-low driver enable output. */
} stepper_pins_t;

static const stepper_pins_t pins[STEPPER_CHANNEL_COUNT] = {
    [STEPPER_X] = {BOARD_X_STEP_PIN, BOARD_X_DIR_PIN, BOARD_X_ENABLE_PIN},
    [STEPPER_Y] = {BOARD_Y_STEP_PIN, BOARD_Y_DIR_PIN, BOARD_Y_ENABLE_PIN},
    [STEPPER_Z] = {BOARD_Z_STEP_PIN, BOARD_Z_DIR_PIN, BOARD_Z_ENABLE_PIN},
    [STEPPER_E0] = {BOARD_E0_STEP_PIN, BOARD_E0_DIR_PIN, BOARD_E0_ENABLE_PIN},
    [STEPPER_E1] = {BOARD_E1_STEP_PIN, BOARD_E1_DIR_PIN, BOARD_E1_ENABLE_PIN},
};

/* Foreground updates this state with interrupts masked. Timer 0 owns it
 * between submission and completion. Channel count is the idle sentinel.
 */
static volatile stepper_channel_t active = STEPPER_CHANNEL_COUNT;
/* Socket with a commanded hold, or the channel-count sentinel. */
static volatile stepper_channel_t held = STEPPER_CHANNEL_COUNT;
/* Current STEP period in microseconds. Timer 0 adjusts it at falling edges.
 */
static volatile uint32_t step_period_us;
/* Requested STEP period in microseconds. Foreground writes it and Timer 0
 * reads it after a falling STEP edge so the current pulse keeps its width.
 */
static volatile uint32_t step_target_us;
/* Idle match delay in microseconds, captured on enable for the held socket. */
static volatile uint32_t hold_idle_us;
static volatile uint32_t remaining; /* Rising edges left in a finite burst. */
static volatile bool continuous_motion; /* True for a waveform without a finite edge count. */
static volatile bool step_high; /* Whether the next edge must end a pulse. */

/* Start a fresh interval after each output transition. Reset is explicit so
 * both the microsecond count and the fractional prescale count start at zero.
 */
static void arm_edge(uint32_t delay_us) {
  TIMER0_TCR = TIMER_RESET;
  TIMER0_MR0 = delay_us;
  TIMER0_TCR = TIMER_RUN;
}

/* Stop Timer 0 and discard a queued match before switching its role between
 * step generation and idle release. Call with interrupts masked or in the ISR.
 */
static void cancel_match(void) {
  TIMER0_TCR = TIMER_STOP;
  TIMER0_IR = TIMER_MATCH0_FLAG;
  NVIC_ICPR0 = TIMER0_IRQ;
}

/* Finish with interrupts already masked or from the Timer 0 handler.
 * The idle check also permits a fault before timer initialization.
 */
static void finish_burst(void) {
  if (active == STEPPER_CHANNEL_COUNT) {
    return;
  }

  /* Cancel any pending edge and release the driver before lowering STEP.
   * On normal completion the final falling edge has already occurred.
   */
  cancel_match();
  /* Completed jogs retain the commanded hold. Global cancellation
   * clears that hold before finishing the waveform.
   */
  if (active != held) {
    gpio_write(pins[active].enable, true);
  }
  gpio_write(pins[active].step, false);
  active = STEPPER_CHANNEL_COUNT;

  /* Start the idle interval after the last falling edge. Cancellation
   * clears held first, so it leaves the timer stopped.
   */
  if (held != STEPPER_CHANNEL_COUNT) {
    arm_edge(hold_idle_us);
  }
}

void stepper_initialize(void) {
  /* Establish every inactive ENABLE before configuring STEP and DIR. The
   * bootloader and reset-time input bias are outside this initialization.
   */
  for (uint32_t channel = 0; channel < STEPPER_CHANNEL_COUNT; ++channel) {
    gpio_configure_output(pins[channel].enable, true);
  }
  for (uint32_t channel = 0; channel < STEPPER_CHANNEL_COUNT; ++channel) {
    gpio_configure_output(pins[channel].step, false);
    gpio_configure_output(pins[channel].dir, false);
  }

  /* Select a 1 MHz counter by dividing the peripheral clock by PR + 1.
   * Clear stale match/capture requests before enabling the interrupt line.
   */
  LPC_PCONP |= TIMER0_POWER;
  LPC_PCLKSEL0 = (LPC_PCLKSEL0 & ~TIMER0_CLOCK_MASK) | TIMER0_CLOCK_CPU;
  TIMER0_TCR = TIMER_STOP;
  TIMER0_CTCR = TIMER_COUNT_CLOCKS;
  TIMER0_PR = MMU_FEEDER_CORE_CLOCK_HZ / MICROSECONDS_PER_SECOND - 1u;
  TIMER0_MCR = TIMER_MATCH0_ONE_SHOT;
  TIMER0_IR = TIMER_INTERRUPT_FLAGS;
  NVIC_ICPR0 = TIMER0_IRQ;
  NVIC_ISER0 = TIMER0_IRQ;
}

/* Both bench move types require an existing hold on the selected socket.
 * Finite jogs count pulses; continuous stall tests run until cancelled.
 */
static bool start_waveform(stepper_channel_t channel, bool dir_high,
                           uint32_t count, uint32_t period_us, bool continuous) {
  /* Validate the socket, rate and finite edge count independently.
   */
  if ((uint32_t)channel >= STEPPER_CHANNEL_COUNT ||
      period_us < MIN_STEP_PERIOD_US || period_us > MAX_STEP_PERIOD_US ||
      (!continuous && (count == 0u || count > JOG_MAX_PULSES))) {
    return false;
  }

  /* Save the caller's interrupt mask. Keep the idle check, output setup and
   * publication of the new move atomic with respect to Timer 0.
   */
  uint32_t interrupt_mask;
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(interrupt_mask) :: "memory");
  bool const accepted = active == STEPPER_CHANNEL_COUNT &&
                        held == channel && !hal_fault_latched();
  if (accepted) {
    /* Replace the idle deadline with the first edge. Clear a queued idle
     * match so it cannot be mistaken for the first step interrupt.
     */
    cancel_match();
    gpio_write(pins[channel].dir, dir_high);
    step_period_us = period_us;
    step_target_us = step_period_us;
    remaining = count;
    continuous_motion = continuous;
    step_high = false;
    active = channel;
    /* Allow DIR to settle before the first edge. The stall test also needs
     * energized standstill time for StealthChop to establish current.
     */
    arm_edge(continuous ? STALL_SETTLE_US : STEP_SETUP_US);
  }
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
  return accepted;
}

bool stepper_bench_enabled(stepper_channel_t channel) {
  /* Report the commanded hold. The driver provides no ENABLE feedback. */
  return channel < STEPPER_CHANNEL_COUNT && held == channel;
}

bool stepper_bench_running(stepper_channel_t channel) {
  /* Timer completion clears active while retaining the commanded hold. */
  return stepper_bench_enabled(channel) && active == channel;
}

bool stepper_bench_enable(stepper_channel_t channel, uint8_t idle_seconds) {
  /* The caller verifies current first. Reject an unqualified socket and
   * keep an existing waveform or hold under its original owner.
   */
  if (idle_seconds < FEEDER_IDLE_MIN_SECONDS || idle_seconds > FEEDER_IDLE_MAX_SECONDS ||
      !tmc2209_supported(channel) || hal_fault_latched() ||
      active != STEPPER_CHANNEL_COUNT || held != STEPPER_CHANNEL_COUNT) {
    return false;
  }
  /* The TMC2209 modules use active-low ENABLE. Publish the hold and
   * arm its first idle interval together before the timer can interrupt.
   */
  uint32_t interrupt_mask;
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(interrupt_mask) :: "memory");
  hold_idle_us = (uint32_t)idle_seconds * MICROSECONDS_PER_SECOND;
  gpio_write(pins[channel].enable, false);
  held = channel;
  arm_edge(hold_idle_us);
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
  return true;
}

void stepper_bench_disable(stepper_channel_t channel) {
  /* Release only the hold or move owned by the requested socket. */
  if (stepper_bench_enabled(channel)) {
    stepper_stop();
  }
}

/* Convert a whole pulses/s command into the timer interval. Zero signals
 * an invalid command, so neither starting nor updating can divide by zero.
 */
static uint32_t speed_period(uint16_t pulses_per_second) {
  if (pulses_per_second < MICROSECONDS_PER_SECOND / MAX_STEP_PERIOD_US ||
      pulses_per_second > MICROSECONDS_PER_SECOND / MIN_STEP_PERIOD_US) {
    return 0u;
  }
  return MICROSECONDS_PER_SECOND / pulses_per_second;
}

bool stepper_bench_move(stepper_channel_t channel, bool dir_high, uint16_t pulses,
                        uint16_t pulses_per_second) {
  /* Each count is a STEP rising edge at the driver's input resolution. */
  return start_waveform(channel, dir_high, pulses, speed_period(pulses_per_second), false);
}

bool stepper_set_speed(stepper_channel_t channel, uint16_t pulses_per_second) {
  /* Publish a new target only while this socket still owns the timer.
   * Leave the in-flight edge armed so a live update cannot truncate a pulse.
   */
  uint32_t const period = speed_period(pulses_per_second);
  uint32_t interrupt_mask;
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(interrupt_mask) :: "memory");
  bool const accepted = period != 0u && stepper_bench_running(channel);
  if (accepted) {
    step_target_us = period;
  }
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
  return accepted;
}

bool stepper_start_stall_test(stepper_channel_t channel) {
  /* Start directly at the low default rate. DIR low fixes the direction
   * and the existing hold gates all pulses.
   */
  return start_waveform(channel, false, 0u,
                        MICROSECONDS_PER_SECOND / STEPPER_STALL_DEFAULT_PPS, true);
}

void stepper_stall_set_speed(stepper_channel_t channel, uint16_t pulses_per_second) {
  /* Command only an active powered stall waveform. A stale request after
   * Stop cannot start the timer or change a finite jog.
   */
  if (stepper_bench_running(channel) && continuous_motion &&
      pulses_per_second >= STEPPER_STALL_MIN_PPS &&
      pulses_per_second <= STEPPER_STALL_MAX_PPS) {
    stepper_set_speed(channel, pulses_per_second);
  }
}

bool stepper_stall_at_speed(stepper_channel_t channel) {
  /* Compare the commanded period with the one applied by the timer. */
  return stepper_bench_running(channel) && continuous_motion &&
         step_period_us == step_target_us;
}

void stepper_stop(void) {
  /* Prevent a match handler from restarting the timer during cancellation.
   * Restore the saved mask so fault callers can keep interrupts disabled.
   */
  uint32_t interrupt_mask;
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(interrupt_mask) :: "memory");
  /* Cancel a pending enable as well as any hold or active waveform. */
  tmc2209_cancel();
  /* An active waveform releases its own socket when finished below. If
   * holding at rest, explicitly release that socket before clearing held.
   */
  if (held != STEPPER_CHANNEL_COUNT && held != active) {
    cancel_match();
    gpio_write(pins[held].enable, true);
  }
  held = STEPPER_CHANNEL_COUNT;
  finish_burst();
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
}

void TIMER0_IRQHandler(void) {
  /* A match advances a waveform or expires an idle hold. Acknowledge it
   * before rearming and drain the peripheral write before exception return.
   */
  if ((TIMER0_IR & TIMER_MATCH0_FLAG) == 0u) {
    return;
  }
  TIMER0_IR = TIMER_MATCH0_FLAG;
  __asm volatile("dsb" ::: "memory");
  if (active == STEPPER_CHANNEL_COUNT) {
    /* An idle match has already stopped the counter in hardware. Set
     * active-low ENABLE high and clear the hold the menu reports.
     */
    if (held != STEPPER_CHANNEL_COUNT) {
      gpio_write(pins[held].enable, true);
      held = STEPPER_CHANNEL_COUNT;
    }
    return;
  }

  /* Emit at most one edge per match to bound interrupt work. */
  step_high = !step_high;
  gpio_write(pins[active].step, step_high);

  /* Count rising edges for finite moves and give every pulse its full
   * high interval. Complete a finite move only after its last falling edge.
   */
  if (step_high) {
    if (!continuous_motion) {
      --remaining;
    }
    arm_edge(STEP_HIGH_US);
    return;
  }
  if (!continuous_motion && remaining == 0u) {
    finish_burst();
    return;
  }

  /* Ease toward the latest target at the falling edge. Only the low
   * interval changes, so pulse width and finite counts stay independent.
   */
  uint32_t const period = step_period_us;
  uint32_t const target = step_target_us;
  uint32_t const increment = period / STEP_RAMP_DIVISOR;
  if (target + increment < period) {
    step_period_us = period - increment;
  } else if (target > period + increment) {
    step_period_us = period + increment;
  } else {
    step_period_us = target;
  }
  arm_edge(step_period_us - STEP_HIGH_US);
}
