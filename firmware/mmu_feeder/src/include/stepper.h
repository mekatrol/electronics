/* Foreground interface for asynchronous STEP/DIR moves and scope tests. The timer
 * interrupt owns pulse generation so callers can return to other work.
 */
#ifndef STEPPER_H
#define STEPPER_H

#include <stdbool.h>
#include <stdint.h>

/* Logical channels in board socket order. */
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

/* Submit the fixed Y oscilloscope train with the driver held disabled.
 * Returns false if the timer is in use or the board fault is latched.
 */
bool stepper_start_scope_y(bool dir_high);

/* Run the fixed Y scope waveform until stopped, with ENABLE inactive. */
bool stepper_start_continuous_scope_y(bool dir_high);

/* Report whether the continuous Y scope request currently owns the timer. */
bool stepper_continuous_scope_y_running(void);

/* Cancel only the continuous Y scope request, if active. */
void stepper_stop_continuous_scope_y(void);

/* Report the commanded hold and whether this socket is emitting jog pulses. */
bool stepper_bench_enabled(stepper_channel_t channel);
bool stepper_bench_running(stepper_channel_t channel);

/* Claim one supported socket after verifying its current over driver UART.
 * Disable cancels that socket's jog and releases the hold.
 */
bool stepper_bench_enable(stepper_channel_t channel);
void stepper_bench_disable(stepper_channel_t channel);

/* Emit a finite jog of up to 2000 STEP pulses at 200 pulses/s. The driver
 * remains enabled on completion. Direction is the electrical DIR level.
 */
bool stepper_bench_move(stepper_channel_t channel, bool dir_high, uint16_t pulses);

/* Cancel the active burst, pending driver configuration and any hold. Call
 * from the foreground or the board fault handler.
 */
void stepper_stop(void);

#endif
