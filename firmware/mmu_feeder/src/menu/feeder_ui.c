/* This is the panel menu state machine. An encoder turn changes the
 * highlighted entry or preview value. A press changes screens or returns an
 * action for the panel adapter to perform. Keeping those decisions here
 * lets host tests verify navigation and the StallGuard readout without
 * the LCD, rotary encoder or motor driver. Calibration consumes fresh
 * counts supplied by the panel and uses the same save action as motor settings.
 */

#include "feeder_ui.h"
#include "stepper.h"
#include "status_message.h"

/* Channel menu options are ordered for navigation and index the labels. */
enum {
  CHANNEL_BACK,     /* First option returns home. */
  CHANNEL_LOAD,     /* Record filament as loaded and return home. */
  CHANNEL_UNLOAD,   /* Record filament as unloaded and return home. */
  CHANNEL_MATERIAL, /* Open the material editor for the selected channel. */
  CHANNEL_COLOR,    /* Open the filament color editor. */
  CHANNEL_SENSOR,   /* Open the unpowered sensor view. */
  CHANNEL_TEST_PID, /* Open the powered feedback test. */
  CHANNEL_STEPPER,  /* Open bench controls for the selected channel. */
};

/* Sensor and calibration row indices are local to their respective menus. */
enum {
  SENSOR_BACK, /* Return to the channel menu. */
  SENSOR_CALIBRATE, /* Open the independent position settings. */
  CALIBRATION_BACK = 0u, /* Return to the sensor view. */
  CALIBRATION_LOW, /* Capture the numerical low endpoint. */
  CALIBRATION_MID, /* Capture the deflection setpoint. */
  CALIBRATION_HIGH, /* Capture the numerical high endpoint. */
  CALIBRATION_DIRECTION, /* Toggle feedback direction immediately. */
};

/* Setup options are ordered for navigation and index the setup labels. */
enum {
  SETUP_BACK,          /* First option returns home. */
  SETUP_INITIALIZE_SD, /* Ask for confirmation before resetting settings. */
  SETUP_BACKLIGHT,     /* Preview and choose a panel backlight color. */
  SETUP_BRIGHTNESS,   /* Preview and choose the panel intensity. */
  SETUP_STATUS_DURATION, /* Choose how long status dialogs stay visible. */
  SETUP_EMULATE_ICONS, /* Toggle the Home artwork preview until device reset. */
};

/* Stepper options are ordered for rotary navigation. */
enum {
  STEPPER_BACK,
  STEPPER_ENABLE,
  STEPPER_CURRENT,
  STEPPER_JOG_COUNT,
  STEPPER_JOG_LOW,
  STEPPER_JOG_HIGH,
  STEPPER_IDLE_TIMEOUT, /* Whole seconds before automatic driver release. */
  STEPPER_FEED_RATE, /* Starting rate for finite jogs. */
  STEPPER_STALL_RETRACT, /* Run Stall Detect in the original retract direction. */
  STEPPER_SG_RETRACT, /* Edit the selected feeder's retract threshold. */
  STEPPER_STALL_FEED, /* Run Stall Detect toward the filament outlet. */
  STEPPER_SG_FEED, /* Edit the selected feeder's feed threshold. */
  STEPPER_DECIMAL_BASE = 10u, /* Display motor values in decimal. */
  STEPPER_DECIMAL_FIRST_PLACE = 10000u, /* Largest place in 30,000 pulses. */
};

enum {
  /* Use an out-of-range choice for Back in the color and brightness pickers. */
  BACKLIGHT_BACK = FEEDER_BACKLIGHT_COUNT,
  BRIGHTNESS_BACK = 0u,
  STATUS_DURATION_BACK = STATUS_MESSAGE_MIN_SECONDS - 1u, /* Cancel the duration edit. */
  /* Place Setup after the five channel selections on the home screen. */
  UI_SETUP_SELECTION = FEEDER_CHANNEL_COUNT,
  /* Reserve the first LCD text page for the screen title. */
  UI_TITLE_PAGE = 0u,
  /* Begin options and prompts on the page below the title. */
  UI_FIRST_CONTENT_PAGE = 1u,
  UI_VISIBLE_MENU_ROWS = DISPLAY_MENU_ROW_COUNT - UI_FIRST_CONTENT_PAGE, /* Every row below the title. */
  /* Display the selected editor value below its label. */
  UI_VALUE_PAGE = 2u,
  /* Leave a blank row after an editor value before the button hint. */
  UI_HINT_PAGE = 4u,
  UI_PID_EXIT_PAGE = 6u, /* Last compact row, below live control values. */
  UI_SENSOR_ADC_PAGE = 3u, /* Live ADC counts below the two Sensor choices. */
  UI_CAPTURE_SAVE_PAGE = 3u, /* Capture prompt below the live ADC value. */
  UI_STALL_SPEED_PAGE = 3u, /* Rate below the two raw load values. */
  UI_STALL_EXIT_PAGE = 5u, /* Dedicated click hint when the knob adjusts speed. */
  UI_STALL_THRESHOLD_PAGE = 6u, /* Show the configured trip point beside live readings. */
  /* Select Back by default and when turning backward. */
  UI_SD_BACK = 0u,
  /* Select reset when turning forward. */
  UI_SD_CONFIRM = 1u,
};

/* Shared captions keep the same wording across menus and editors. */
static const char back_label[] = "Back";
static const char return_hint[] = "Press to go back";
static const char save_hint[] = "Press to save";
static const char seconds_suffix[] = " s";
static const char setup_title[] = "Setup";
static const char emulate_icons_off[] = "Emulate icons: Off";
static const char emulate_icons_on[] = "Emulate icons: On";
static const char feeder_title_prefix[] = "Feeder ";
static const char sd_reset_prompt[] = "Reset all settings?";
static const char sd_reset_label[] = "Reset and save";

