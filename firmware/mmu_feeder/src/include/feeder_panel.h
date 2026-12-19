/* Board-specific wiring for the rotary encoder, pushbutton, LCD and LEDs.
 * Initialize once with a shared controller. Call input frequently for switch
 * decoding and display periodically to refresh one LCD page.
 */

#ifndef FEEDER_PANEL_H
#define FEEDER_PANEL_H

#include "feeder_state.h"

void feeder_panel_initialize(feeder_controller_t *controller);
void feeder_panel_input(void);
void feeder_panel_display(void);

/* Request or release one feeder from foreground MMU code after panel
 * initialization. The index is zero-based. A successful start waits for fresh
 * feedback and driver UART verification before stepping. Several requests
 * may coexist. Leaving a feeder's Sensor screen releases its request.
 */
bool feeder_panel_request_servo(uint8_t index, bool active);

/* Revoke every feedback request. A fresh request is needed to restart. */
void feeder_panel_stop_servo(void);

#endif
