/* SD-backed preferences for filament metadata, stepper limits and backlight. Set startup
 * defaults before calling service. Queue writes or an explicit reset through
 * the request functions. Loading tells the UI when persisted settings may
 * still replace runtime values.
 */

#ifndef FEEDER_SETTINGS_H
#define FEEDER_SETTINGS_H

#include "feeder_state.h"

void feeder_settings_defaults(feeder_controller_t *controller);
void feeder_settings_service(feeder_controller_t *controller);
void feeder_settings_changed(void);
void feeder_settings_initialize_card(void);
bool feeder_settings_loading(void);
const char *feeder_settings_status(void);

#endif
