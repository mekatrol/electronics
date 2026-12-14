/* This is the panel menu state machine. An encoder turn changes the
 * highlighted entry or preview value. A press changes screens or returns an
 * action for the panel adapter to perform. Keeping those decisions here
 * allows host tests without LCD or switch hardware.
 */

#include "feeder_ui.h"

/* The channel menu label positions follow the option enum order used by
 * navigation and activation.
 */
static const char *const options[] = {
    "Load", "Unload", "Material type", "Material color", "Sensor", "Back",
};

enum { LOAD, UNLOAD, MATERIAL, COLOR, SENSOR, BACK };
enum { SETUP_INITIALIZE_SD, SETUP_BACKLIGHT, SETUP_BACK };
enum { BACKLIGHT_CANCEL = FEEDER_BACKLIGHT_COUNT };
static const char *const setup_options[] = {
    "Initialise SD card", "Backlight color", "Back",
};
static const char *const backlight_colors[FEEDER_BACKLIGHT_COUNT] = {
    "White", "Red", "Green", "Blue", "Yellow", "Cyan", "Magenta",
};

feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui) {
  /* Preview the selected backlight color while editing. The cancel entry
   * previews the saved color.
   */
  if (ui->screen == FEEDER_UI_BACKLIGHT && ui->value != BACKLIGHT_CANCEL) {
    return (feeder_backlight_t)ui->value;
  }
  return ui->controller->backlight;
}

/* Cycle an inclusive range so the encoder can traverse options continuously
 * in either direction.
 */
static uint8_t move(uint8_t value, uint8_t first, uint8_t last, bool forward) {
  if (forward) {
    return value == last ? first : value + 1u;
  }
  return value == first ? last : value - 1u;
}

void feeder_ui_move(feeder_ui_t *ui, bool forward) {
  /* Interpret a turn according to the screen. The home selection includes
   * one extra value for Setup after the five channels.
   */
  switch (ui->screen) {
    case FEEDER_UI_SENSOR:
      break;
    case FEEDER_UI_HOME:
      ui->channel = move(ui->channel, 0, FEEDER_CHANNEL_COUNT, forward);
      break;
    case FEEDER_UI_MENU:
      ui->option = move(ui->option, LOAD, BACK, forward);
      break;
    case FEEDER_UI_MATERIAL:
      ui->value = move(ui->value, FEEDER_MATERIAL_PLA,
                       FEEDER_MATERIAL_COUNT - 1u, forward);
      break;
    case FEEDER_UI_SETUP:
      ui->option = move(ui->option, SETUP_INITIALIZE_SD, SETUP_BACK, forward);
      break;
    case FEEDER_UI_BACKLIGHT:
      ui->value = move(ui->value, FEEDER_BACKLIGHT_WHITE,
                       BACKLIGHT_CANCEL, forward);
      break;
    /* Choose between the two confirmation choices based on the turn
     * direction.
     */
    case FEEDER_UI_SD_CONFIRM:
      ui->value = forward;
      break;
    case FEEDER_UI_COLOR:
      ui->value = move(ui->value, FEEDER_COLOR_BLACK,
                       FEEDER_COLOR_COUNT - 1u, forward);
      break;
  }
}

