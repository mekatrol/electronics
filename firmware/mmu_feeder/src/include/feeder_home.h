#ifndef FEEDER_HOME_H
#define FEEDER_HOME_H

#include "feeder_state.h"

#define FEEDER_HOME_COLUMNS 21u

const char *feeder_material_label(feeder_material_t material);
const char *feeder_color_label(feeder_color_t color);

/* Format one LCD page. Page zero is the header, pages 1–5 are channels. */
void feeder_home_line(const feeder_controller_t *controller, uint8_t page,
                      char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
