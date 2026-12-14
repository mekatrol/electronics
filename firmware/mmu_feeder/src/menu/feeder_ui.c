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
  CHANNEL_BACK,     /* Return home. */
};

/* Setup options are ordered for navigation and index the setup labels. */
enum {
  SETUP_INITIALIZE_SD, /* Ask for confirmation before resetting settings. */
  SETUP_BACKLIGHT,     /* Preview and choose a panel backlight color. */
  SETUP_SCOPE_Y,       /* Open the signal-only Y timing controls. */
  SETUP_MOTOR_X,       /* Open the powered X bench controls. */
  SETUP_BACK,          /* Return home. */
};

/* Scope rows use a single Start/Stop toggle and a separate direction choice. */
enum {
  SCOPE_Y_BACK,
  SCOPE_Y_DIRECTION,
  SCOPE_Y_TOGGLE,
};

/* X test rows and inclusive range for editing move units. */
enum {
  MOTOR_X_BACK,
  MOTOR_X_ENABLE,
  MOTOR_X_DIRECTION,
  MOTOR_X_COUNT,
  MOTOR_X_MOVE,
  MOTOR_X_STATUS_PAGE = MOTOR_X_MOVE + 2u, /* Status below the last control. */
  MOTOR_X_FIRST_COUNT = 1u, /* Start with the shortest move. */
  MOTOR_X_LAST_COUNT = 9u, /* Keep the bench count range small to select. */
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
static const char scope_y_title[] = "Y scope test";
static const char motor_x_title[] = "X motor test";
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
    [CHANNEL_BACK] = back_label,
};
static const char *const setup_options[] = {
    [SETUP_INITIALIZE_SD] = "Initialise SD card",
    [SETUP_BACKLIGHT] = "Backlight color",
    [SETUP_SCOPE_Y] = scope_y_title,
    [SETUP_MOTOR_X] = motor_x_title,
    [SETUP_BACK] = back_label,
};
/* Scope labels describe electrical DIR and the action available now. */
static const char scope_dir_low[] = "DIR low";
static const char scope_dir_high[] = "DIR high";
static const char scope_start[] = "Start";
static const char scope_stop[] = "Stop (running)";

/* Bench labels show commanded enable and timer activity. The turn captions
 * index the one-based turn count after subtracting the minimum.
 */
static const char x_enable_label[] = "Enable";
static const char x_disable_label[] = "Disable";
static const char x_move_label[] = "Run turns";
static const char x_jog_label[] = "Jog";
static const char x_stop_label[] = "Stop + disable";
static const char x_rejected_label[] = "X request refused";
static const char x_configuring_label[] = "Setting current";
static const char x_uart_failed_label[] = "X driver UART error";
static const char x_running_label[] = "Moving";
static const char x_edit_label[] = "Turn knob to set";
static const char x_enabled_label[] = "Enabled";
static const char x_disabled_label[] = "Disabled";
static const char *const x_turn_labels[] = {
    "Turns: 1", "Turns: 2", "Turns: 3", "Turns: 4", "Turns: 5",
    "Turns: 6", "Turns: 7", "Turns: 8", "Turns: 9",
};

