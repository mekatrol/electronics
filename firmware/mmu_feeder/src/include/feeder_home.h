/* Home screen page composition and the spool labels reused in menus. */

#ifndef FEEDER_HOME_H
#define FEEDER_HOME_H

#include "display.h"
#include "feeder_state.h"

enum {
  FEEDER_HOME_ARROW_FRAMES = 4u, /* Quarter-turn orientations in one revolution. */
  FEEDER_HOME_COLUMNS = DISPLAY_TEXT_COLUMNS, /* Printable columns in a menu or status line. */
};

/* Label lookups expect values within the matching enum range. */
const char *feeder_material_label(feeder_material_t material);
const char *feeder_color_label(feeder_color_t color);

/* Render one valid LCD page into the caller's full-width buffer. Selection
 * is a zero-based feeder index, followed by Setup at FEEDER_CHANNEL_COUNT. The arrow frame is a
 * zero-based quarter-turn index below FEEDER_HOME_ARROW_FRAMES. When
 * emulate_icons is true, feeder tiles use a fixed artwork demonstration.
 */
void feeder_home_page(const feeder_controller_t *controller, uint8_t selected,
                      bool emulate_icons, uint8_t arrow_frame, uint8_t page, uint8_t pixels[DISPLAY_WIDTH_PIXELS]);

#endif
