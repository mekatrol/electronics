/* Board-specific wiring for the rotary encoder, pushbutton, LCD and LEDs.
 * Initialize once with a shared controller. Call input frequently for switch
 * decoding and display periodically to refresh one LCD page.
 */

#ifndef FEEDER_PANEL_H
#define FEEDER_PANEL_H

#include "feeder_settings.h"

void feeder_panel_initialize(feeder_controller_t *controller);
void feeder_panel_input(void);
void feeder_panel_display(void);

/* Export committed settings once startup or SD reset has finished. */
bool feeder_panel_read_config(uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]);

typedef enum {
  FEEDER_PANEL_CONFIG_OK, /* Settings applied in RAM and queued for SD save. */
  FEEDER_PANEL_CONFIG_INVALID, /* Image version, CRC or settings are invalid. */
  FEEDER_PANEL_CONFIG_BUSY, /* The panel, motors or storage are busy. */
} feeder_panel_config_result_t;

/* Apply a validated configuration from foreground code while idle. */
feeder_panel_config_result_t feeder_panel_write_config(
    const uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]);

/* Outcome of a foreground host selection request. */
typedef enum {
  FEEDER_PANEL_SELECTION_OK, /* Requested selection was applied. */
  FEEDER_PANEL_SELECTION_INVALID, /* The zero-based feeder index is out of range. */
  FEEDER_PANEL_SELECTION_FAULT, /* The board fault latch blocks activation. */
  FEEDER_PANEL_SELECTION_UNLOADED, /* The feeder has no confirmed loaded state. */
} feeder_panel_selection_result_t;

/* Set a zero-based feeder's RAM-only feedback selection from foreground
 * code. Selecting requires recorded loaded filament and a healthy board.
 * Rejection leaves the selection intact. LCD overrides pause the selection
 * while in effect. Motion requires fresh feedback and verified driver setup.
 */
feeder_panel_selection_result_t feeder_panel_request_servo(uint8_t index, bool active);

/* Read selected feeders as bits 0 through 4, independent of motor motion. */
uint8_t feeder_panel_active_feeders(void);

/* Revoke all selections and stop feedback and bench outputs immediately. */
void feeder_panel_stop_servo(void);

#endif
