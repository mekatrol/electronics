/* This is the panel menu state machine. An encoder turn changes the
 * highlighted entry or preview value. A press changes screens or returns an
 * action for the panel adapter to perform. Keeping those decisions here
 * allows host tests without LCD or switch hardware.
 */

#include "feeder_ui.h"

/* Channel menu options are ordered for navigation and index the labels. */
enum {
  CHANNEL_LOAD,     /* Record filament as loaded and return home. */
  CHANNEL_UNLOAD,   /* Record filament as unloaded and return home. */
  CHANNEL_MATERIAL, /* Open the material editor for the selected channel. */
  CHANNEL_COLOR,    /* Open the filament color editor. */
  CHANNEL_SENSOR,   /* Open the sensor diagnostic view. */
  CHANNEL_STEPPER,  /* Open bench controls for the selected channel. */
  CHANNEL_BACK,     /* Return home. */
  CHANNEL_VISIBLE_ROWS = 6u, /* Leave the bottom page for SD status. */
};

/* Setup options are ordered for navigation and index the setup labels. */
enum {
  SETUP_INITIALIZE_SD, /* Ask for confirmation before resetting settings. */
  SETUP_BACKLIGHT,     /* Preview and choose a panel backlight color. */
  SETUP_BACK,          /* Return home. */
};

/* Six rows fit between the title and the SD status page. */
enum {
  STEPPER_BACK,
  STEPPER_ENABLE,
  STEPPER_CURRENT,
  STEPPER_JOG_COUNT,
  STEPPER_JOG_LOW,
  STEPPER_JOG_HIGH,
  STEPPER_SCOPE, /* Y-only entry for the existing continuous signal test. */
  STEPPER_VISIBLE_ROWS = 6u, /* Keep the bottom page available for SD. */
  STEPPER_SCOPE_FEEDER = 1u, /* Feeder 2 is wired to the Y socket. */
  STEPPER_DECIMAL_BASE = 10u, /* Display motor values in decimal. */
  STEPPER_DECIMAL_FIRST_PLACE = 1000u, /* Largest place in 2000 pulses. */
};

/* Scope rows use a single Start/Stop toggle and a separate direction choice. */
enum {
  SCOPE_Y_BACK,
  SCOPE_Y_DIRECTION,
  SCOPE_Y_TOGGLE,
};

enum {
  /* Place Cancel after the last color so it cannot index the color table. */
  BACKLIGHT_CANCEL = FEEDER_BACKLIGHT_COUNT,
  /* Place Setup after the five channel selections on the home screen. */
  UI_SETUP_SELECTION = FEEDER_CHANNEL_COUNT,
  /* Reserve the first LCD text page for the screen title. */
  UI_TITLE_PAGE = 0u,
  /* Begin options and prompts on the page below the title. */
  UI_FIRST_CONTENT_PAGE = 1u,
  /* Display the selected editor value below its label. */
  UI_VALUE_PAGE = 2u,
  /* Display the safe default choice below the SD reset prompt. */
  UI_SD_CANCEL_PAGE = 2u,
  /* Display the reset action below the cancel choice. */
  UI_SD_CONFIRM_PAGE = 3u,
  /* Leave a blank row after an editor value before the button hint. */
  UI_HINT_PAGE = 4u,
  /* Select cancellation by default and when turning backward. */
  UI_SD_CANCEL = 0u,
  /* Select reset when turning forward. */
  UI_SD_CONFIRM = 1u,
};

/* Shared captions keep the same wording across menus and editors. */
static const char back_label[] = "Back";
static const char cancel_label[] = "Cancel";
static const char return_hint[] = "Press to go back";
static const char save_hint[] = "Press to save";
static const char setup_title[] = "Setup";
static const char feeder_title_prefix[] = "Feeder ";
static const char sd_reset_prompt[] = "Reset all settings?";
static const char sd_reset_label[] = "Reset and save";

