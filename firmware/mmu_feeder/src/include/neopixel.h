#ifndef NEOPIXEL_H
#define NEOPIXEL_H

#include <stdint.h>

void neopixel_write_rgb_chain(uint32_t pin, uint8_t red, uint8_t green,
                              uint8_t blue, uint32_t pixel_count);

#endif // NEOPIXEL_H
