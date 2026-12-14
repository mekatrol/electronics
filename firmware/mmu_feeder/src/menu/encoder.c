#include "encoder.h"

int8_t encoder_sample(encoder_t *encoder, uint8_t ab, bool down, bool *click) {
  static const int8_t transitions[16] = {
      0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0,
  };
  *click = false;
  if (down == encoder->pressed) {
    encoder->button_samples = 0;
  } else if (++encoder->button_samples == 20u) {
    encoder->pressed = down;
    encoder->button_samples = 0;
    *click = down;
  }

  if ((encoder->previous ^ ab) == 3u) {
    encoder->steps = 0;
  } else {
    encoder->steps += transitions[encoder->previous * 4u + ab];
  }
  encoder->previous = ab;
  if (encoder->steps == 4 || encoder->steps == -4) {
    int8_t direction = encoder->steps > 0 ? -1 : 1;
    encoder->steps = 0;
    return direction;
  }
  return 0;
}
