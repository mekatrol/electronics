#ifndef SPI_H
#define SPI_H

#include <stdbool.h>
#include <stdint.h>

void spi_initialize_sd(void);
uint8_t spi_transfer(uint8_t value);
void spi_set_slow(bool slow);

#endif
