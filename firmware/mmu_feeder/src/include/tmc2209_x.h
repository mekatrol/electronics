/* Asynchronous configuration of the TMC2209 in the SKR's X socket.
 * The panel keeps ENABLE inactive while this module programs and verifies
 * the driver's current scales over the separate single-wire driver UART.
 */
#ifndef TMC2209_X_H
#define TMC2209_X_H

#include <stdbool.h>

/* Result of polling the configuration transaction. The terminal states are
 * consumed by the caller and the next poll returns IDLE.
 */
typedef enum {
  TMC2209_X_IDLE,
  TMC2209_X_PENDING,
  TMC2209_X_CONFIGURED,
  TMC2209_X_FAILED,
} tmc2209_x_result_t;

/* Start a fresh configuration attempt before each enable. */
void tmc2209_x_configure(void);

/* Advance the transaction without waiting for a byte or a timeout. */
tmc2209_x_result_t tmc2209_x_service(void);

/* Cancel configuration and release the bidirectional data wire. */
void tmc2209_x_cancel(void);

#endif
