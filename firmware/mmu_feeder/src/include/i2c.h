/* Asynchronous two-wire bus transfer using a seven-bit device address. A
 * request may write, read, or write then read. Start queues one transfer and
 * polling advances it. The time arguments are milliseconds from the same
 * wrapping clock.
 */

#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  I2C_BUSY,
  I2C_DONE,
  I2C_ERROR,
} i2c_result_t;

void i2c_initialize(void);
/* Buffers must remain valid until polling returns a terminal result. */
bool i2c_start(uint8_t address, const uint8_t *write_data, uint8_t write_length,
               uint8_t *read_data, uint8_t read_length, uint32_t now);
i2c_result_t i2c_poll(uint32_t now);

#endif
