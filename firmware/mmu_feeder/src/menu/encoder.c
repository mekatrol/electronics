/* The rotary encoder has two switch signals, A and B, whose transitions are
 * offset. Their order tells the firmware which way the knob turned. The
 * pushbutton is sampled separately because its contacts can briefly bounce
 * between levels.
 */

#include "encoder.h"

int8_t encoder_sample(encoder_t *encoder, uint8_t ab, bool down, bool *click) {
  /* Index the lookup with the previous two-bit state followed by the current
   * state. Each valid single-bit change contributes one signed step.
   */
  static const int8_t transitions[16] = {
      0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0,
  };
  /* Require twenty consecutive samples at the new button level before
   * accepting a change. Emit a click only on the stable press edge.
   */
  *click = false;
  if (down == encoder->pressed) {
    encoder->button_samples = 0;
  } else if (++encoder->button_samples == 20u) {
    encoder->pressed = down;
    encoder->button_samples = 0;
    *click = down;
  }

  /* A change of both bits skips an intermediate state, so discard the
   * partial rotation because its direction is ambiguous.
   */
  if ((encoder->previous ^ ab) == 3u) {
    encoder->steps = 0;
  } else {
    encoder->steps += transitions[encoder->previous * 4u + ab];
  }
  encoder->previous = ab;
  /* Report a knob movement after four consistent transitions and clear the
   * accumulator for the next detent, or physical notch.
   */
  if (encoder->steps == 4 || encoder->steps == -4) {
    int8_t direction = encoder->steps > 0 ? -1 : 1;
    encoder->steps = 0;
    return direction;
  }
  return 0;
}
