#ifndef ENCODER_H
#define ENCODER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  uint8_t previous;
  int8_t steps;
  uint8_t button_samples;
  bool pressed;
} encoder_t;

/* Sample once per millisecond. Return -1, 0 or 1 detents and report presses. */
int8_t encoder_sample(encoder_t *encoder, uint8_t ab, bool down, bool *click);

#endif
