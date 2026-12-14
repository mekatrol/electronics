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

/* X bench controls. Calibrated indicates an available pulse count per turn.
 * Enabled reports the commanded hold, and
 * running reports whether a turn request is still emitting pulses.
 */
bool stepper_x_bench_calibrated(void);
bool stepper_x_bench_enabled(void);
bool stepper_x_bench_running(void);

/* Engage X without emitting steps after the panel verifies the driver
 * current over UART. Disable cancels a move and releases X.
 */
bool stepper_x_bench_enable(void);
void stepper_x_bench_disable(void);

/* Move an enabled X motor by the specified whole turns if calibrated, or
 * in units of 100 pulses otherwise. X stays enabled after this finite move.
 */
bool stepper_x_bench_move(bool dir_high, uint8_t count);

/* Cancel the active burst and release any independent X hold. Call
 * from the foreground or the board fault handler.
 */
void stepper_stop(void);

#endif
