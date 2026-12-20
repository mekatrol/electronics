/* SD-backed preferences for filament metadata, stepper limits and panel options. Set startup
 * defaults before calling service. Queue writes or an explicit reset through
 * the request functions. Loading tells the UI when persisted settings may
 * still replace runtime values.
 */

#ifndef FEEDER_SETTINGS_H
#define FEEDER_SETTINGS_H

#include "feeder_state.h"

enum {
  FEEDER_SETTINGS_IMAGE_BYTES = 83u, /* Structured FEEDER.CFG bytes through CRC. */
};

/* Encode committed settings into caller-owned bytes. Import validates the
 * complete image before changing preferences. The caller manages operations
 * and persistence. Call both functions in the foreground. */
void feeder_settings_export(const feeder_controller_t *controller,
                            uint8_t record[FEEDER_SETTINGS_IMAGE_BYTES]);
bool feeder_settings_import(feeder_controller_t *controller,
                            const uint8_t record[FEEDER_SETTINGS_IMAGE_BYTES]);

void feeder_settings_defaults(feeder_controller_t *controller);
/* Advance card work and timestamp any resulting status message in ms. */
void feeder_settings_service(feeder_controller_t *controller, uint32_t now_ms);
/* Queue storage work and timestamp the pending message with the current tick. */
void feeder_settings_changed(const feeder_controller_t *controller, uint32_t now_ms);
void feeder_settings_initialize_card(const feeder_controller_t *controller, uint32_t now_ms);
bool feeder_settings_loading(void);

#endif