/* Uncalibrated movement labels use groups of 100 STEP pulses. */
static const char *const x_step_labels[] = {
    "Pulses: 100", "Pulses: 200", "Pulses: 300", "Pulses: 400", "Pulses: 500",
    "Pulses: 600", "Pulses: 700", "Pulses: 800", "Pulses: 900",
};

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
    case FEEDER_UI_MOTOR_X:
      /* A click enters or leaves count editing. Otherwise a knob turn
       * navigates the rows, including during a move.
       */
      if (ui->x_edit_count) {
        ui->x_count = move(ui->x_count, MOTOR_X_FIRST_COUNT,
                           MOTOR_X_LAST_COUNT, forward);
      } else {
        ui->value = move(ui->value, MOTOR_X_BACK, MOTOR_X_MOVE, forward);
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
       * or open a reset prompt or scope controls with the safe choice selected.
       */
      if (ui->option == SETUP_BACK) {
        ui->screen = FEEDER_UI_HOME;
      } else if (ui->option == SETUP_BACKLIGHT) {
        ui->value = ui->controller->backlight;
        ui->screen = FEEDER_UI_BACKLIGHT;
      } else if (ui->option == SETUP_SCOPE_Y) {
        ui->value = SCOPE_Y_BACK;
        ui->screen = FEEDER_UI_SCOPE_Y;
      } else if (ui->option == SETUP_MOTOR_X) {
        /* Enter at Back with the smallest count selected and no power action. */
        ui->value = MOTOR_X_BACK;
        ui->x_count = MOTOR_X_FIRST_COUNT;
        ui->x_edit_count = false;
        ui->x_rejected = false;
        ui->x_uart_failed = false;
        ui->screen = FEEDER_UI_MOTOR_X;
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
        ui->screen = FEEDER_UI_SETUP;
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
    case FEEDER_UI_MOTOR_X:
      /* Back releases the motor. Enable and Run both offer a way to
       * disable an active move. Direction and count edits apply while idle.
       */
      ui->x_rejected = false;
      ui->x_uart_failed = false;
      switch (ui->value) {
        case MOTOR_X_BACK:
          ui->screen = FEEDER_UI_SETUP;
          return FEEDER_UI_X_DISABLE;
        case MOTOR_X_ENABLE:
          return ui->x_enabled || ui->x_configuring ? FEEDER_UI_X_DISABLE
                                                   : FEEDER_UI_X_ENABLE;
        case MOTOR_X_DIRECTION:
          if (!ui->x_running) {
            ui->x_dir_high = !ui->x_dir_high;
          }
          break;
        case MOTOR_X_COUNT:
          if (!ui->x_running) {
            ui->x_edit_count = !ui->x_edit_count;
          }
          break;
        case MOTOR_X_MOVE:
          return ui->x_running ? FEEDER_UI_X_DISABLE : FEEDER_UI_X_MOVE;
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
      return ui->value == UI_SD_CONFIRM ? FEEDER_UI_INITIALIZE_SD
                                        : FEEDER_UI_NO_CHANGE;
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
    case CHANNEL_BACK:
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
    return page == ui->channel + UI_FIRST_CONTENT_PAGE;
  }

  /* Start with an empty row so unassigned pages clear old text. Page zero
   * displays the screen title.
   */
  line[0] = '\0';
  if (page == UI_TITLE_PAGE && ui->screen != FEEDER_UI_SCOPE_Y &&
      ui->screen != FEEDER_UI_MOTOR_X) {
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
  if (ui->screen == FEEDER_UI_MENU && page <= CHANNEL_BACK + UI_FIRST_CONTENT_PAGE) {
    label = options[page - UI_FIRST_CONTENT_PAGE];
    selected = page == ui->option + UI_FIRST_CONTENT_PAGE;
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
  } else if (ui->screen == FEEDER_UI_MOTOR_X) {
    /* Display the timer and enable state, or acknowledge a rejected request
     * so a failed click is visible on the panel.
     */
    switch (page) {
      case UI_TITLE_PAGE: label = motor_x_title; break;
      case MOTOR_X_BACK + UI_FIRST_CONTENT_PAGE: label = back_label; break;
      case MOTOR_X_ENABLE + UI_FIRST_CONTENT_PAGE:
        /* A second click during setup cancels before the driver enables. */
        label = ui->x_enabled || ui->x_configuring ? x_disable_label
                                                   : x_enable_label;
        break;
      case MOTOR_X_DIRECTION + UI_FIRST_CONTENT_PAGE:
        label = ui->x_dir_high ? scope_dir_high : scope_dir_low;
        break;
      case MOTOR_X_COUNT + UI_FIRST_CONTENT_PAGE:
        label = (ui->x_calibrated ? x_turn_labels : x_step_labels)
                    [ui->x_count - MOTOR_X_FIRST_COUNT];
        break;
      case MOTOR_X_MOVE + UI_FIRST_CONTENT_PAGE:
        label = ui->x_calibrated ? x_move_label : x_jog_label;
        if (ui->x_running) {
          label = x_stop_label;
        }
        break;
      case MOTOR_X_STATUS_PAGE:
        label = x_disabled_label;
        if (ui->x_edit_count) {
          label = x_edit_label;
        } else if (ui->x_configuring) {
          label = x_configuring_label;
        } else if (ui->x_uart_failed) {
          label = x_uart_failed_label;
        } else if (ui->x_rejected) {
          label = x_rejected_label;
        } else if (ui->x_running) {
          label = x_running_label;
        } else if (ui->x_enabled) {
          label = x_enabled_label;
        }
        break;
      default: return false;
    }
    selected = page == ui->value + UI_FIRST_CONTENT_PAGE;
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
