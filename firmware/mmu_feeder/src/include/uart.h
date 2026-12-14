/* Buffered UART0 diagnostic link. A successful write queues a byte, and a
 * successful read removes one received byte. Service transfers at most one
 * byte in each direction per call.
 */

#ifndef UART_H
#define UART_H

#include <stdbool.h>
#include <stdint.h>

void uart_initialize(void);
bool uart_write_byte(uint8_t value);
bool uart_read_byte(uint8_t *value);
void uart_service(void);

#endif
