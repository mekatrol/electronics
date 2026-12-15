/* SD-backed preferences for filament metadata, stepper limits and panel options. Set startup
 * defaults before calling service. Queue writes or an explicit reset through
 * the request functions. Loading tells the UI when persisted settings may
 * still replace runtime values.
 */

#ifndef FEEDER_SETTINGS_H
#define FEEDER_SETTINGS_H

#include "feeder_state.h"

void feeder_settings_defaults(feeder_controller_t *controller);
/* Advance card work and timestamp any resulting footer message in ms. */
void feeder_settings_service(feeder_controller_t *controller, uint32_t now_ms);
/* Queue storage work and timestamp the pending message with the current tick. */
void feeder_settings_changed(const feeder_controller_t *controller, uint32_t now_ms);
void feeder_settings_initialize_card(const feeder_controller_t *controller, uint32_t now_ms);
bool feeder_settings_loading(void);

#endif
