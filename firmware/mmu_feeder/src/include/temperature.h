/* Periodic raw sampling of the board's three internal ADC inputs used for
 * temperature diagnostics. Values are unsigned 12-bit counts. A read returns
 * false for an invalid channel or until that input has been sampled.
 */

#ifndef TEMPERATURE_H
#define TEMPERATURE_H

#include <stdbool.h>
#include <stdint.h>

void temperature_initialize(void);
void temperature_service(void);
bool temperature_read_raw(uint8_t channel, uint16_t *sample);

#endif
