/* Native USB Communications Device Class (CDC) virtual serial port.
 * Foreground clients exchange bounded packets with the endpoint interrupt.
 * The transport has no access to motion control.
 */
#ifndef USB_CDC_H
#define USB_CDC_H

#include <stdbool.h>
#include <stdint.h>

enum {
  USB_CDC_PACKET_BYTES = 64u, /* Full-speed USB bulk endpoint packet capacity. */
};

/* Start USB with interrupts globally masked. The board can still boot if
 * the oscillator or controller does not respond.
 */
void usb_cdc_initialize(void);

/* Identify the current stream across USB reset, detach and host port close. */
uint32_t usb_cdc_epoch(void);

/* Copy one packet for this epoch or return zero if none is available. */
uint8_t usb_cdc_receive(uint32_t epoch, uint8_t bytes[USB_CDC_PACKET_BYTES]);

/* Copy one nonempty packet for this epoch if the transmit mailbox is free. */
bool usb_cdc_transmit(uint32_t epoch, const uint8_t *bytes, uint8_t length);

#endif
