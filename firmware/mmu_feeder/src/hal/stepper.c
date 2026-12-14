/* LPC1769 STEP/DIR backend for finite motor jogs and disabled-driver
 * Y signal tests. Timer 0 uses one-shot matches for finite waveforms so a
 * delayed interrupt cannot shorten a STEP pulse. Continuous scope output
 * uses periodic matches so interrupt latency does not accumulate.
 * A single socket can hold ENABLE at a time.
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
  TIMER_MATCH0_PERIODIC = (1u << 0u) | (1u << 1u), /* Interrupt and reset. */
  MICROSECONDS_PER_SECOND = 1000000u, /* Convert clock hertz to ticks/us. */
  STEP_HIGH_US = 20u, /* Visible scope pulse with time for driver sampling. */
  STEP_SETUP_US = 1000u, /* Allow DIR and ENABLE to settle before stepping. */
  MIN_STEP_PERIOD_US = 500u, /* Limit CPU interrupt rate to 4000 edges/sec. */
  MAX_STEP_PERIOD_US = 20000u, /* Bound the time between steps to 20 ms. */
  MAX_BURST_US = 3000000u, /* Bound programmed move duration to three seconds. */
  SCOPE_STEP_COUNT = 2000u, /* Rising edges in the two-second Y capture. */
  SCOPE_PERIOD_US = 1000u, /* Nominal 1 kHz STEP repetition rate. */
  SCOPE_HALF_PERIOD_US = SCOPE_PERIOD_US / 2u, /* Equal high and low scope times. */
  JOG_PERIOD_US = 5000u, /* 200 pulses per second for initial motion. */
  JOG_LIMIT_US = FEEDER_JOG_MAX * FEEDER_JOG_PULSES_PER_UNIT * JOG_PERIOD_US,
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
/* Socket with a panel-commanded hold, or the channel-count sentinel. */
static volatile stepper_channel_t held = STEPPER_CHANNEL_COUNT;
/* True for the disabled-driver periodic test. Read only while active. */
static volatile bool continuous_scope;
static volatile uint32_t remaining; /* Rising edges left in a finite burst. */
static volatile uint32_t low_us; /* Delay from falling edge to next rising edge. */
static volatile bool step_high; /* Whether the next edge must end a pulse. */

/* Start a fresh interval after each output transition. Reset is explicit so
 * both the microsecond count and the fractional prescale count start at zero.
 */
static void arm_edge(uint32_t delay_us) {
  TIMER0_TCR = TIMER_RESET;
  TIMER0_MR0 = delay_us;
  TIMER0_TCR = TIMER_RUN;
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
  TIMER0_TCR = TIMER_STOP;
  TIMER0_IR = TIMER_MATCH0_FLAG;
  NVIC_ICPR0 = TIMER0_IRQ;
  /* Completed jogs retain the commanded hold. Global cancellation
   * clears that hold before finishing the waveform.
   */
  if (active != held) {
    gpio_write(pins[active].enable, true);
  }
  gpio_write(pins[active].step, false);
  active = STEPPER_CHANNEL_COUNT;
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

/* Signal tests use an inactive ENABLE. Powered jogs must match the
 * socket whose ENABLE the panel already owns.
 */
static bool start_waveform(stepper_channel_t channel, bool dir_high,
                           uint32_t count, uint32_t period_us, bool powered,
                           bool continuous) {
  uint32_t const limit_us = powered ? JOG_LIMIT_US : MAX_BURST_US;
  /* Check the channel before indexing pins. Divide the time
   * budget by the validated period so a large count cannot overflow it.
   */
  if ((uint32_t)channel >= STEPPER_CHANNEL_COUNT ||
      period_us < MIN_STEP_PERIOD_US || period_us > MAX_STEP_PERIOD_US ||
      (!continuous && (count == 0u || count > limit_us / period_us))) {
    return false;
  }

  /* Save the caller's interrupt mask. Keep the idle check, output setup and
   * publication of the new move atomic with respect to Timer 0.
   */
  uint32_t interrupt_mask;
  __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(interrupt_mask) :: "memory");
  bool const accepted = active == STEPPER_CHANNEL_COUNT &&
                        held == (powered ? channel : STEPPER_CHANNEL_COUNT) && !hal_fault_latched();
  if (accepted) {
    /* Prepare electrical direction and driver state before the setup delay.
     * A signal-only burst holds this socket's enable inactive throughout.
     */
    gpio_write(pins[channel].dir, dir_high);
    gpio_write(pins[channel].enable, !powered);
    continuous_scope = continuous;
    remaining = count;
    low_us = period_us - STEP_HIGH_US;
    step_high = false;
    active = channel;
    /* For pulses, allow DIR and ENABLE to settle before the first edge.
     * Scope output holds ENABLE inactive and uses equal half-periods.
     */
    TIMER0_MCR = continuous ? TIMER_MATCH0_PERIODIC : TIMER_MATCH0_ONE_SHOT;
    arm_edge(continuous ? SCOPE_HALF_PERIOD_US : STEP_SETUP_US);
  }
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
  return accepted;
}

