/* Decoder state kept by the caller between samples. Seed previous with the
 * initial two-bit A/B state and pressed with the initial switch state. Each
 * call returns a signed knob movement and writes whether there was a new
 * debounced press.
 */

#ifndef ENCODER_H
#define ENCODER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  /* Previous two-bit sample, with signal A in bit 1 and B in bit 0. Seed
   * it from the pins before polling.
   */
  uint8_t previous;
  /* Signed sum of valid quadrature transitions toward the next detent.
   * Cleared after a full detent or an ambiguous transition.
   */
  int8_t steps;
  /* Consecutive samples that disagree with the debounced button state. At
   * one sample per millisecond, twenty matching new samples accept a
   * change.
   */
  uint8_t button_samples;
  /* Debounced button state. True means held down, independent of the GPIO
   * signal polarity.
   */
  bool pressed;
} encoder_t;

/* Sample once per millisecond. Return -1, 0 or 1 detents and report presses. */
int8_t encoder_sample(encoder_t *encoder, uint8_t ab, bool down, bool *click);

#endif
