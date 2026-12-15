/* Asynchronous configuration of the TMC2209 in a supported SKR socket.
 * The panel keeps ENABLE inactive while this module programs and verifies
 * the driver's current scales and 1/8 STEP resolution over the separate
 * single-wire driver UART.
 */
#ifndef TMC2209_H
#define TMC2209_H

#include "stepper.h"

/* Result of polling the configuration transaction. The terminal states are
 * consumed by the caller and the next poll returns IDLE.
 */
typedef enum {
  TMC2209_IDLE,
  TMC2209_PENDING,
  TMC2209_CONFIGURED,
  TMC2209_FAILED,
} tmc2209_result_t;

/* Report whether a socket is configured for powered driver UART use. */
bool tmc2209_supported(stepper_channel_t channel);

/* Start a fresh configuration attempt at boot or before enable. Current is in
 * units of 1/32 of the driver's analog reference limit. Returns false if
 * the request cannot start.
 */
bool tmc2209_configure(stepper_channel_t channel, uint8_t current);

/* Advance the transaction without waiting for a byte or a timeout. */
tmc2209_result_t tmc2209_service(void);

/* Cancel configuration and release the bidirectional data wire. */
void tmc2209_cancel(void);

#endif
