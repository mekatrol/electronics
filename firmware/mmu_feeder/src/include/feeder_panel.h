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

/* Cancel local feedback and inhibit it until the current Sensor visit ends. */
void feeder_panel_stop_servo(void);

#endif
