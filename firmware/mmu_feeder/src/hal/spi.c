/* The SD card uses Serial Peripheral Interface (SPI). Each clock pulse
 * shifts one bit out and one bit in at the same time. SSP1 generates those
 * pulses in hardware, while the SD driver controls which device is selected.
 */

#include <stdbool.h>
#include <stdint.h>

#include "spi.h"

#define PCONP (*(volatile uint32_t *)0x400FC0C4u)
#define PCLKSEL0 (*(volatile uint32_t *)0x400FC1A8u)
#define PINSEL0 (*(volatile uint32_t *)0x4002C000u)
#define SSP1CR0 (*(volatile uint32_t *)0x40030000u)
#define SSP1DR (*(volatile uint32_t *)0x40030008u)
#define SSP1SR (*(volatile uint32_t *)0x4003000Cu)
#define SSP1CPSR (*(volatile uint32_t *)0x40030010u)
#define SSP1CR1 (*(volatile uint32_t *)0x40030004u)

void spi_initialize_sd(void) {
  /* =|Supply power and choose the peripheral clock before configuring the
   * interface.
   */
  PCONP |= 1u << 10u;
  /* SSP1 uses CCLK / 2 (60 MHz with the 120 MHz core clock). */
  PCLKSEL0 = (PCLKSEL0 & ~(3u << 20u)) | (2u << 20u);
  /* Pause the interface during pin and frame configuration. Select eight-bit
   * frames and mode 0, with clock low between bytes and sampling on the
   * rising edge.
   */
  SSP1CR1 = 0u;
  PINSEL0 = (PINSEL0 & ~((3u << 14u) | (3u << 16u) | (3u << 18u))) |
            (2u << 14u) | (2u << 16u) | (2u << 18u);
  SSP1CR0 = 7u;
  SSP1CPSR = 150u; /* 400 kHz card initialization clock. */
  SSP1CR1 = 2u;
}

/* Use the slow clock until the card finishes initialization, then select the
 * faster transfer clock.
 */
void spi_set_slow(bool slow) {
  SSP1CPSR = slow ? 150u : 4u; /* 400 kHz or 15 MHz. */
}

uint8_t spi_transfer(uint8_t value) {
  /* Wait for space in the transmit hardware queue before writing a byte.
   */
  while ((SSP1SR & (1u << 1u)) == 0u) {
  }
  SSP1DR = value;
  /* Wait for the matching received byte and consume it. Both hardware waits
   * currently depend on SSP1 making progress.
   */
  while ((SSP1SR & (1u << 2u)) == 0u) {
  }
  return (uint8_t)SSP1DR;
}
