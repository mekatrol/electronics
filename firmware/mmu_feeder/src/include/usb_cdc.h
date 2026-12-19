/* Native USB Communications Device Class (CDC) virtual serial port.
 * The foreground service echoes received bytes for bench connectivity checks.
 * The port has no access to motion control.
 */
#ifndef USB_CDC_H
#define USB_CDC_H

/* Start the USB controller with interrupts globally masked, as during boot.
 * If the oscillator or controller does not respond, the feeder can still boot.
 */
void usb_cdc_initialize(void);

/* Promote at most one received packet to an echo reply per scheduler pass.
 * The USB interrupt handles the actual packet transfers.
 */
void usb_cdc_service(void);

#endif
