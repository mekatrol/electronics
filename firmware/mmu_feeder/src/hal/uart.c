/* UART sends bytes as timed bits on separate transmit and receive wires
 * without a clock wire. Software buffers bridge the timing difference
 * between foreground tasks and the hardware queues. The current application
 * uses UART for diagnostic loopback.
 */

#include <stdbool.h>
#include <stdint.h>

#include "uart.h"

#define PINSEL0 (*(volatile uint32_t *)0x4002C000u)
#define PCLKSEL0 (*(volatile uint32_t *)0x400FC1A8u)
#define PCONP (*(volatile uint32_t *)0x400FC0C4u)
/* Several functions share a register address. Direction of access and the
 * divisor-access bit in the line-control register determine which function
 * is used.
 */
#define U0RBR (*(volatile uint32_t *)0x4000C000u)
#define U0THR (*(volatile uint32_t *)0x4000C000u)
#define U0DLL (*(volatile uint32_t *)0x4000C000u)
#define U0DLM (*(volatile uint32_t *)0x4000C004u)
#define U0FCR (*(volatile uint32_t *)0x4000C008u)
#define U0LCR (*(volatile uint32_t *)0x4000C00Cu)
#define U0LSR (*(volatile uint32_t *)0x4000C014u)

/* Each circular buffer keeps the index of its oldest byte and the number of
 * occupied slots. The tail can be computed from those two values.
 */
#define UART_BUFFER_SIZE (64u)
static uint8_t rx_buffer[UART_BUFFER_SIZE];
static uint8_t tx_buffer[UART_BUFFER_SIZE];
static uint8_t rx_read;
static uint8_t rx_count;
static uint8_t tx_read;
static uint8_t tx_count;

void uart_initialize(void) {
  /* =|Supply UART0 with power and the CPU clock, and route the transmit and
   * receive functions to their pins.
   */
  PCONP |= 1u << 3u;
  PCLKSEL0 = (PCLKSEL0 & ~(3u << 6u)) | (1u << 6u);
  PINSEL0 = (PINSEL0 & ~((3u << 4u) | (3u << 6u))) | (1u << 4u) | (1u << 6u);
  /* Temporarily expose the baud-rate divisor registers while retaining the
   * eight-bit frame setting.
   */
  U0LCR = 0x83u;
  U0DLL = 65u; /* 120 MHz / (16 * 115200), rounded. */
  U0DLM = 0u;
  /* Restore normal data access with eight bits, no parity and one stop bit.
   * Enable and clear the hardware queues.
   */
  U0LCR = 0x03u;
  U0FCR = 0x07u;
}

bool uart_write_byte(uint8_t value) {
  uint8_t index;
  /* Signal backpressure if the software transmit queue is full. Otherwise
   * append at the wrapped tail.
   */
  if (tx_count == UART_BUFFER_SIZE) {
    return false;
  }
  index = (uint8_t)((tx_read + tx_count) % UART_BUFFER_SIZE);
  tx_buffer[index] = value;
  tx_count++;
  return true;
}

bool uart_read_byte(uint8_t *value) {
  /* Tell the caller whether a byte was available without modifying the
   * output on an empty queue.
   */
  if (rx_count == 0u) {
    return false;
  }
  *value = rx_buffer[rx_read];
  rx_read = (uint8_t)((rx_read + 1u) % UART_BUFFER_SIZE);
  rx_count--;
  return true;
}

void uart_service(void) {
  /* Take at most one byte from the hardware receive queue when there is room
   * in software.
   */
  if (((U0LSR & 1u) != 0u) && (rx_count < UART_BUFFER_SIZE)) {
    uint8_t const index = (uint8_t)((rx_read + rx_count) % UART_BUFFER_SIZE);
    rx_buffer[index] = (uint8_t)U0RBR;
    rx_count++;
  }
  /* Send at most one queued byte if the transmit holding register is ready.
   */
  if (((U0LSR & (1u << 5u)) != 0u) && (tx_count != 0u)) {
    U0THR = tx_buffer[tx_read];
    tx_read = (uint8_t)((tx_read + 1u) % UART_BUFFER_SIZE);
    tx_count--;
  }
}
