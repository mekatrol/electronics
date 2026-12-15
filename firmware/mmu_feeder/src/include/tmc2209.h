/* Asynchronous configuration of the TMC2209 in a supported SKR socket.
 * The panel keeps ENABLE inactive while this module programs and verifies
 * the driver's current scales and 1/8 STEP resolution over the separate
 * single-wire driver UART. The same timer also reads StallGuard diagnostic
 * samples during powered bench motion.
 */
#ifndef TMC2209_H
#define TMC2209_H

#include "stepper.h"

/* Result of polling a configuration or load read transaction. The terminal states are
 * consumed by the caller and the next poll returns IDLE.
 */
typedef enum {
  TMC2209_IDLE,
  TMC2209_PENDING,
  TMC2209_CONFIGURED,
  TMC2209_STALL_SAMPLE, /* A validated SG_RESULT value was delivered. */
  TMC2209_FAILED,
} tmc2209_result_t;

/* Report whether the socket has a mapped TMC2209 UART. The caller still
 * needs a verified configuration transaction before enabling the driver. */
bool tmc2209_supported(stepper_channel_t channel);

/* Start a fresh configuration attempt at boot or before enable. Current is in
 * units of 1/32 of the driver's analog reference limit. Returns false if
 * the request cannot start. Stall testing selects StealthChop at all
 * speeds and disables automatic current scaling to keep the load comparable.
 */
bool tmc2209_configure(stepper_channel_t channel, uint8_t current, bool stall_test);

/* Request one SG_RESULT read on the socket just configured for stall
 * testing. Timer 1 must be idle. Call after the motor starts rotating.
 */
bool tmc2209_request_stall_sample(void);

/* Advance the active transaction without waiting. Write the raw load through
 * the caller-owned pointer only when returning TMC2209_STALL_SAMPLE.
 */
tmc2209_result_t tmc2209_service(uint16_t *stall_load);

/* Cancel configuration or a pending load read and release the data wire. */
void tmc2209_cancel(void);

#endif