/* Designated indexes keep the captions tied to their actions. */
static const char *const options[] = {
    [CHANNEL_BACK] = back_label,
    [CHANNEL_LOAD] = "Load",
    [CHANNEL_UNLOAD] = "Unload",
    [CHANNEL_MATERIAL] = "Material type",
    [CHANNEL_COLOR] = "Material color",
    [CHANNEL_SENSOR] = "Sensor",
    [CHANNEL_TEST_PID] = "Test PID",
    [CHANNEL_STEPPER] = "Stepper",
};
/* Point labels identify the setting both in the list and during capture. */
static const char *const calibration_points[] = {
    [CALIBRATION_LOW] = "Low ADC",
    [CALIBRATION_MID] = "Mid ADC",
    [CALIBRATION_HIGH] = "Max ADC",
};
static const char calibrate_label[] = "Calibrate";
/* Keep the live readout in the title so all five calibration choices fit. */
static const char calibrate_adc_title[] = "Calibrate ADC";
static const char calibrate_adc_missing[] = "Calibrate ADC --";
static const char adc_label[] = "ADC";
static const char adc_unavailable[] = "ADC unavailable";
static const char capture_position[] = "Position shuttle";
static const char capture_save[] = "Press to capture";
static const char capture_cancel[] = "Turn to cancel";
static const char direction_normal[] = "Direction: Normal";
static const char direction_reversed[] = "Direction: Flipped";

static const char *const setup_options[] = {
    [SETUP_BACK] = back_label,
    [SETUP_INITIALIZE_SD] = "Initialise SD card",
    [SETUP_BACKLIGHT] = "Backlight color",
    [SETUP_BRIGHTNESS] = "Backlight brightness",
    [SETUP_STATUS_DURATION] = "Status duration",
};
/* Electrical DIR labels stay meaningful before shaft direction is measured.
 * Current displays the exact fraction of the carrier's VREF limit.
 */
/* Motor controls use the same labels for every feeder socket. */
static const char motor_enable[] = "Enable";
static const char motor_disable[] = "Disable";
static const char motor_stop[] = "Stop + disable";
static const char motor_idle_timeout[] = "Idle timeout (s) ";
/* Direction stays in the title even after the motor trips or is disabled. */
static const char stall_titles[FEEDER_STALL_DIRECTIONS][FEEDER_HOME_COLUMNS + 1u] = {
    [FEEDER_STALL_RETRACT] = "Stall Detect Retract",
    [FEEDER_STALL_FEED] = "Stall Detect Feed",
};
static const char stall_menu_labels[FEEDER_STALL_DIRECTIONS][FEEDER_HOME_COLUMNS + 1u] = {
    [FEEDER_STALL_RETRACT] = "Retract SG ",
    [FEEDER_STALL_FEED] = "Feed SG ",
};
static const char stall_threshold_label[] = "SG threshold ";
static const char stall_threshold_off[] = "Off";
static const char stall_tripped_label[] = "Threshold reached";
static const char stall_load_label[] = "SG load ";
static const char stall_minimum_label[] = "SG min ";
static const char stall_waiting[] = "Waiting for load";
static const char stall_speed_label[] = "Speed ";
static const char stall_speed_units[] = " steps/s";
static const char stall_adjust_hint[] = "Turn to change speed";
static const char stall_stop_hint[] = "Press to stop/exit";
static const char stall_exit_hint[] = "Press to exit";
static const char motor_jog_low[] = "Jog DIR low";
static const char motor_jog_high[] = "Jog DIR high";
static const char motor_current[] = "Max current ";
static const char motor_rate[] = "Feed rate (pps) ";
static const char motor_rate_hint[] = "Turn to adjust rate";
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
  /* Preview the selected backlight color while editing. The Back entry
   * previews the saved color.
   */
  if (ui->screen == FEEDER_UI_BACKLIGHT && ui->value != BACKLIGHT_BACK) {
    return (feeder_backlight_t)ui->value;
  }
  return ui->controller->backlight;
}

uint8_t feeder_ui_brightness(const feeder_ui_t *ui) {
  /* Restore the committed intensity while Back is highlighted or the
   * brightness picker is closed.
   */
  if (ui->screen == FEEDER_UI_BRIGHTNESS && ui->value != BRIGHTNESS_BACK) {
    return ui->value;
  }
  return ui->controller->brightness;
}

/* Move one row per detent and retain the selection at either endpoint. */
static uint8_t move(uint8_t value, uint8_t first, uint8_t last, bool forward) {
  /* Check the endpoint in the direction of travel before changing rows. */
  if (forward) {
    return value >= last ? value : value + 1u;
  }
  return value <= first ? value : value - 1u;
}

