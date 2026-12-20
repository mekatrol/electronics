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

/* Set a zero-based feeder's RAM-only feedback selection from foreground
 * code. Any subset may be selected. LCD overrides pause that selection
 * while in effect. Motion requires fresh feedback and verified driver setup.
 */
bool feeder_panel_request_servo(uint8_t index, bool active);

/* Read selected feeders as bits 0 through 4, independent of motor motion. */
uint8_t feeder_panel_active_feeders(void);

/* Revoke all selections and stop feedback and bench outputs immediately. */
void feeder_panel_stop_servo(void);

#endif