/* Load and unload record manual filament status during board bring-up. */
feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui) {
  /* First handle screens that do not require a channel's filament record.
   * Setup uses a sentinel selection outside the channel array.
   */
  switch (ui->screen) {
    case FEEDER_UI_HOME:
      if (ui->channel == FEEDER_CHANNEL_COUNT) {
        ui->option = SETUP_INITIALIZE_SD;
        ui->screen = FEEDER_UI_SETUP;
      } else {
        ui->option = LOAD;
        ui->screen = FEEDER_UI_MENU;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SETUP:
      /* Setup can return home, open a preview at the current backlight color
       * or open a reset prompt with cancellation selected.
       */
      if (ui->option == SETUP_BACK) {
        ui->screen = FEEDER_UI_HOME;
      } else if (ui->option == SETUP_BACKLIGHT) {
        ui->value = ui->controller->backlight;
        ui->screen = FEEDER_UI_BACKLIGHT;
      } else {
        ui->value = 0u;
        ui->screen = FEEDER_UI_SD_CONFIRM;
      }
      return FEEDER_UI_NO_CHANGE;
    /* Return to Setup and persist a color only if the user selected a real
     * color.
     */
    case FEEDER_UI_BACKLIGHT:
      ui->screen = FEEDER_UI_SETUP;
      if (ui->value == BACKLIGHT_CANCEL) {
        return FEEDER_UI_NO_CHANGE;
      }
      ui->controller->backlight = (feeder_backlight_t)ui->value;
      return FEEDER_UI_SAVE;
    /* Hand a confirmed reset to the panel adapter. Either answer closes the
     * prompt.
     */
    case FEEDER_UI_SD_CONFIRM:
      ui->screen = FEEDER_UI_SETUP;
      return ui->value ? FEEDER_UI_INITIALIZE_SD : FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SENSOR:
      ui->screen = FEEDER_UI_MENU;
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_MATERIAL:
    case FEEDER_UI_COLOR:
    case FEEDER_UI_MENU:
      break;
  }

  /* Only the channel menu and its two editors reach this point. A press in
   * an editor commits its selected value and requests a save.
   */
  feeder_filament_t *filament = &ui->controller->filament[ui->channel];
  if (ui->screen == FEEDER_UI_MATERIAL) {
    filament->material = (feeder_material_t)ui->value;
    ui->screen = FEEDER_UI_MENU;
    return FEEDER_UI_SAVE;
  }
  if (ui->screen == FEEDER_UI_COLOR) {
    filament->color = (feeder_color_t)ui->value;
    ui->screen = FEEDER_UI_MENU;
    return FEEDER_UI_SAVE;
  }

  /* Dispatch the selected channel action. Load and unload are operator-
   * reported status updates, while the other entries open a view or return
   * home.
   */
  switch (ui->option) {
    case LOAD:
    case UNLOAD:
      filament->presence = ui->option == LOAD ? FEEDER_FILAMENT_LOADED
                                             : FEEDER_FILAMENT_UNLOADED;
      ui->screen = FEEDER_UI_HOME;
      return FEEDER_UI_SAVE;
    case MATERIAL:
      ui->value = filament->material ? filament->material : FEEDER_MATERIAL_PLA;
      ui->screen = FEEDER_UI_MATERIAL;
      break;
    case COLOR:
      ui->value = filament->color ? filament->color : FEEDER_COLOR_BLACK;
      ui->screen = FEEDER_UI_COLOR;
      break;
    case SENSOR:
      ui->screen = FEEDER_UI_SENSOR;
      break;
    case BACK:
      ui->screen = FEEDER_UI_HOME;
      break;
  }
  return FEEDER_UI_NO_CHANGE;
}

bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]) {
  /* Delegate home rows to the fixed-width formatter and highlight the page
   * that matches the encoder selection.
   */
  if (ui->screen == FEEDER_UI_HOME) {
    feeder_home_line(ui->controller, page, line);
    return page == ui->channel + 1u;
  }

  /* Start with an empty row so unassigned pages clear old text. Page zero
   * displays the screen title.
   */
  line[0] = '\0';
  if (page == 0u) {
    if (ui->screen == FEEDER_UI_SETUP || ui->screen == FEEDER_UI_SD_CONFIRM ||
        ui->screen == FEEDER_UI_BACKLIGHT) {
      const char title[] = "Setup";
      for (uint8_t i = 0; i < sizeof(title); ++i) {
        line[i] = title[i];
      }
      return false;
    }
    const char title[] = "Feeder ";
    for (uint8_t i = 0; i < sizeof(title) - 1u; ++i) {
      line[i] = title[i];
    }
    line[sizeof(title) - 1u] = (char)('1' + ui->channel);
    line[sizeof(title)] = '\0';
    return false;
  }

  /* Choose the text and highlight independently for each screen. Pages with
   * no mapped row retain the empty string.
   */
  const char *label;
  bool selected = false;
  if (ui->screen == FEEDER_UI_MENU && page <= BACK + 1u) {
    label = options[page - 1u];
    selected = page == ui->option + 1u;
  } else if (ui->screen == FEEDER_UI_SENSOR) {
    switch (page) {
      case 1u: label = "Sensor"; break;
      case 4u: label = "Press to go back"; break;
      default: return false;
    }
  } else if (ui->screen == FEEDER_UI_SETUP) {
    if (page > SETUP_BACK + 1u) {
      return false;
    }
    label = setup_options[page - 1u];
    selected = page == ui->option + 1u;
  } else if (ui->screen == FEEDER_UI_SD_CONFIRM) {
    switch (page) {
      case 1u: label = "Reset all settings?"; break;
      case 2u: label = "Cancel"; selected = !ui->value; break;
      case 3u: label = "Reset and save"; selected = ui->value; break;
      default: return false;
    }
  } else if (ui->screen == FEEDER_UI_BACKLIGHT) {
    switch (page) {
      case 1u: label = setup_options[SETUP_BACKLIGHT]; break;
      case 2u:
        label = ui->value == BACKLIGHT_CANCEL ? "Cancel" : backlight_colors[ui->value];
        selected = true;
        break;
      case 4u:
        label = ui->value == BACKLIGHT_CANCEL ? "Press to go back" : "Press to save";
        break;
      default: return false;
    }
  } else if (ui->screen != FEEDER_UI_MENU && page == 1u) {
    label = options[ui->option];
  } else if (ui->screen != FEEDER_UI_MENU && page == 2u) {
    label = ui->screen == FEEDER_UI_MATERIAL
                ? feeder_material_label((feeder_material_t)ui->value)
                : feeder_color_label((feeder_color_t)ui->value);
    selected = true;
  } else if (ui->screen != FEEDER_UI_MENU && page == 4u) {
    label = "Press to save";
  } else {
    return false;
  }

  /* Bound the copy to the LCD text width and terminate the caller's buffer.
   */
  uint8_t column = 0;
  while (*label != '\0' && column < FEEDER_HOME_COLUMNS) {
    line[column++] = *label++;
  }
  line[column] = '\0';
  return selected;
}
