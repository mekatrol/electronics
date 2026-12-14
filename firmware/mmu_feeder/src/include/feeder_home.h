/* Text formatting for channel summaries and the Setup row. The caller
 * provides room for 21 visible characters and a terminating zero. Label
 * lookups expect values inside the matching enum range.
 */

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
