#ifndef TEMPERATURE_H
#define TEMPERATURE_H

#include <stdbool.h>
#include <stdint.h>

void temperature_initialize(void);
void temperature_service(void);
bool temperature_read_raw(uint8_t channel, uint16_t *sample);

#endif
