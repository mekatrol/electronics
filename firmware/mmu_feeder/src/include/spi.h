/* Hardware SPI byte transport for the SD card. Each transfer sends and
 * receives eight bits simultaneously. Card selection is managed by the
 * caller. Initialization uses a slow clock before the card is ready.
 */

#ifndef SPI_H
#define SPI_H

#include <stdbool.h>
#include <stdint.h>

void spi_initialize_sd(void);
uint8_t spi_transfer(uint8_t value);
void spi_set_slow(bool slow);

#endif