/* Designated indexes keep the captions tied to their actions. */
static const char *const options[] = {
    [CHANNEL_LOAD] = "Load",
    [CHANNEL_UNLOAD] = "Unload",
    [CHANNEL_MATERIAL] = "Material type",
    [CHANNEL_COLOR] = "Material color",
    [CHANNEL_SENSOR] = "Sensor",
    [CHANNEL_STEPPER] = "Stepper",
    [CHANNEL_BACK] = back_label,
};
static const char *const setup_options[] = {
    [SETUP_INITIALIZE_SD] = "Initialise SD card",
    [SETUP_BACKLIGHT] = "Backlight color",
    [SETUP_BACK] = back_label,
};
/* Electrical DIR labels stay meaningful before shaft direction is measured.
 * Current displays the exact fraction of the carrier's VREF limit.
 */
static const char scope_y_title[] = "Y scope test";
/* Scope labels describe electrical DIR and the action available now. */
static const char scope_dir_low[] = "DIR low";
static const char scope_dir_high[] = "DIR high";
static const char scope_start[] = "Start";
static const char scope_stop[] = "Stop (running)";

static const char motor_enable[] = "Enable";
static const char motor_disable[] = "Disable";
static const char motor_stop[] = "Stop + disable";
static const char motor_jog_low[] = "Jog DIR low";
static const char motor_jog_high[] = "Jog DIR high";
static const char motor_current[] = "Max current ";
static const char motor_pulses[] = "Jog steps ";
static const char motor_unverified[] = "Driver unverified";
static const char motor_rejected[] = "Request refused";
static const char motor_zero_current[] = "Current is zero";
static const char motor_configuring[] = "Setting current";
static const char motor_uart_failed[] = "Driver UART error";
static const char motor_running[] = "Moving";
static const char motor_edit[] = "Turn, press to save";
static const char motor_enabled[] = "Enabled";
static const char motor_disabled[] = "Stepper disabled";

