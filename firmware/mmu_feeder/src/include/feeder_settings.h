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
