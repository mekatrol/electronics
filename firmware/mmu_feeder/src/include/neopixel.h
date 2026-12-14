/* Send one RGB color to every LED on the addressable chain. The pin is a
 * board GPIO identifier, component intensities are bytes and pixel_count
 * specifies how many 24-bit values are emitted.
 */

#ifndef NEOPIXEL_H
#define NEOPIXEL_H

#include <stdint.h>

void neopixel_write_rgb_chain(uint32_t pin, uint8_t red, uint8_t green,
                              uint8_t blue, uint32_t pixel_count);

#endif // NEOPIXEL_H