/* Backlight captions follow the order of the saved color enum. */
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
  /* Wrap at the end in the direction selected by the encoder. */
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
      ui->channel = move(ui->channel, 0u, UI_SETUP_SELECTION, forward);
      break;
    case FEEDER_UI_MENU:
      ui->option = move(ui->option, CHANNEL_LOAD, CHANNEL_BACK, forward);
      break;
    case FEEDER_UI_MATERIAL:
      ui->value = move(ui->value, FEEDER_MATERIAL_PLA,
                       FEEDER_MATERIAL_COUNT - 1u, forward);
      break;
    case FEEDER_UI_SETUP:
      ui->option = move(ui->option, SETUP_INITIALIZE_SD, SETUP_BACK, forward);
      break;
    case FEEDER_UI_SCOPE_Y:
      /* Cycle through Back, direction and the Start/Stop toggle. */
      ui->value = move(ui->value, SCOPE_Y_BACK, SCOPE_Y_TOGGLE, forward);
      break;
    case FEEDER_UI_STEPPER:
      /* Rotate through rows, or adjust a pending value inside its range. */
      if (!ui->stepper_editing) {
        uint8_t const last = ui->channel == STEPPER_SCOPE_FEEDER
                                 ? STEPPER_SCOPE : STEPPER_JOG_HIGH;
        ui->value = move(ui->value, STEPPER_BACK, last, forward);
      } else {
        /* Clamp setting edits at the endpoints. A backward turn at the
         * shortest jog must keep that distance instead of selecting 2000.
         */
        bool const current = ui->value == STEPPER_CURRENT;
        uint8_t const first = current ? FEEDER_CURRENT_MIN : FEEDER_JOG_MIN;
        uint8_t const last = current ? FEEDER_CURRENT_MAX : FEEDER_JOG_MAX;
        if (forward && ui->stepper_preview < last) {
          ++ui->stepper_preview;
        } else if (!forward && ui->stepper_preview > first) {
          --ui->stepper_preview;
        }
      }
      break;
    case FEEDER_UI_BACKLIGHT:
      ui->value = move(ui->value, FEEDER_BACKLIGHT_WHITE,
                       BACKLIGHT_CANCEL, forward);
      break;
    /* Choose between the two confirmation choices based on the turn
     * direction.
     */
    case FEEDER_UI_SD_CONFIRM:
      ui->value = forward ? UI_SD_CONFIRM : UI_SD_CANCEL;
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
      if (ui->channel == UI_SETUP_SELECTION) {
        ui->option = SETUP_INITIALIZE_SD;
        ui->screen = FEEDER_UI_SETUP;
      } else {
        ui->option = CHANNEL_LOAD;
        ui->screen = FEEDER_UI_MENU;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SETUP:
      /* Setup can return home, open a preview at the current backlight color
       * or open the reset prompt with Cancel selected.
       */
      if (ui->option == SETUP_BACK) {
        ui->screen = FEEDER_UI_HOME;
      } else if (ui->option == SETUP_BACKLIGHT) {
        ui->value = ui->controller->backlight;
        ui->screen = FEEDER_UI_BACKLIGHT;
      } else {
        ui->value = UI_SD_CANCEL;
        ui->screen = FEEDER_UI_SD_CONFIRM;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SCOPE_Y:
      /* Back always requests cancellation so a scope run cannot outlive
       * its screen. The panel ignores cancellation when it owns no run.
       */
      if (ui->value == SCOPE_Y_BACK) {
        ui->screen = FEEDER_UI_STEPPER;
        ui->value = STEPPER_SCOPE;
        return FEEDER_UI_SCOPE_STOP;
      }
      /* Keep DIR steady throughout a run. Select the next direction while
       * stopped, and use the same toggle row to start or stop the output.
       */
      if (ui->value == SCOPE_Y_DIRECTION) {
        if (!ui->scope_running) {
          ui->scope_dir_high = !ui->scope_dir_high;
        }
        return FEEDER_UI_NO_CHANGE;
      }
      if (ui->scope_running) {
        return FEEDER_UI_SCOPE_STOP;
      }
      return ui->scope_dir_high ? FEEDER_UI_SCOPE_Y_HIGH : FEEDER_UI_SCOPE_Y_LOW;
    case FEEDER_UI_STEPPER: {
      feeder_stepper_settings_t *motor = &ui->controller->stepper[ui->channel];
      /* Clear transient errors on the next click. Back releases the driver
       * and preserves the Stepper highlight in the parent menu.
       */
      ui->stepper_rejected = false;
      ui->stepper_uart_failed = false;
      switch (ui->value) {
        case STEPPER_BACK:
          ui->screen = FEEDER_UI_MENU;
          return FEEDER_UI_STEPPER_DISABLE;
        case STEPPER_ENABLE:
          return ui->stepper_enabled || ui->stepper_configuring
                     ? FEEDER_UI_STEPPER_DISABLE : FEEDER_UI_STEPPER_ENABLE;
        case STEPPER_CURRENT:
        case STEPPER_JOG_COUNT: {
          /* Freeze jog-length edits while a move or enable is in progress.
           * A current edit can open immediately by releasing the driver.
           */
          bool const editing_current = ui->value == STEPPER_CURRENT;
          if (!editing_current && (ui->stepper_running || ui->stepper_configuring)) {
            break;
          }
          uint8_t *setting = editing_current ? &motor->current : &motor->jog;
          if (!ui->stepper_editing) {
            ui->stepper_preview = *setting;
            ui->stepper_editing = true;
            /* Cancel a pending enable or release an active hold before the
             * operator changes the scale. The next explicit Enable applies it.
             */
            if (editing_current && (ui->stepper_enabled || ui->stepper_configuring)) {
              return FEEDER_UI_STEPPER_DISABLE;
            }
          } else {
            /* Commit on the second click and skip a redundant card write. */
            ui->stepper_editing = false;
            if (*setting != ui->stepper_preview) {
              *setting = ui->stepper_preview;
              return FEEDER_UI_SAVE;
            }
          }
          break;
        }
        case STEPPER_SCOPE:
          /* Enter at Back with the motor released before the signal test. */
          ui->screen = FEEDER_UI_SCOPE_Y;
          ui->value = SCOPE_Y_BACK;
          return FEEDER_UI_STEPPER_DISABLE;
        case STEPPER_JOG_LOW:
        case STEPPER_JOG_HIGH:
          /* Either jog row doubles as Stop while the timer is active. */
          if (ui->stepper_running) {
            return FEEDER_UI_STEPPER_DISABLE;
          }
          return ui->value == STEPPER_JOG_HIGH ? FEEDER_UI_STEPPER_JOG_HIGH
                                               : FEEDER_UI_STEPPER_JOG_LOW;
      }
      return FEEDER_UI_NO_CHANGE;
    }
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
    /* Show the reset result on Home. Cancel returns to Setup so the user
     * can continue browsing its options.
     */
    case FEEDER_UI_SD_CONFIRM:
      if (ui->value == UI_SD_CONFIRM) {
        ui->screen = FEEDER_UI_HOME;
        return FEEDER_UI_INITIALIZE_SD;
      }
      ui->screen = FEEDER_UI_SETUP;
      return FEEDER_UI_NO_CHANGE;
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
    case CHANNEL_LOAD:
    case CHANNEL_UNLOAD:
      filament->presence = ui->option == CHANNEL_LOAD ? FEEDER_FILAMENT_LOADED
                                             : FEEDER_FILAMENT_UNLOADED;
      ui->screen = FEEDER_UI_HOME;
      return FEEDER_UI_SAVE;
    case CHANNEL_MATERIAL:
      ui->value = filament->material ? filament->material : FEEDER_MATERIAL_PLA;
      ui->screen = FEEDER_UI_MATERIAL;
      break;
    case CHANNEL_COLOR:
      ui->value = filament->color ? filament->color : FEEDER_COLOR_BLACK;
      ui->screen = FEEDER_UI_COLOR;
      break;
    case CHANNEL_SENSOR:
      ui->screen = FEEDER_UI_SENSOR;
      break;
    case CHANNEL_STEPPER:
      /* Enter at Back. Opening the menu never requests motor power. */
      ui->value = STEPPER_BACK;
      ui->stepper_editing = false;
      ui->stepper_rejected = false;
      ui->stepper_uart_failed = false;
      ui->screen = FEEDER_UI_STEPPER;
      break;
    case CHANNEL_BACK:
      ui->screen = FEEDER_UI_HOME;
      break;
  }
  return FEEDER_UI_NO_CHANGE;
}

