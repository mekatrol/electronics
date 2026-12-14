/* This diagnostic samples three analog inputs using the LPC1769 internal
 * analog-to-digital converter (ADC). An ADC turns voltage into an integer
 * count. The code retains raw samples without converting them to
 * temperatures or driving any heaters.
 */

#include <stdbool.h>
#include <stdint.h>

#include "temperature.h"

#define PCONP (*(volatile uint32_t *)0x400FC0C4u)
#define PINSEL1 (*(volatile uint32_t *)0x4002C004u)
#define AD0CR (*(volatile uint32_t *)0x40034000u)
#define AD0GDR (*(volatile uint32_t *)0x40034004u)

/* Each channel retains its last count and a flag that distinguishes a real
 * zero measurement from startup.
 */
static uint16_t samples[3];
static bool valid[3];
static uint8_t active_channel;

void temperature_initialize(void) {
  PCONP |= 1u << 12u;
  /* P0.23..25 functions 01 select AD0.0..2; no pull resistors. */
  PINSEL1 = (PINSEL1 & ~((3u << 14u) | (3u << 16u) | (3u << 18u))) |
            (1u << 14u) | (1u << 16u) | (1u << 18u);
  /* Turn on the converter, divide its clock and select the first input.
   */
  AD0CR = (1u << 21u) | (14u << 8u) | 1u;
}

void temperature_service(void) {
  /* Once conversion is done, extract the 12-bit value and rotate to the next
   * input.
   */
  if ((AD0GDR & (1u << 31u)) != 0u) {
    samples[active_channel] = (uint16_t)((AD0GDR >> 4u) & 0x0FFFu);
    valid[active_channel] = true;
    active_channel = (uint8_t)((active_channel + 1u) % 3u);
    AD0CR = (AD0CR & ~0xFFu) | (1u << active_channel);
  }
  /* Request a software-triggered conversion. Foreground service checks for
   * completion on a later call.
   */
  AD0CR = (AD0CR & ~(7u << 24u)) | (1u << 24u);
}

bool temperature_read_raw(uint8_t channel, uint16_t *sample) {
  /* Reject unknown inputs and startup reads before changing the caller's
   * output value.
   */
  if ((channel >= 3u) || !valid[channel]) {
    return false;
  }
  *sample = samples[channel];
  return true;
}