void feeder_ui_move(feeder_ui_t *ui, bool forward) {
  /* Interpret a turn according to the screen. The home selection includes
   * one extra value for Setup after the five channels.
   */
  switch (ui->screen) {
    case FEEDER_UI_STALL_TEST:
      /* A detent commands a new rate only when the test is active.
       * Clamp at the available endpoints so the setting never wraps.
       */
      if (ui->stepper_running) {
        if (forward && ui->stall_speed < STEPPER_STALL_MAX_PPS) {
          ui->stall_speed += STEPPER_STALL_INCREMENT_PPS;
          ui->stall_sample_valid = false;
        } else if (!forward && ui->stall_speed > STEPPER_STALL_MIN_PPS) {
          ui->stall_speed -= STEPPER_STALL_INCREMENT_PPS;
          ui->stall_sample_valid = false;
        }
      }
      break;
    case FEEDER_UI_TEST_PID:
      /* The panel owns the powered test's rate adjustment. */
      break;
    case FEEDER_UI_SENSOR:
      /* Only Back and Calibrate are selectable. The ADC row is read-only. */
      ui->value = move(ui->value, SENSOR_BACK, SENSOR_CALIBRATE, forward);
      break;
    case FEEDER_UI_CALIBRATION:
      /* Each point is accessible directly from the same list. */
      ui->value = move(ui->value, CALIBRATION_BACK, CALIBRATION_DIRECTION, forward);
      break;
    case FEEDER_UI_CAPTURE:
      /* A detent cancels capture, even if the ADC stops returning data. */
      ui->screen = FEEDER_UI_CALIBRATION;
      break;
    case FEEDER_UI_HOME:
      ui->channel = move(ui->channel, 0u, UI_SETUP_SELECTION, forward);
      break;
    case FEEDER_UI_MENU:
      ui->option = move(ui->option, CHANNEL_BACK, CHANNEL_STEPPER, forward);
      break;
    case FEEDER_UI_MATERIAL:
      ui->value = move(ui->value, FEEDER_MATERIAL_UNKNOWN,
                       FEEDER_MATERIAL_COUNT - 1u, forward);
      break;
    case FEEDER_UI_SETUP:
      ui->option = move(ui->option, SETUP_BACK, SETUP_EMULATE_ICONS, forward);
      break;
    case FEEDER_UI_STEPPER:
      /* Rotate through rows, or adjust a pending value inside its range. */
      if (ui->stepper_running && !ui->stepper_editing) {
        /* Keep the jog row selected so a press can stop the motion. */
        feeder_stepper_settings_t *motor = &ui->controller->stepper[ui->channel];
        motor->feed_rate = move(motor->feed_rate, FEEDER_FEED_RATE_MIN, FEEDER_FEED_RATE_MAX, forward);
      } else if (!ui->stepper_editing) {
        /* Show the powered stall controls on every UART-mapped socket. */
        uint8_t const last = ui->stepper_supported ? STEPPER_SG_FEED
                                                   : STEPPER_FEED_RATE;
        ui->value = move(ui->value, STEPPER_BACK, last, forward);
      } else if (ui->value == STEPPER_JOG_COUNT) {
        /* On the coarse range, snap to the next thousand in the direction
         * of travel. This also handles an old saved length such as 1500.
         */
        uint16_t const jog = ui->stepper_preview;
        if (forward && jog < FEEDER_JOG_MAX) {
          ui->stepper_preview = jog < FEEDER_JOG_COARSE_UNIT ? jog + 1u
              : (jog / FEEDER_JOG_COARSE_UNIT + 1u) * FEEDER_JOG_COARSE_UNIT;
        } else if (!forward && jog > FEEDER_JOG_MIN) {
          ui->stepper_preview = jog <= FEEDER_JOG_COARSE_UNIT ? jog - 1u
              : ((jog - 1u) / FEEDER_JOG_COARSE_UNIT) * FEEDER_JOG_COARSE_UNIT;
        }
      } else {
        /* Clamp setting edits before changing the preview. */
        bool const current = ui->value == STEPPER_CURRENT;
        bool const idle = ui->value == STEPPER_IDLE_TIMEOUT;
        bool const threshold = ui->value == STEPPER_SG_FEED || ui->value == STEPPER_SG_RETRACT;
        uint16_t const first = threshold ? FEEDER_STALL_OFF : current ? FEEDER_CURRENT_MIN
                               : idle ? FEEDER_IDLE_MIN_SECONDS : FEEDER_FEED_RATE_MIN;
        uint16_t const last = threshold ? FEEDER_STALL_MAX : current ? FEEDER_CURRENT_MAX
                              : idle ? FEEDER_IDLE_MAX_SECONDS : FEEDER_FEED_RATE_MAX;
        if (forward && ui->stepper_preview < last) {
          ++ui->stepper_preview;
        } else if (!forward && ui->stepper_preview > first) {
          --ui->stepper_preview;
        }
      }
      break;
    case FEEDER_UI_BACKLIGHT:
      /* Back is displayed above White but stored after the color enum.
       * Translate that sentinel at the first row boundary.
       */
      if (ui->value == BACKLIGHT_BACK) {
        if (forward) {
          ui->value = FEEDER_BACKLIGHT_WHITE;
        }
      } else if (!forward && ui->value == FEEDER_BACKLIGHT_WHITE) {
        ui->value = BACKLIGHT_BACK;
      } else {
        ui->value = move(ui->value, FEEDER_BACKLIGHT_WHITE, BACKLIGHT_BACK - 1u, forward);
      }
      break;
    case FEEDER_UI_STATUS_DURATION:
      /* Each detent changes one second. Back precedes the minimum. */
      ui->value = move(ui->value, STATUS_DURATION_BACK, STATUS_MESSAGE_MAX_SECONDS, forward);
      break;
    case FEEDER_UI_BRIGHTNESS:
      /* Back precedes the minimum. Within the brightness range, each
       * detent previews one five-percentage-point change.
       */
      if (ui->value == BRIGHTNESS_BACK) {
        if (forward) {
          ui->value = FEEDER_BRIGHTNESS_MIN;
        }
      } else if (forward) {
        /* Retain full brightness when turning past the last value. */
        if (ui->value < FEEDER_BRIGHTNESS_MAX) {
          ui->value += FEEDER_BRIGHTNESS_STEP;
        }
      } else {
        ui->value = ui->value == FEEDER_BRIGHTNESS_MIN ? BRIGHTNESS_BACK
                    : ui->value - FEEDER_BRIGHTNESS_STEP;
      }
      break;
    /* Choose between the two confirmation choices based on the turn
     * direction.
     */
    case FEEDER_UI_SD_CONFIRM:
      ui->value = forward ? UI_SD_CONFIRM : UI_SD_BACK;
      break;
    case FEEDER_UI_COLOR:
      ui->value = move(ui->value, FEEDER_COLOR_UNKNOWN,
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
        ui->option = SETUP_BACK;
        ui->screen = FEEDER_UI_SETUP;
      } else {
        ui->option = CHANNEL_BACK;
        ui->screen = FEEDER_UI_MENU;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SETUP:
      /* Setup can return home, open an editor at the saved value
       * or open the reset prompt with Back selected.
       */
      if (ui->option == SETUP_BACK) {
        ui->screen = FEEDER_UI_HOME;
      } else if (ui->option == SETUP_BACKLIGHT) {
        ui->value = ui->controller->backlight;
        ui->screen = FEEDER_UI_BACKLIGHT;
      } else if (ui->option == SETUP_BRIGHTNESS) {
        ui->value = ui->controller->brightness;
        ui->screen = FEEDER_UI_BRIGHTNESS;
      } else if (ui->option == SETUP_STATUS_DURATION) {
        ui->value = ui->controller->status_seconds;
        ui->screen = FEEDER_UI_STATUS_DURATION;
      } else if (ui->option == SETUP_EMULATE_ICONS) {
        /* Toggle only the RAM preview flag. The ordinary no-change action
         * keeps the panel from queuing an SD write or commanding motion.
         */
        ui->emulate_icons = !ui->emulate_icons;
      } else {
        ui->value = UI_SD_BACK;
        ui->screen = FEEDER_UI_SD_CONFIRM;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_STALL_TEST:
      /* A click exits even if setup is still pending or motion failed. */
      ui->screen = FEEDER_UI_STEPPER;
      return FEEDER_UI_STEPPER_DISABLE;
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
        case STEPPER_FEED_RATE:
        case STEPPER_IDLE_TIMEOUT: {
          /* Freeze jog-length and timeout edits during motion or UART setup.
           * A current edit can open immediately by releasing the driver.
           */
          bool const editing_current = ui->value == STEPPER_CURRENT;
          if (!editing_current && (ui->stepper_running || ui->stepper_configuring)) {
            break;
          }
          bool const editing_idle = ui->value == STEPPER_IDLE_TIMEOUT;
          uint8_t *setting = editing_current ? &motor->current
                             : editing_idle ? &motor->idle_seconds : &motor->feed_rate;
          if (!ui->stepper_editing) {
            ui->stepper_preview = *setting;
            ui->stepper_editing = true;
            /* Cancel a pending enable or release an active hold before the
             * operator changes current or the idle interval. The next
             * explicit Enable applies the new setting.
             */
            if ((editing_current || editing_idle) &&
                (ui->stepper_enabled || ui->stepper_configuring)) {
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
        case STEPPER_JOG_COUNT:
          /* Preview the wider jog count and commit it only on confirmation. */
          if (ui->stepper_running || ui->stepper_configuring) {
            break;
          }
          if (!ui->stepper_editing) {
            ui->stepper_preview = motor->jog;
            ui->stepper_editing = true;
          } else {
            ui->stepper_editing = false;
            if (motor->jog != ui->stepper_preview) {
              motor->jog = ui->stepper_preview;
              return FEEDER_UI_SAVE;
            }
          }
          break;
        case STEPPER_SG_RETRACT:
        case STEPPER_SG_FEED: {
          /* Edit only the selected feeder and direction. Confirmation
           * always requests a verified SD write so it can retry after an
           * earlier card error, even if the current RAM value is unchanged.
           */
          feeder_stall_direction_t const dir = ui->value == STEPPER_SG_FEED
                                                   ? FEEDER_STALL_FEED : FEEDER_STALL_RETRACT;
          uint16_t *const threshold = &ui->controller->stall_threshold[ui->channel][dir];
          if (ui->stepper_editing) {
            ui->stepper_editing = false;
            *threshold = ui->stepper_preview;
            return FEEDER_UI_SAVE;
          }

          /* Preview with the driver released, including a pending enable. */
          ui->stepper_preview = *threshold;
          ui->stepper_editing = true;
          if (ui->stepper_enabled || ui->stepper_configuring) {
            return FEEDER_UI_STEPPER_DISABLE;
          }
          break;
        }
        case STEPPER_STALL_RETRACT:
        case STEPPER_STALL_FEED:
          /* Enter the powered test as an explicit enable request on the
           * selected socket. The panel verifies its UART before moving.
           */
          if (!ui->stepper_supported) {
            return FEEDER_UI_NO_CHANGE;
          }
          ui->stall_direction = ui->value == STEPPER_STALL_FEED
                                    ? FEEDER_STALL_FEED : FEEDER_STALL_RETRACT;
          ui->stall_speed = STEPPER_STALL_DEFAULT_PPS;
          ui->stall_sample_valid = false;
          ui->stall_tripped = false;
          ui->screen = FEEDER_UI_STALL_TEST;
          return FEEDER_UI_STALL_START;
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
      if (ui->value == BACKLIGHT_BACK) {
        return FEEDER_UI_NO_CHANGE;
      }
      ui->controller->backlight = (feeder_backlight_t)ui->value;
      return FEEDER_UI_SAVE;
    case FEEDER_UI_BRIGHTNESS:
      /* Leave the picker on Back or commit a changed percentage and queue
       * the same asynchronous SD save used by the color picker.
       */
      ui->screen = FEEDER_UI_SETUP;
      if (ui->value == BRIGHTNESS_BACK || ui->value == ui->controller->brightness) {
        return FEEDER_UI_NO_CHANGE;
      }
      ui->controller->brightness = ui->value;
      return FEEDER_UI_SAVE;
    case FEEDER_UI_STATUS_DURATION:
      /* Return to Setup and queue the shared SD save after a changed value.
       * Back leaves the committed duration available to message producers.
       */
      ui->screen = FEEDER_UI_SETUP;
      if (ui->value == STATUS_DURATION_BACK || ui->value == ui->controller->status_seconds) {
        return FEEDER_UI_NO_CHANGE;
      }
      ui->controller->status_seconds = ui->value;
      return FEEDER_UI_SAVE;
    /* Show the reset result on Home. Back returns to Setup so the user
     * can continue browsing its options.
     */
    case FEEDER_UI_SD_CONFIRM:
      if (ui->value == UI_SD_CONFIRM) {
        ui->screen = FEEDER_UI_HOME;
        return FEEDER_UI_INITIALIZE_SD;
      }
      ui->screen = FEEDER_UI_SETUP;
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_TEST_PID:
      /* The panel releases the selected driver before dispatching this press. */
      ui->screen = FEEDER_UI_MENU;
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_SENSOR:
      /* Enter calibration at Back or return to the original channel menu. */
      ui->screen = ui->value == SENSOR_CALIBRATE ? FEEDER_UI_CALIBRATION : FEEDER_UI_MENU;
      ui->value = CALIBRATION_BACK;
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_CALIBRATION:
      /* The direction bit needs no sample. Point edits wait for a second press. */
      if (ui->value == CALIBRATION_BACK) {
        ui->screen = FEEDER_UI_SENSOR;
        ui->value = SENSOR_CALIBRATE;
      } else if (ui->value == CALIBRATION_DIRECTION) {
        feeder_sensor_settings_t *sensor = &ui->controller->sensor[ui->channel];
        sensor->reversed = !sensor->reversed;
        return FEEDER_UI_SAVE;
      } else {
        ui->screen = FEEDER_UI_CAPTURE;
      }
      return FEEDER_UI_NO_CHANGE;
    case FEEDER_UI_CAPTURE: {
      /* Keep waiting if there is no fresh conversion. A successful press
       * saves only the highlighted point, even if the other points need work. */
      if (!ui->sensor_valid) {
        return FEEDER_UI_NO_CHANGE;
      }
      feeder_sensor_settings_t *sensor = &ui->controller->sensor[ui->channel];
      int16_t *point = ui->value == CALIBRATION_LOW ? &sensor->low
                       : ui->value == CALIBRATION_MID ? &sensor->midpoint : &sensor->high;
      ui->screen = FEEDER_UI_CALIBRATION;
      if (*point == ui->sensor_counts) {
        return FEEDER_UI_NO_CHANGE;
      }
      *point = ui->sensor_counts;
      return FEEDER_UI_SAVE;
    }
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
    /* Back leaves the spool metadata intact and skips the SD write. */
    ui->screen = FEEDER_UI_MENU;
    if (ui->value == FEEDER_MATERIAL_UNKNOWN) {
      return FEEDER_UI_NO_CHANGE;
    }
    filament->material = (feeder_material_t)ui->value;
    return FEEDER_UI_SAVE;
  }
  if (ui->screen == FEEDER_UI_COLOR) {
    /* Back leaves the spool metadata intact and skips the SD write. */
    ui->screen = FEEDER_UI_MENU;
    if (ui->value == FEEDER_COLOR_UNKNOWN) {
      return FEEDER_UI_NO_CHANGE;
    }
    filament->color = (feeder_color_t)ui->value;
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
      /* Open the unpowered readout with Back highlighted. */
      ui->value = SENSOR_BACK;
      ui->screen = FEEDER_UI_SENSOR;
      break;
    case CHANNEL_TEST_PID:
      /* The panel handles the explicit powered-test entry. */
      ui->screen = FEEDER_UI_TEST_PID;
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

/* Convert an enabled menu setting into raw SG_RESULT units. Off is handled
 * by the caller so it cannot be confused with a valid raw threshold of zero.
 */
static uint16_t stall_threshold_raw(uint16_t setting) {
  return (setting - FEEDER_STALL_FIRST) * FEEDER_STALL_RAW_STEP;
}

bool feeder_ui_stall_sample(feeder_ui_t *ui, uint16_t load) {
  /* Remember the trip sample and minimum before asking the panel to stop
   * the timer. Every accepted sample, including zero, participates.
   */
  ui->stall_load = load;
  if (!ui->stall_sample_valid || load < ui->stall_minimum) {
    ui->stall_minimum = load;
  }
  ui->stall_sample_valid = true;

  /* Use the same raw units as the display. No driver threshold register or
   * comparator scaling is needed for this foreground decision.
   */
  uint16_t const threshold = ui->controller->stall_threshold[ui->channel][ui->stall_direction];
  ui->stall_tripped = threshold != FEEDER_STALL_OFF &&
                     load <= stall_threshold_raw(threshold);
  return ui->stall_tripped;
}

/* Append a decimal value without pulling formatted I/O into firmware.
 * The caller reserves space for up to five digits and a terminator.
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

/* Append a signed ADC count to a short caption. All callers supply a
 * label short enough for a space, sign, four digits and the terminator. */
static void calibration_count_line(char *line, const char *label, int16_t counts) {
  /* Keep the sign separate from the unsigned decimal formatter used by jogs. */
  while (*label != '\0') {
    *line++ = *label++;
  }
  *line++ = ' ';
  if (counts < 0) {
    *line++ = '-';
  }
  motor_decimal(line, counts < 0 ? -counts : counts);
}

/* Render the bench threshold consistently in the editor and test screen. */
static void stall_threshold_line(char *line, const char *label, uint16_t setting) {
  /* Keep the directional caption visible even if the threshold is Off. */
  char *out = line;
  while (*label != '\0') {
    *out++ = *label++;
  }
  /* Render Off explicitly to distinguish it from an enabled raw zero. */
  if (setting == FEEDER_STALL_OFF) {
    for (const char *off = stall_threshold_off; *off != '\0'; ++off) {
      *out++ = *off;
    }
    *out = '\0';
  } else {
    motor_decimal(out, stall_threshold_raw(setting));
  }
}

/* Scroll the menu only as far as necessary to fit the selected entry in the
 * visible rows. Page zero stays fixed for the title.
 */
static uint8_t first_visible_entry(uint8_t selected) {
  return selected >= UI_VISIBLE_MENU_ROWS
             ? selected + UI_FIRST_CONTENT_PAGE - UI_VISIBLE_MENU_ROWS
             : 0;
}

bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]) {
  /* The compact live readout has an extra text row. Return a blank beyond
   * the final logical row so the renderer can still draw a bottom rule.
   */
  uint8_t const row_count = ui->screen == FEEDER_UI_STALL_TEST || ui->screen == FEEDER_UI_TEST_PID
                                ? DISPLAY_READOUT_ROW_COUNT : DISPLAY_MENU_ROW_COUNT;
  if (page >= row_count) {
    line[0] = '\0';
    return false;
  }

  /* Home is drawn as pixels by the panel, so it has no text rows. */
  if (ui->screen == FEEDER_UI_HOME) {
    line[0] = '\0';
    return false;
  }

  /* Start with an empty row so unassigned pages clear old text. Page zero
   * displays the screen title.
   */
  line[0] = '\0';
  if (page == UI_TITLE_PAGE &&
      ui->screen == FEEDER_UI_MENU) {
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
  if (ui->screen == FEEDER_UI_MENU) {
    /* Scroll the last option into the final visible row as needed. */
    uint8_t const entry = first_visible_entry(ui->option) + page - UI_FIRST_CONTENT_PAGE;
    label = options[entry];
    selected = entry == ui->option;
  } else if (ui->screen == FEEDER_UI_TEST_PID) {
    /* The panel supplies the intermediate live diagnostics. */
    switch (page) {
      case UI_TITLE_PAGE: label = options[CHANNEL_TEST_PID]; break;
      case UI_PID_EXIT_PAGE: label = return_hint; break;
      default: return false;
    }
  } else if (ui->screen == FEEDER_UI_SENSOR || ui->screen == FEEDER_UI_CAPTURE) {
    /* Share the raw ADC renderer across the readout and capture prompt. */
    bool const capture = ui->screen == FEEDER_UI_CAPTURE;
    if (page == (capture ? UI_VALUE_PAGE : UI_SENSOR_ADC_PAGE)) {
      if (ui->sensor_valid) {
        calibration_count_line(line, adc_label, ui->sensor_counts);
        return false;
      }
      label = adc_unavailable;
    } else if (page == UI_TITLE_PAGE) {
      label = capture ? calibration_points[ui->value] : options[CHANNEL_SENSOR];
    } else if (capture) {
      /* Explain both ways out while keeping the current reading visible. */
      switch (page) {
        case UI_FIRST_CONTENT_PAGE: label = capture_position; break;
        case UI_CAPTURE_SAVE_PAGE:
          if (!ui->sensor_valid) {
            return false;
          }
          label = capture_save;
          break;
        case UI_HINT_PAGE: label = capture_cancel; break;
        default: return false;
      }
    } else if (page == UI_FIRST_CONTENT_PAGE || page == UI_VALUE_PAGE) {
      uint8_t const entry = page - UI_FIRST_CONTENT_PAGE;
      label = entry == SENSOR_BACK ? back_label : calibrate_label;
      selected = entry == ui->value;
    } else {
      return false;
    }
  } else if (ui->screen == FEEDER_UI_CALIBRATION) {
    /* All five entries fit below the title, including the polarity toggle. */
    if (page == UI_TITLE_PAGE) {
      /* Use a placeholder when the selected feeder has no fresh sample. */
      if (ui->sensor_valid) {
        calibration_count_line(line, calibrate_adc_title, ui->sensor_counts);
        return false;
      }
      label = calibrate_adc_missing;
    } else {
      uint8_t const entry = page - UI_FIRST_CONTENT_PAGE;
      const feeder_sensor_settings_t *sensor = &ui->controller->sensor[ui->channel];
      selected = entry == ui->value;
      if (entry == CALIBRATION_BACK) {
        label = back_label;
      } else if (entry == CALIBRATION_DIRECTION) {
        label = sensor->reversed ? direction_reversed : direction_normal;
      } else {
        int16_t const counts = entry == CALIBRATION_LOW ? sensor->low
                               : entry == CALIBRATION_MID ? sensor->midpoint : sensor->high;
        calibration_count_line(line, calibration_points[entry], counts);
        return selected;
      }
    }
  } else if (ui->screen == FEEDER_UI_SETUP) {
    /* Keep the title fixed and scroll the choices when focus reaches the last row. */
    if (page == UI_TITLE_PAGE) {
      label = setup_title;
    } else {
      uint8_t const entry = first_visible_entry(ui->option) + page - UI_FIRST_CONTENT_PAGE;
      label = entry == SETUP_EMULATE_ICONS
                  ? (ui->emulate_icons ? emulate_icons_on : emulate_icons_off)
                  : setup_options[entry];
      selected = entry == ui->option;
    }
  } else if (ui->screen == FEEDER_UI_STALL_TEST) {
    /* Keep both the last load and the minimum visible as the motor slows.
     * A valid zero is a number, while startup and errors have status text.
     */
    switch (page) {
      case UI_TITLE_PAGE: label = stall_titles[ui->stall_direction]; break;
      case UI_FIRST_CONTENT_PAGE:
        if (ui->stepper_configuring) {
          label = motor_configuring;
        } else if (ui->stepper_uart_failed) {
          label = motor_uart_failed;
        } else if (ui->stepper_rejected) {
          label = ui->controller->stepper[ui->channel].current == FEEDER_CURRENT_MIN
                      ? motor_zero_current : motor_rejected;
        } else if (ui->stall_tripped) {
          label = stall_load_label;
        } else if (!ui->stepper_running) {
          label = motor_disabled;
        } else if (!ui->stall_sample_valid) {
          label = stall_waiting;
        } else {
          label = stall_load_label;
        }
        break;
      case UI_VALUE_PAGE:
        if (ui->stall_sample_valid) {
          label = stall_minimum_label;
        } else {
          return false;
        }
        break;
      case UI_STALL_SPEED_PAGE: {
        /* Show the target during a ramp as well as during steady rotation. */
        char *out = line;
        for (const char *prefix = stall_speed_label; *prefix != '\0'; ++prefix) {
          *out++ = *prefix;
        }
        out = motor_decimal(out, ui->stall_speed);
        for (const char *units = stall_speed_units; *units != '\0'; ++units) {
          *out++ = *units;
        }
        *out = '\0';
        return false;
      }
      case UI_HINT_PAGE:
        if (ui->stall_tripped) {
          label = stall_tripped_label;
          break;
        }
        if (!ui->stepper_running) {
          return false;
        }
        label = stall_adjust_hint;
        break;
      case UI_STALL_EXIT_PAGE:
        label = ui->stepper_configuring || ui->stepper_running
                    ? stall_stop_hint : stall_exit_hint;
        break;
      case UI_STALL_THRESHOLD_PAGE:
        stall_threshold_line(line, stall_threshold_label,
                             ui->controller->stall_threshold[ui->channel][ui->stall_direction]);
        return false;
      default: return false;
    }
    /* Append the raw measurement to its short LCD prefix. Both fields
     * fit the display width even at the maximum encoded register value.
     */
    if (label == stall_load_label || label == stall_minimum_label) {
      char *out = line;
      while (*label != '\0') {
        *out++ = *label++;
      }
      motor_decimal(out, page == UI_FIRST_CONTENT_PAGE ? ui->stall_load : ui->stall_minimum);
      return false;
    }
  } else if (ui->screen == FEEDER_UI_STEPPER) {
    uint16_t numeric_value = 0u; /* Populated by a numeric setting row. */
    /* Scroll enough to keep the selected row visible below the fixed title. */
    uint8_t const first = first_visible_entry(ui->value);
    uint8_t const row_page = page == UI_TITLE_PAGE ? page : page + first;
    if (ui->stepper_running && !ui->stepper_editing) {
      /* Keep the active rate and controls visible for either jog direction. */
      switch (page) {
        case UI_TITLE_PAGE:
          label = motor_rate;
          break;
        case UI_FIRST_CONTENT_PAGE:
          label = motor_rate_hint;
          break;
        case UI_VALUE_PAGE:
          label = motor_stop;
          break;
        default:
          return false;
      }
      char *out = line;
      while (*label != '\0') {
        *out++ = *label++;
      }
      *out = '\0';
      if (page == UI_TITLE_PAGE) {
        motor_decimal(out, ui->controller->stepper[ui->channel].feed_rate * FEEDER_FEED_RATE_UNIT_PPS);
      }
      return page == UI_VALUE_PAGE;
    }
    switch (row_page) {
      case UI_TITLE_PAGE:
        /* Show the current driver state in the title row. */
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
      case STEPPER_IDLE_TIMEOUT + UI_FIRST_CONTENT_PAGE:
        label = motor_idle_timeout;
        numeric_value = ui->stepper_editing && ui->value == STEPPER_IDLE_TIMEOUT
                            ? ui->stepper_preview :
                              ui->controller->stepper[ui->channel].idle_seconds;
        break;
      case STEPPER_FEED_RATE + UI_FIRST_CONTENT_PAGE:
        label = motor_rate;
        numeric_value = ui->stepper_editing && ui->value == STEPPER_FEED_RATE
                            ? ui->stepper_preview : ui->controller->stepper[ui->channel].feed_rate;
        numeric_value *= FEEDER_FEED_RATE_UNIT_PPS;
        break;
      case STEPPER_STALL_RETRACT + UI_FIRST_CONTENT_PAGE:
        label = stall_titles[FEEDER_STALL_RETRACT];
        break;
      case STEPPER_STALL_FEED + UI_FIRST_CONTENT_PAGE:
        label = stall_titles[FEEDER_STALL_FEED];
        break;
      case STEPPER_SG_RETRACT + UI_FIRST_CONTENT_PAGE:
      case STEPPER_SG_FEED + UI_FIRST_CONTENT_PAGE: {
        /* Apply the preview only to its own threshold row. The other
         * direction continues to show its committed setting.
         */
        feeder_stall_direction_t const dir = row_page == STEPPER_SG_FEED + UI_FIRST_CONTENT_PAGE
                                                ? FEEDER_STALL_FEED : FEEDER_STALL_RETRACT;
        bool const active = row_page == ui->value + UI_FIRST_CONTENT_PAGE;
        stall_threshold_line(line, stall_menu_labels[dir], ui->stepper_editing && active
                             ? ui->stepper_preview : ui->controller->stall_threshold[ui->channel][dir]);
        return active;
      }
      default: return false;
    }
    selected = row_page == ui->value + UI_FIRST_CONTENT_PAGE;

    /* Render numeric settings in place. The fixed prefixes, pulse count,
     * idle seconds and current fraction fit within 21 columns.
     */
    if (row_page == STEPPER_CURRENT + UI_FIRST_CONTENT_PAGE ||
        row_page == STEPPER_JOG_COUNT + UI_FIRST_CONTENT_PAGE ||
        row_page == STEPPER_FEED_RATE + UI_FIRST_CONTENT_PAGE ||
        row_page == STEPPER_IDLE_TIMEOUT + UI_FIRST_CONTENT_PAGE) {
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
    /* Keep the reset action below Back so a second click is harmless. */
    switch (page) {
      case UI_TITLE_PAGE: label = sd_reset_prompt; break;
      case UI_FIRST_CONTENT_PAGE: label = back_label; selected = ui->value == UI_SD_BACK; break;
      case UI_VALUE_PAGE: label = sd_reset_label; selected = ui->value == UI_SD_CONFIRM; break;
      default: return false;
    }
  } else if (ui->screen != FEEDER_UI_MENU) {
    /* All value pickers reserve the first option for Back and keep the
     * current choice on the next line, even during a live preview.
     */
    bool const duration = ui->screen == FEEDER_UI_STATUS_DURATION;
    bool const brightness = ui->screen == FEEDER_UI_BRIGHTNESS;
    bool const backlight = ui->screen == FEEDER_UI_BACKLIGHT;
    bool const material = ui->screen == FEEDER_UI_MATERIAL;
    bool const back = duration ? ui->value == STATUS_DURATION_BACK
                      : brightness ? ui->value == BRIGHTNESS_BACK
                      : backlight ? ui->value == BACKLIGHT_BACK
                      : ui->value == (material ? FEEDER_MATERIAL_UNKNOWN : FEEDER_COLOR_UNKNOWN);
    switch (page) {
      case UI_TITLE_PAGE:
        label = duration || brightness || backlight ? setup_options[ui->option] : options[ui->option];
        break;
      case UI_FIRST_CONTENT_PAGE:
        label = back_label;
        selected = back;
        break;
      case UI_VALUE_PAGE:
        /* While Back is selected, display the committed value again. */
        selected = !back;
        if (duration) {
          /* Format the preview in seconds, or show the saved value on Back. */
          char *out = motor_decimal(line, back ? ui->controller->status_seconds : ui->value);
          for (const char *unit = seconds_suffix; *unit != '\0'; ++unit) {
            *out++ = *unit;
          }
          *out = '\0';
          return selected;
        }
        if (brightness) {
          char *out = motor_decimal(line, feeder_ui_brightness(ui));
          *out++ = '%';
          *out = '\0';
          return selected;
        }
        if (backlight) {
          label = backlight_colors[feeder_ui_backlight(ui)];
        } else {
          const feeder_filament_t *filament = &ui->controller->filament[ui->channel];
          label = material ? feeder_material_label(back ? filament->material : (feeder_material_t)ui->value)
                           : feeder_color_label(back ? filament->color : (feeder_color_t)ui->value);
        }
        break;
      case UI_HINT_PAGE: label = back ? return_hint : save_hint; break;
      default: return false;
    }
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


display_menu_arrow_t feeder_ui_arrow(const feeder_ui_t *ui, uint8_t page) {
  /* Home tiles, titles and empty rows have no text arrows. */
  uint8_t const row_count = ui->screen == FEEDER_UI_STALL_TEST || ui->screen == FEEDER_UI_TEST_PID
                                ? DISPLAY_READOUT_ROW_COUNT : DISPLAY_MENU_ROW_COUNT;
  if (ui->screen == FEEDER_UI_HOME || page == UI_TITLE_PAGE || page >= row_count) {
    return DISPLAY_ARROW_NONE;
  }

  /* Distinguish screen changes from actions such as Load, Save and Jog. */
  uint8_t const row = page - UI_FIRST_CONTENT_PAGE;
  switch (ui->screen) {
    case FEEDER_UI_MENU: {
      /* Use the same scroll offset as the label formatter. */
      uint8_t const entry = row + first_visible_entry(ui->option);
      if (entry == CHANNEL_BACK) {
        return DISPLAY_ARROW_BACK;
      }
      return entry >= CHANNEL_MATERIAL && entry <= CHANNEL_STEPPER
                 ? DISPLAY_ARROW_NEXT : DISPLAY_ARROW_NONE;
    }
    case FEEDER_UI_SETUP: {
      /* Follow the scrolled label and leave the inline toggle without a submenu arrow. */
      uint8_t const entry = row + first_visible_entry(ui->option);
      if (entry == SETUP_BACK) {
        return DISPLAY_ARROW_BACK;
      }
      return entry == SETUP_EMULATE_ICONS ? DISPLAY_ARROW_NONE : DISPLAY_ARROW_NEXT;
    }
    case FEEDER_UI_STEPPER: {
      /* During motion the jog screen replaces the menu and has no submenus. */
      if (ui->stepper_running && !ui->stepper_editing) {
        return DISPLAY_ARROW_NONE;
      }
      /* The diagnostic entry opens a screen and may scroll up from the bottom. */
      uint8_t const entry = row + first_visible_entry(ui->value);
      if (entry == STEPPER_BACK) {
        return DISPLAY_ARROW_BACK;
      }
      return (entry == STEPPER_STALL_RETRACT || entry == STEPPER_STALL_FEED) && ui->stepper_supported
                 ? DISPLAY_ARROW_NEXT : DISPLAY_ARROW_NONE;
    }
    case FEEDER_UI_TEST_PID:
      return page == UI_PID_EXIT_PAGE ? DISPLAY_ARROW_BACK : DISPLAY_ARROW_NONE;
    case FEEDER_UI_SENSOR:
      /* The live ADC row is an informational value with no arrow. */
      if (row == SENSOR_CALIBRATE) {
        return DISPLAY_ARROW_NEXT;
      }
      return row == SENSOR_BACK ? DISPLAY_ARROW_BACK : DISPLAY_ARROW_NONE;
    case FEEDER_UI_CALIBRATION:
      /* Only point rows open the capture screen. Direction is inline. */
      if (row == CALIBRATION_BACK) {
        return DISPLAY_ARROW_BACK;
      }
      return row <= CALIBRATION_HIGH ? DISPLAY_ARROW_NEXT : DISPLAY_ARROW_NONE;
    case FEEDER_UI_CAPTURE:
      return DISPLAY_ARROW_NONE;
    case FEEDER_UI_STALL_TEST:
      return page == UI_STALL_EXIT_PAGE ? DISPLAY_ARROW_BACK : DISPLAY_ARROW_NONE;
    default:
      /* The pickers and SD confirmation place Back immediately below the title. */
      return row == UI_SD_BACK ? DISPLAY_ARROW_BACK : DISPLAY_ARROW_NONE;
  }
}
