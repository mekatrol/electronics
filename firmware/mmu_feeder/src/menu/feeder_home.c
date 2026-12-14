/* Format the home screen as fixed-width text rows. The panel adds the
 * selection highlight and sends the rendered pixels to the LCD.
 */

#include "feeder_home.h"

/* Use compact labels because each channel shares one line with its state,
 * material and color.
 */
static const char *const presence_labels[FEEDER_FILAMENT_PRESENCE_COUNT] = {
    "?",
    "-",
    "Y",
};

static const char *const state_labels[FEEDER_STATE_COUNT] = {
    "Idle", "Load", "Unld", "Retr", "Feed",
};

static const char *const material_labels[FEEDER_MATERIAL_COUNT] = {
    "-",  "PLA",  "PETG", "ASA", "PC",  "PVB", "ABS",  "HIPS",
    "PP", "FLEX", "PA",   "PPS", "PPA", "PVA", "BVOH", "Misc",
};

static const char *const color_labels[FEEDER_COLOR_COUNT] = {
    "-",    "Black",  "White", "Gray",  "Red",   "Orange", "Yellow", "Green",
    "Blue", "Purple", "Pink",  "Brown", "Clear", "Multi",  "Other",
};

/* Look up the display label using a valid material enum value.
 */
const char *feeder_material_label(feeder_material_t material) {
  return material_labels[material];
}

/* Look up the display label using a valid color enum value.
 */
const char *feeder_color_label(feeder_color_t color) {
  return color_labels[color];
}

/* Copy only the allocated number of characters so one field cannot spill
 * into the next.
 */
static void put_text(char *column, const char *text, uint8_t width) {
  while (width > 0 && *text != '\0') {
    *column++ = *text++;
    --width;
  }
}

void feeder_home_line(const feeder_controller_t *controller, uint8_t page,
                      char line[FEEDER_HOME_COLUMNS + 1u]) {
  /* Fill every column with spaces and terminate the string so shorter labels
   * leave a clean background.
   */
  for (uint8_t column = 0; column < FEEDER_HOME_COLUMNS; ++column) {
    line[column] = ' ';
  }
  line[FEEDER_HOME_COLUMNS] = '\0';

  /* Page zero is blank. Pages one through five represent human-readable
   * channel numbers and the next page is the setup entry.
   */
  if (page >= 1u && page <= FEEDER_CHANNEL_COUNT) {
    uint8_t channel = page - 1u;
    const feeder_filament_t *filament = &controller->filament[channel];
    line[0] = (char)('1' + channel);
    put_text(line + 2, presence_labels[filament->presence], 1);
    put_text(line + 4, state_labels[controller->channels[channel]], 5);
    put_text(line + 10, feeder_material_label(filament->material), 4);
    put_text(line + 15, feeder_color_label(filament->color), 6);
  } else if (page == FEEDER_CHANNEL_COUNT + 1u) {
    put_text(line, "[ Setup ]", FEEDER_HOME_COLUMNS);
  }
}
