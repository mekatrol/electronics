/* Foreground interface for asynchronous STEP/DIR jogs, Sensor streaming and stall tests. The timer
 * interrupt owns pulse generation so callers can return to other work.
 */
#ifndef STEPPER_H
#define STEPPER_H

#include "feeder_state.h"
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

/* Report the commanded hold and whether this socket is emitting jog pulses. */
bool stepper_bench_enabled(stepper_channel_t channel);
bool stepper_bench_running(stepper_channel_t channel);

/* Claim one supported socket after verifying its current over driver UART.
 * The hold expires after idle_seconds at rest, starting at enable or the
 * end of the last move. Pass a whole-second value in the feeder settings
 * range. Disable cancels that socket's jog and releases the hold.
 */
bool stepper_bench_enable(stepper_channel_t channel, uint8_t idle_seconds);
void stepper_bench_disable(stepper_channel_t channel);

/* Emit a finite jog of up to 30,000 STEP pulses at the commanded rate. The driver
 * stays enabled for the idle timeout after completion. Direction is the
 * electrical DIR level.
 */
bool stepper_bench_move(stepper_channel_t channel, bool dir_high, uint16_t pulses,
                        uint16_t pulses_per_second);

/* Maximum rate magnitude per feedback stream, in STEP pulses/s. */
enum { STEPPER_SENSOR_MAX_PPS = FEEDER_STEP_RATE_MAX_PPS };

/* Start or update an active Sensor stream. The caller verifies driver
 * current and supplies a nonzero target in STEP pulses/s and an absolute
 * millisecond expiry. Timer 0 ramps increases and applies reductions
 * immediately. Same-direction updates keep STEP phase. Stop before changing DIR.
 * Other Sensor sockets can run in parallel. Bench holds are exclusive.
 */
bool stepper_sensor_set_rate(stepper_channel_t channel, bool dir_high,
                             uint16_t pulses_per_second, uint32_t deadline_ms);

/* Release only this Sensor stream without canceling peer streams or UART. */
void stepper_sensor_stop(stepper_channel_t channel);

/* Report whether the selected socket owns an active Sensor waveform. */
bool stepper_sensor_running(stepper_channel_t channel);

/* Read the current unsigned phase-accumulator rate in STEP pulses/s.
 * Returns zero during setup, at the start of a ramp or when released.
 */
uint16_t stepper_sensor_applied_rate(stepper_channel_t channel);

/* Change the target rate of an active waveform, in whole STEP pulses/s.
 * Accepts 50–20,000 pulses/s. Timer 0 approaches the rate at pulse boundaries
 * while preserving direction and the remaining count. Returns false for
 * an idle socket or a rate outside the timer range.
 */
bool stepper_set_speed(stepper_channel_t channel, uint16_t pulses_per_second);

/* Stall-test speeds are in STEP pulses per second. The measurement
 * default is 1/2 rev/s on the bench motor with 1600 pulses per revolution.
 */
enum {
  STEPPER_STALL_MIN_PPS = 100u, /* Slowest selectable speed, 1/16 rev/s on the bench motor. */
  STEPPER_STALL_DEFAULT_PPS = 800u, /* Use the same measurement target for feed and retract. */
  STEPPER_STALL_MAX_PPS = 1600u, /* Cap at the previous diagnostic speed. */
  STEPPER_STALL_INCREMENT_PPS = 100u, /* One detent changes speed by 1/16 rev/s. */
};

/* Start rotation at the low-speed ramp entry. Pass the electrical DIR
 * level and then command the test target. Timer 0 ramps at pulse boundaries.
 */
bool stepper_start_stall_test(stepper_channel_t channel, bool dir_high);

/* Set the live target for an active stall test in STEP pulses per second.
 * Timer 0 approaches the target at pulse boundaries.
 */
void stepper_stall_set_speed(stepper_channel_t channel, uint16_t pulses_per_second);

/* Report whether this stall test has reached the requested STEP period. */
bool stepper_stall_at_speed(stepper_channel_t channel);

/* Cancel all active waveforms, pending driver configuration and any hold. Call
 * from the foreground or the board fault handler.
 */
void stepper_stop(void);

#endif
