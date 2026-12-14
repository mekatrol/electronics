#ifndef FEEDER_HOME_H
#define FEEDER_HOME_H

#include "feeder_state.h"

#define FEEDER_HOME_COLUMNS 21u

/* Format one LCD page. Page zero is the header, pages 1–5 are channels. */
void feeder_home_line(const feeder_controller_t *controller, uint8_t page,
                      char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
