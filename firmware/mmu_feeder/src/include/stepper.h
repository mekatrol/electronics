/* Foreground interface for asynchronous STEP/DIR moves and scope tests. The timer
 * interrupt owns pulse generation so callers can return to other work.
 */
#ifndef STEPPER_H
#define STEPPER_H

#include <stdbool.h>
#include <stdint.h>

/* Logical channels in board socket order. Values also index the board's
 * verified-enable bit mask, with X at bit zero.
 */
typedef enum {
  STEPPER_X,
  STEPPER_Y,
  STEPPER_Z,
  STEPPER_E0,
  STEPPER_E1,
  STEPPER_CHANNEL_COUNT
} stepper_channel_t;

/* Initialize safe pin levels and the idle timer before enabling interrupts. */
void stepper_initialize(void);

/* Submit from the foreground. Count is in rising STEP edges, period is in
 * microseconds, and dir_high selects the electrical DIR level. With energize
 * false, only STEP and DIR are exercised. Returns false for a busy timer,
 * latched fault, invalid request or unverified driver enable.
 */
bool stepper_start(stepper_channel_t channel, bool dir_high, uint32_t count,
                   uint32_t period_us, bool energize);

/* Submit the fixed Y oscilloscope train with the driver held disabled.
 * Returns the same acceptance status as stepper_start.
 */
bool stepper_start_scope_y(bool dir_high);

/* Run the fixed Y scope waveform until stopped, with ENABLE inactive. */
bool stepper_start_continuous_scope_y(bool dir_high);

/* Report whether the continuous Y scope request currently owns the timer. */
bool stepper_continuous_scope_y_running(void);

/* Cancel only the continuous Y scope request, if active. */
void stepper_stop_continuous_scope_y(void);

/* Cancel the active burst and return its STEP and ENABLE to idle. Call
 * from the foreground or the board fault handler.
 */
void stepper_stop(void);

#endif
