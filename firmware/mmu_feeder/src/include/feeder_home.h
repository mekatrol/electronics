/* Compose Home from controller settings and a panel snapshot of motor
 * motion. Also provide the spool labels reused in menus.
 */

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

/* Render one valid LCD page into the caller's full-width buffer. Optional
 * servo_rates contains one signed STEP pulse rate in pulses/s per feeder.
 * Positive is feed, negative is retract and zero means no feedback motion.
 * Pass NULL if there is no feedback motion to display. In active_feeders,
 * bit zero selects feeder 1 and successive bits select the remaining
 * feeders. Selected, loaded feeders get a status dot. The focus selection
 * is a zero-based feeder index, followed by Setup at FEEDER_CHANNEL_COUNT. The arrow frame is a
 * zero-based quarter-turn index below FEEDER_HOME_ARROW_FRAMES. When
 * emulate_icons is true, feeder tiles use a fixed artwork demonstration.
 */
void feeder_home_page(const feeder_controller_t *controller,
                      const int16_t servo_rates[FEEDER_CHANNEL_COUNT], uint8_t active_feeders,
                      uint8_t selected,
                      bool emulate_icons, uint8_t arrow_frame, uint8_t page, uint8_t pixels[DISPLAY_WIDTH_PIXELS]);

#endif