bool stepper_start_scope_y(bool dir_high) {
  /* Retain a finite train for the UART bench command. */
  return start_waveform(STEPPER_Y, dir_high, SCOPE_STEP_COUNT, SCOPE_PERIOD_US,
                        false, false);
}

bool stepper_start_continuous_scope_y(bool dir_high) {
  /* Only the LCD scope mode can request an unlimited, disabled-driver test.
   * The edge count is unused when continuous is true.
   */
  return start_waveform(STEPPER_Y, dir_high, 0u, SCOPE_PERIOD_US, false, true);
}

bool stepper_continuous_scope_y_running(void) {
  /* An idle timer may retain the last request's mode. Check both fields.
   * This is a foreground query and only the continuous request sets the mode.
   */
  return active == STEPPER_Y && continuous_scope;
}

void stepper_stop_continuous_scope_y(void) {
  /* Leaving the LCD scope screen must only cancel its continuous train. */
  if (stepper_continuous_scope_y_running()) {
    stepper_stop();
  }
}

bool stepper_bench_enabled(stepper_channel_t channel) {
  /* Report the commanded hold. The driver provides no ENABLE feedback. */
  return channel < STEPPER_CHANNEL_COUNT && held == channel;
}

bool stepper_bench_running(stepper_channel_t channel) {
  /* Timer completion clears active while retaining the commanded hold. */
  return stepper_bench_enabled(channel) && active == channel;
}

bool stepper_bench_enable(stepper_channel_t channel) {
  /* The caller verifies current first. Reject an unqualified socket and
   * keep an existing waveform or hold under its original owner.
   */
  if (!tmc2209_supported(channel) || hal_fault_latched() ||
      active != STEPPER_CHANNEL_COUNT || held != STEPPER_CHANNEL_COUNT) {
    return false;
  }
  /* The populated socket uses active-low ENABLE. */
  gpio_write(pins[channel].enable, false);
  held = channel;
  return true;
}

void stepper_bench_disable(stepper_channel_t channel) {
  /* Leave independent signal tests alone if this feeder holds no driver. */
  if (stepper_bench_enabled(channel)) {
    stepper_stop();
  }
}

bool stepper_bench_move(stepper_channel_t channel, bool dir_high, uint16_t pulses) {
  /* Bound the jog before arming the timer. Every count is a STEP rising
   * edge regardless of the driver's input microstepping.
   */
  return start_waveform(channel, dir_high, pulses, JOG_PERIOD_US, true, false);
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
    gpio_write(pins[held].enable, true);
  }
  held = STEPPER_CHANNEL_COUNT;
  finish_burst();
  __asm volatile("msr primask, %0" :: "r"(interrupt_mask) : "memory");
}

void TIMER0_IRQHandler(void) {
  /* Only a match for an active burst can change a pin. Acknowledge it
   * before rearming and drain the peripheral write before exception return.
   */
  if ((TIMER0_IR & TIMER_MATCH0_FLAG) == 0u) {
    return;
  }
  TIMER0_IR = TIMER_MATCH0_FLAG;
  __asm volatile("dsb" ::: "memory");
  if (active == STEPPER_CHANNEL_COUNT) {
    return;
  }

  /* Emit at most one edge per match to bound interrupt work. */
  step_high = !step_high;
  gpio_write(pins[active].step, step_high);

  /* Periodic scope matches are already armed by hardware. Only finite
   * waveforms need to schedule the next high or low interval in software.
   */
  if (continuous_scope) {
    return;
  }

  /* Count rising edges for finite moves and complete on the last falling
   * edge, after the final pulse has had its full high interval.
   */
  if (step_high) {
    --remaining;
    arm_edge(STEP_HIGH_US);
  } else if (remaining != 0u) {
    arm_edge(low_us);
  } else {
    finish_burst();
  }
}