/* Append a decimal value without pulling formatted I/O into firmware.
 * The caller reserves space for up to four digits and a terminator.
 */
static char *motor_decimal(char *out, uint16_t value) {
  /* Skip leading zeroes and always emit the units digit. */
  bool started = false;
  for (uint16_t place = STEPPER_DECIMAL_FIRST_PLACE; place != 0u;
       place /= STEPPER_DECIMAL_BASE) {
    if (value >= place || place == 1u || started) {
      *out++ = (char)('0' + value / place);
      value %= place;
      started = true;
    }
  }
  *out = '\0';
  return out;
}

bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]) {
  /* Delegate home rows to the fixed-width formatter and highlight the page
   * that matches the encoder selection.
   */
  if (ui->screen == FEEDER_UI_HOME) {
    feeder_home_line(ui->controller, page, line);
    return page == ui->channel + UI_FIRST_CONTENT_PAGE;
  }

  /* Start with an empty row so unassigned pages clear old text. Page zero
   * displays the screen title.
   */
  line[0] = '\0';
  if (page == UI_TITLE_PAGE && ui->screen != FEEDER_UI_STEPPER &&
      ui->screen != FEEDER_UI_SCOPE_Y) {
    if (ui->screen == FEEDER_UI_SETUP || ui->screen == FEEDER_UI_SD_CONFIRM ||
        ui->screen == FEEDER_UI_BACKLIGHT) {
      /* Copy the fixed title including its terminator. */
      for (uint8_t i = 0; i < sizeof(setup_title); ++i) {
        line[i] = setup_title[i];
      }
      return false;
    }
    /* Leave room for the one-based channel digit and terminator. */
    for (uint8_t i = 0; i < sizeof(feeder_title_prefix) - 1u; ++i) {
      line[i] = feeder_title_prefix[i];
    }
    line[sizeof(feeder_title_prefix) - 1u] = (char)('1' + ui->channel);
    line[sizeof(feeder_title_prefix)] = '\0';
    return false;
  }

  /* Choose the text and highlight independently for each screen. Pages with
   * no mapped row retain the empty string.
   */
  const char *label;
  bool selected = false;
  if (ui->screen == FEEDER_UI_MENU && page <= CHANNEL_VISIBLE_ROWS) {
    /* Scroll by one row when Back is highlighted so all seven entries
     * remain reachable on the six content pages above SD status.
     */
    uint8_t const first = ui->option == CHANNEL_BACK ? CHANNEL_UNLOAD : CHANNEL_LOAD;
    uint8_t const entry = first + page - UI_FIRST_CONTENT_PAGE;
    label = options[entry];
    selected = entry == ui->option;
  } else if (ui->screen == FEEDER_UI_SENSOR) {
    switch (page) {
      case UI_FIRST_CONTENT_PAGE: label = options[CHANNEL_SENSOR]; break;
      case UI_HINT_PAGE: label = return_hint; break;
      default: return false;
    }
  } else if (ui->screen == FEEDER_UI_SETUP) {
    if (page > SETUP_BACK + UI_FIRST_CONTENT_PAGE) {
      return false;
    }
    label = setup_options[page - UI_FIRST_CONTENT_PAGE];
    selected = page == ui->option + UI_FIRST_CONTENT_PAGE;
  } else if (ui->screen == FEEDER_UI_SCOPE_Y) {
    /* Show the timer-backed state on the toggle row even when another row
     * is highlighted. Blank any pages below the three controls.
     */
    switch (page) {
      case UI_TITLE_PAGE: label = scope_y_title; break;
      case SCOPE_Y_BACK + UI_FIRST_CONTENT_PAGE: label = back_label; break;
      case SCOPE_Y_DIRECTION + UI_FIRST_CONTENT_PAGE:
        label = ui->scope_dir_high ? scope_dir_high : scope_dir_low;
        break;
      case SCOPE_Y_TOGGLE + UI_FIRST_CONTENT_PAGE:
        label = ui->scope_running ? scope_stop : scope_start;
        break;
      default: return false;
    }
    selected = page == ui->value + UI_FIRST_CONTENT_PAGE;
  } else if (ui->screen == FEEDER_UI_STEPPER) {
    uint16_t numeric_value = 0u; /* Populated by either parameter row. */
    /* Scroll one row when the Y-only scope entry is highlighted. Keep the
     * title fixed and translate each visible content page to its row.
     */
    uint8_t const first = ui->value == STEPPER_SCOPE ? STEPPER_ENABLE : STEPPER_BACK;
    if (page != UI_TITLE_PAGE && page > STEPPER_VISIBLE_ROWS) {
      return false;
    }
    uint8_t const row_page = page == UI_TITLE_PAGE ? page : page + first;
    switch (row_page) {
      case UI_TITLE_PAGE:
        /* Keep the operator informed while reserving the bottom page for SD. */
        if (ui->stepper_editing) {
          label = motor_edit;
        } else if (!ui->stepper_supported) {
          label = motor_unverified;
        } else if (ui->stepper_configuring) {
          label = motor_configuring;
        } else if (ui->stepper_uart_failed) {
          label = motor_uart_failed;
        } else if (ui->stepper_rejected) {
          label = ui->controller->stepper[ui->channel].current == FEEDER_CURRENT_MIN
                      ? motor_zero_current : motor_rejected;
        } else if (ui->stepper_running) {
          label = motor_running;
        } else if (ui->stepper_enabled) {
          label = motor_enabled;
        } else {
          label = motor_disabled;
        }
        break;
      case STEPPER_BACK + UI_FIRST_CONTENT_PAGE: label = back_label; break;
      case STEPPER_ENABLE + UI_FIRST_CONTENT_PAGE:
        label = ui->stepper_enabled || ui->stepper_configuring
                    ? motor_disable : motor_enable;
        break;
      case STEPPER_CURRENT + UI_FIRST_CONTENT_PAGE:
        label = motor_current;
        numeric_value = ui->stepper_editing && ui->value == STEPPER_CURRENT
                            ? ui->stepper_preview :
                              ui->controller->stepper[ui->channel].current;
        break;
      case STEPPER_JOG_COUNT + UI_FIRST_CONTENT_PAGE:
        label = motor_pulses;
        numeric_value = ui->stepper_editing && ui->value == STEPPER_JOG_COUNT
                            ? ui->stepper_preview :
                              ui->controller->stepper[ui->channel].jog;
        numeric_value *= FEEDER_JOG_PULSES_PER_UNIT;
        break;
      case STEPPER_JOG_LOW + UI_FIRST_CONTENT_PAGE:
        label = ui->stepper_running ? motor_stop : motor_jog_low;
        break;
      case STEPPER_JOG_HIGH + UI_FIRST_CONTENT_PAGE:
        label = ui->stepper_running ? motor_stop : motor_jog_high;
        break;
      case STEPPER_SCOPE + UI_FIRST_CONTENT_PAGE: label = scope_y_title; break;
      default: return false;
    }
    selected = row_page == ui->value + UI_FIRST_CONTENT_PAGE;

    /* Render the two short numeric rows in place. The fixed prefixes,
     * four-digit pulse count and current fraction fit within 21 columns.
     */
    if (row_page == STEPPER_CURRENT + UI_FIRST_CONTENT_PAGE ||
        row_page == STEPPER_JOG_COUNT + UI_FIRST_CONTENT_PAGE) {
      char *out = line;
      while (*label != '\0') {
        *out++ = *label++;
      }
      out = motor_decimal(out, numeric_value);
      if (row_page == STEPPER_CURRENT + UI_FIRST_CONTENT_PAGE) {
        *out++ = '/';
        motor_decimal(out, FEEDER_CURRENT_DIVISOR);
      }
      return selected;
    }
  } else if (ui->screen == FEEDER_UI_SD_CONFIRM) {
    switch (page) {
      case UI_FIRST_CONTENT_PAGE: label = sd_reset_prompt; break;
      case UI_SD_CANCEL_PAGE: label = cancel_label; selected = ui->value == UI_SD_CANCEL; break;
      case UI_SD_CONFIRM_PAGE: label = sd_reset_label; selected = ui->value == UI_SD_CONFIRM; break;
      default: return false;
    }
  } else if (ui->screen == FEEDER_UI_BACKLIGHT) {
    switch (page) {
      case UI_FIRST_CONTENT_PAGE: label = setup_options[SETUP_BACKLIGHT]; break;
      case UI_VALUE_PAGE:
        label = ui->value == BACKLIGHT_CANCEL ? cancel_label : backlight_colors[ui->value];
        selected = true;
        break;
      case UI_HINT_PAGE:
        label = ui->value == BACKLIGHT_CANCEL ? return_hint : save_hint;
        break;
      default: return false;
    }
  } else if (ui->screen != FEEDER_UI_MENU && page == UI_FIRST_CONTENT_PAGE) {
    label = options[ui->option];
  } else if (ui->screen != FEEDER_UI_MENU && page == UI_VALUE_PAGE) {
    label = ui->screen == FEEDER_UI_MATERIAL
                ? feeder_material_label((feeder_material_t)ui->value)
                : feeder_color_label((feeder_color_t)ui->value);
    selected = true;
  } else if (ui->screen != FEEDER_UI_MENU && page == UI_HINT_PAGE) {
    label = save_hint;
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
