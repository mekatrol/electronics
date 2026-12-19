/* The panel adapter links actual pins, the encoder decoder, the menu state,
 * the SD settings service, the stepper timer and the display driver. It reads inputs and
 * translates menu events into requests for other modules and polls the
 * driver UART for raw StallGuard load during the continuous bench test.
 */

#include "board_pins.h"
#include "display.h"
#include "encoder.h"
#include "feeder_panel.h"
#include "feeder_proportional.h"
#include "feeder_settings.h"
#include "feeder_ui.h"
#include "gpio.h"
#include "hal.h"
#include "stepper.h"
#include "status_message.h"
#include "tmc2209.h"

#include <stddef.h>

static encoder_t encoder;
/* Start with an enabled SG threshold of 20 on every controller boot.
 * The operator can change it for the rest of the current session.
 */
static feeder_ui_t ui = {.stall_threshold = FEEDER_UI_STALL_THRESHOLD_DEFAULT};
static uint8_t page; /* Next eight-pixel LCD strip to refresh. */
static uint8_t home_arrow_frame; /* Quarter-turn sampled once per full Home refresh. */
static feeder_p_snapshot_t sensor_frame; /* One control snapshot for every strip in a sensor refresh. */
static bool dialog_drawn; /* True while the last refresh used the modal layout. */

static bool jog_rate_changed; /* Queue one save after the current jog ends. */
static uint32_t stall_poll_ms; /* Millisecond timestamp of last rate change or read request. */
static bool stall_first_poll; /* True until the initial read at the requested speed starts. */

enum {
  PANEL_TITLE_PAGE = 0u, /* First refresh strip and top of each text menu title. */
  PANEL_HOME_FRAME_MS = 400u, /* Hold each quarter-turn for 400 ms so it is readable on the LCD. */
  PANEL_SENSOR_STATUS = 1u, /* Shadow mode and feedback health. */
  PANEL_SENSOR_COUNTS = 2u, /* Latest ADC counts and current error. */
  PANEL_SENSOR_GAIN = 3u, /* Target counts and Kp in hundredths. */
  PANEL_SENSOR_UNUSED_GAINS = 4u, /* Zero Ki and Kd for this stage. */
  PANEL_SENSOR_RATE = 5u, /* Requested and applied STEP pulses/s. */
  PANEL_DECIMAL_RADIX = 10, /* Render values in base ten. */
  PANEL_DECIMAL_START = 1000, /* Highest decimal place for signed Hall error. */
  PANEL_DIALOG_TEXT_PAGE = 3u, /* Put the dialog text near the vertical center. */
  BACKLIGHT_ROUNDING = FEEDER_BRIGHTNESS_MAX / 2u, /* Round to the nearest LED code. */
  STALL_SETTLE_MS = 250u, /* Allow several full steps at the target before sampling. */
  STALL_SAMPLE_MS = 25u, /* Leave room for one UART read and bus gap per request. */
};

/* Feeder order follows the physical socket labels on the SKR board. Keep
 * the translation explicit so the UI never uses Setup as a socket index.
 */
static const stepper_channel_t feeder_sockets[FEEDER_CHANNEL_COUNT] = {
    STEPPER_X, STEPPER_Y, STEPPER_Z, STEPPER_E0, STEPPER_E1,
};
/* Map each menu color to its active red, green and blue components. The
 * selected brightness supplies the intensity for each active component.
 */
static const bool backlight_rgb[FEEDER_BACKLIGHT_COUNT][3] = {
    [FEEDER_BACKLIGHT_WHITE] = {true, true, true},
    [FEEDER_BACKLIGHT_RED] = {true, 0u, 0u},
    [FEEDER_BACKLIGHT_GREEN] = {0u, true, 0u},
    [FEEDER_BACKLIGHT_BLUE] = {0u, 0u, true},
    [FEEDER_BACKLIGHT_YELLOW] = {true, true, 0u},
    [FEEDER_BACKLIGHT_CYAN] = {0u, true, true},
    [FEEDER_BACKLIGHT_MAGENTA] = {true, 0u, true},
};

/* Pack the two encoder signals into the form expected by the transition
 * lookup.
 */
static uint8_t encoder_pins(void) {
  return (gpio_read(BOARD_DISPLAY_ENCODER_A_PIN) << 1u) |
         gpio_read(BOARD_DISPLAY_ENCODER_B_PIN);
}

void feeder_panel_initialize(feeder_controller_t *controller) {
  /* TODO: verify on hardware the detent sequence and active-low button. */
  gpio_configure_input(BOARD_DISPLAY_ENCODER_A_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_B_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_BUTTON_PIN, true);
  /* Sample the initial electrical states before polling so startup does not
   * fabricate an encoder transition or click.
   */
  encoder.previous = encoder_pins();
  encoder.pressed = !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN);
  /* Use the shared feeder settings and seed defaults before the SD service
   * attempts a restore.
   */
  ui.controller = controller;
  feeder_settings_defaults(controller);

  /* Set up the identified TMC2209 at boot, with ENABLE still inactive.
   * Leave the UI's enable request clear so this transaction cannot energize
   * the motor. An explicit Enable reapplies the selected current after SD load.
   */
  (void)tmc2209_configure(STEPPER_X, FEEDER_CURRENT_DEFAULT, false);
}

/* Sample the commanded enable and timer activity for button interpretation
 * and rendering. The interrupt may complete a move between panel passes.
 */
static void sample_stepper_state(void) {
  /* Both motor screens display the selected socket's actual timer state. */
  if (ui.screen == FEEDER_UI_STEPPER || ui.screen == FEEDER_UI_STALL_TEST) {
    stepper_channel_t const socket = feeder_sockets[ui.channel];
    ui.stepper_supported = tmc2209_supported(socket);
    ui.stepper_enabled = stepper_bench_enabled(socket);
    ui.stepper_running = stepper_bench_running(socket);
  }
}

/* Advance configuration and load reads without blocking panel input. A
 * verified setup is required before either motor screen can energize a socket.
 */
static void service_motor_driver(void) {
  /* Drain boot setup as well as requests made from either motor screen. */
  uint16_t load;
  tmc2209_result_t const result = tmc2209_service(&load);
  if (result == TMC2209_PENDING) {
    return;
  }

  bool const stall_test = ui.screen == FEEDER_UI_STALL_TEST;
  /* The selected feeder cannot change until Back cancels the transaction. */
  if (ui.stepper_configuring) {
    ui.stepper_configuring = false;
    if (result != TMC2209_CONFIGURED) {
      ui.stepper_uart_failed = result == TMC2209_FAILED;
      return;
    }

    /* Apply the saved idle interval through the normal enable path.
     * While the stall waveform is active, Timer 0 services STEP edges
     * instead of the idle timeout.
     */
    stepper_channel_t const socket = feeder_sockets[ui.channel];
    ui.stepper_rejected = !stepper_bench_enable(
        socket, ui.controller->stepper[ui.channel].idle_seconds);
    if (stall_test && !ui.stepper_rejected) {
      /* Release the newly enabled driver if motion could not claim the timer. */
      if (!stepper_start_stall_test(socket)) {
        stepper_bench_disable(socket);
        ui.stepper_rejected = true;
      }
      stall_poll_ms = hal_milliseconds();
      stall_first_poll = true;
    }
    return;
  }

  /* Poll only while this screen still owns active motion. A stop from
   * another interface also cancels the driver transaction.
   */
  if (!stall_test) {
    return;
  }
  stepper_channel_t const socket = feeder_sockets[ui.channel];
  if (!stepper_bench_running(socket)) {
    return;
  }
  if (result == TMC2209_FAILED) {
    /* A bench run with no feedback cannot show where the motor stalls. */
    stepper_bench_disable(socket);
    ui.stepper_uart_failed = true;
    return;
  }
  /* Wait for the timer ramp and then let fresh full-step measurements
   * replace the previous speed's result. Ignore any reply still in flight
   * when the user turned the encoder.
   */
  uint32_t const now = hal_milliseconds();
  if (!stepper_stall_at_speed(socket)) {
    stall_poll_ms = now;
    return;
  }
  if (result == TMC2209_STALL_SAMPLE && !stall_first_poll &&
      feeder_ui_stall_sample(&ui, load)) {
    /* Cancel the STEP timer and release ENABLE immediately. Keep the
     * screen and triggering sample visible until the operator exits.
     */
    stepper_bench_disable(socket);
    return;
  }

  /* Pace reads so requests never overlap on the single wire. The first
   * read after a speed change waits for the longer settling interval.
   */
  uint32_t const interval = stall_first_poll ? STALL_SETTLE_MS : STALL_SAMPLE_MS;
  if (now - stall_poll_ms >= interval) {
    if (tmc2209_request_stall_sample()) {
      stall_poll_ms = now;
      stall_first_poll = false;
    } else {
      /* If the driver no longer accepts reads, release the bench motor. */
      stepper_bench_disable(socket);
      ui.stepper_uart_failed = true;
    }
  }
}

void feeder_panel_input(void) {
  bool click;
  /* The button is interpreted as pressed when low. Pass both raw inputs
   * through the decoder before using movement or clicks.
   */
  int8_t direction = encoder_sample(&encoder, encoder_pins(),
      !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN), &click);
  /* Refresh supported-socket and motion state before interpreting input. */
  sample_stepper_state();
  /* A modal consumes both turns and the dismiss click. Keep consuming input
   * until the renderer switches back, so a click at expiry cannot activate
   * an item that is still obscured. Driver service must still run.
   */
  uint32_t const now_ms = hal_milliseconds();
  if (jog_rate_changed && !ui.stepper_running) {
    /* Leave the LCD available for live adjustment until motion ends. */
    jog_rate_changed = false;
    feeder_settings_changed(ui.controller, now_ms);
  }
  if (status_message_text(now_ms)[0] != '\0' || dialog_drawn) {
    if (click) {
      status_message_dismiss(now_ms);
      page = PANEL_TITLE_PAGE;
      /* Keep a stop available on the first press even when storage
       * feedback appeared during a bench move or pending motor setup.
       */
      if ((ui.screen == FEEDER_UI_STEPPER || ui.screen == FEEDER_UI_STALL_TEST) &&
          (ui.stepper_running || ui.stepper_configuring)) {
        tmc2209_cancel();
        ui.stepper_configuring = false;
        stepper_bench_disable(feeder_sockets[ui.channel]);
      }
    }
    service_motor_driver();
    return;
  }
  if (direction != 0) {
    uint16_t const previous_speed = ui.stall_speed;
    feeder_stepper_settings_t *motor = ui.screen == FEEDER_UI_STEPPER
                                          ? &ui.controller->stepper[ui.channel] : NULL;
    uint8_t const previous_rate = motor ? motor->feed_rate : 0u;
    feeder_ui_move(&ui, direction > 0);
    /* Apply each jog adjustment immediately and save the final starting
     * rate after the last pulse or a stop.
     */
    if (motor && motor->feed_rate != previous_rate) {
      stepper_set_speed(feeder_sockets[ui.channel], motor->feed_rate * FEEDER_FEED_RATE_UNIT_PPS);
      jog_rate_changed = true;
    }
    /* Publish a live target only for a real change. Samples and the
     * minimum will restart after the new rate settles.
     */
    if (ui.screen == FEEDER_UI_STALL_TEST && ui.stall_speed != previous_speed) {
      stepper_stall_set_speed(feeder_sockets[ui.channel], ui.stall_speed);
      stall_poll_ms = hal_milliseconds();
      stall_first_poll = true;
    }
  }
  /* Let each accepted click change screen or queue storage work. Suspend
   * clicks during load or initialization so an edit does not race with
   * restored settings.
   */
  if (click && (!feeder_settings_loading() || ui.screen == FEEDER_UI_STALL_TEST)) {
    /* A click must always be able to leave an active stall test. */
    feeder_ui_action_t const action = feeder_ui_press(&ui);
    switch (action) {
      case FEEDER_UI_SAVE:
        feeder_settings_changed(ui.controller, hal_milliseconds());
        break;
      case FEEDER_UI_INITIALIZE_SD:
        feeder_settings_initialize_card(ui.controller, hal_milliseconds());
        break;
      case FEEDER_UI_STALL_START:
      case FEEDER_UI_STEPPER_ENABLE:
        /* Supersede any pending boot setup so the user's request applies
         * the saved run and hold limit along with the fixed STEP resolution.
         * ENABLE stays inactive during configuration.
         */
        tmc2209_cancel();
        if (action == FEEDER_UI_STALL_START) {
          /* Cancel a prior jog or hold before applying stall-test settings. */
          stepper_bench_disable(feeder_sockets[ui.channel]);
        }
        ui.stepper_configuring = tmc2209_configure(
            feeder_sockets[ui.channel], ui.controller->stepper[ui.channel].current,
            action == FEEDER_UI_STALL_START);
        ui.stepper_rejected = !ui.stepper_configuring;
        break;
      case FEEDER_UI_STEPPER_DISABLE:
        /* Cancel pending configuration before releasing a possible hold. */
        tmc2209_cancel();
        ui.stepper_configuring = false;
        stepper_bench_disable(feeder_sockets[ui.channel]);
        break;
      case FEEDER_UI_STEPPER_JOG_LOW:
      case FEEDER_UI_STEPPER_JOG_HIGH:
        /* Translate the saved settings into an edge count and starting rate. */
        ui.stepper_rejected = !stepper_bench_move(
            feeder_sockets[ui.channel], action == FEEDER_UI_STEPPER_JOG_HIGH,
            ui.controller->stepper[ui.channel].jog * FEEDER_JOG_PULSES_PER_UNIT,
            ui.controller->stepper[ui.channel].feed_rate * FEEDER_FEED_RATE_UNIT_PPS);
        break;
      case FEEDER_UI_NO_CHANGE:
        break;
    }
    /* Restart display refresh at the top after processing a click.
     */
    page = 0u;
  }

  /* Process the input first so a pending cancellation wins over a reply
   * that became ready during this polling pass.
   */
  service_motor_driver();
}

/* Write a short label and a signed value without pulling stdio into the
 * LCD path. The sensor fields fit up to four decimal digits plus a sign. */
static char *sensor_value(char *out, const char *label, int16_t value) {
  /* Copy the label and give negative values a leading sign. */
  while (*label != '\0') {
    *out++ = *label++;
  }
  if (value < 0) {
    *out++ = '-';
    value = -value;
  }

  /* Skip leading zeros while retaining the units digit for a zero value. */
  char *const first = out;
  for (int16_t place = PANEL_DECIMAL_START; place != 0; place /= PANEL_DECIMAL_RADIX) {
    if (value >= place || place == 1 || out != first) {
      *out++ = (char)('0' + value / place);
      value %= place;
    }
  }
  *out = '\0';
  return out;
}

static const char *sensor_line(uint8_t row, char *line) {
  static const char statuses[][FEEDER_HOME_COLUMNS + 1u] = {
      [FEEDER_P_VALID] = "P shadow: OK",
      [FEEDER_P_WAITING] = "P shadow: waiting",
      [FEEDER_P_ADC_ERROR] = "P shadow: ADC error",
      [FEEDER_P_STALE] = "P shadow: stale",
      [FEEDER_P_BOARD_FAULT] = "P shadow: board fault",
  };
  static const char adc[] = "ADC ";
  static const char error[] = " Err ";
  static const char target[] = "SP ";
  static const char gain[] = " Kp x100 ";
  static const char integral[] = "Ki ";
  static const char derivative[] = " Kd ";
  static const char requested[] = "Req ";
  static const char applied[] = " Out ";

  /* Override the readout rows only. The UI still owns the title and Back.
   * Every line fits 21 characters, including signed counts and errors. */
  switch (row) {
    case PANEL_SENSOR_STATUS:
      return statuses[sensor_frame.fault];
    case PANEL_SENSOR_COUNTS:
      (void)sensor_value(sensor_value(line, adc, sensor_frame.sample.counts),
                         error, sensor_frame.error_counts);
      break;
    case PANEL_SENSOR_GAIN:
      (void)sensor_value(sensor_value(line, target, FEEDER_P_SETPOINT_COUNTS),
                         gain, FEEDER_P_GAIN);
      break;
    case PANEL_SENSOR_UNUSED_GAINS:
      (void)sensor_value(sensor_value(line, integral, FEEDER_P_UNUSED_GAIN),
                         derivative, FEEDER_P_UNUSED_GAIN);
      break;
    case PANEL_SENSOR_RATE:
      (void)sensor_value(sensor_value(line, requested, sensor_frame.requested_pps),
                         applied, FEEDER_P_APPLIED_PPS);
      break;
    default:
      break;
  }
  return line;
}

void feeder_panel_display(void) {
  /* Apply the preview or saved color and brightness. The driver caches the
   * applied color to avoid repeating unchanged LED data.
   */
  const bool *rgb = backlight_rgb[feeder_ui_backlight(&ui)];
  uint8_t const level = (feeder_ui_brightness(&ui) * UINT8_MAX + BACKLIGHT_ROUNDING)
                        / FEEDER_BRIGHTNESS_MAX;
  display_module_set_backlight(rgb[0] ? level : 0u, rgb[1] ? level : 0u,
                              rgb[2] ? level : 0u);

  /* Render the actual timer state, including stops initiated through UART. */
  sample_stepper_state();
  /* Switch layouts at the top of the screen. Refresh one strip at a time
   * so dismissing or replacing a message cannot block encoder polling.
   */
  uint32_t const now_ms = hal_milliseconds();
  const char *status = status_message_text(now_ms);
  bool const show_dialog = status[0] != '\0';
  if (show_dialog != dialog_drawn) {
    page = PANEL_TITLE_PAGE;
    dialog_drawn = show_dialog;
  }

  if (show_dialog) {
    /* Every dialog strip contributes to the border, including blank ones. */
    static const char empty[] = "";
    display_module_write_dialog_page(page, page == PANEL_DIALOG_TEXT_PAGE ? status : empty);
  } else if (ui.screen == FEEDER_UI_HOME) {
    /* Hold the same arrow orientation across all strips of this refresh. */
    if (page == PANEL_TITLE_PAGE) {
      home_arrow_frame = (now_ms / PANEL_HOME_FRAME_MS) % FEEDER_HOME_ARROW_FRAMES;
    }

    /* Transfer one graphical strip per panel pass to keep refresh bounded. */
    uint8_t pixels[DISPLAY_WIDTH_PIXELS];
    feeder_home_page(ui.controller, ui.channel, ui.emulate_icons, home_arrow_frame, page, pixels);
    display_module_write_pixel_page(page, pixels);
  } else {
    /* Use compact rows for both live readouts. Capture sensor data at the
     * first strip so a conversion halfway through cannot split its fields. */
    bool const sensor = ui.screen == FEEDER_UI_SENSOR;
    if (sensor && page == PANEL_TITLE_PAGE) {
      sensor_frame = *feeder_proportional_snapshot(ui.channel);
    }
    uint8_t const height = sensor || ui.screen == FEEDER_UI_STALL_TEST
                               ? DISPLAY_READOUT_ROW_HEIGHT : DISPLAY_MENU_ROW_HEIGHT;
    uint8_t const y = page * DISPLAY_PAGE_HEIGHT;
    uint8_t const first = y / height;
    uint8_t const offset = y % height;

    /* A row boundary carries a rule if the current or preceding row is
     * selected. Use an empty logical row below the menu for the bottom rule.
     */
    char scratch[FEEDER_HOME_COLUMNS + 1u];
    bool const previous = first > PANEL_TITLE_PAGE && feeder_ui_line(&ui, first - 1u, scratch);
    char upper[FEEDER_HOME_COLUMNS + 1u];
    char lower[FEEDER_HOME_COLUMNS + 1u];
    bool const upper_selected = feeder_ui_line(&ui, first, upper);
    bool const lower_selected = feeder_ui_line(&ui, first + 1u, lower);
    display_menu_row_t rows[2] = {
        {upper, feeder_ui_arrow(&ui, first), first == PANEL_TITLE_PAGE, previous || upper_selected},
        {lower, feeder_ui_arrow(&ui, first + 1u), false, upper_selected || lower_selected},
    };

    /* Apply sensor data to either text row that intersects this strip. */
    if (sensor) {
      rows[0].text = sensor_line(first, upper);
      rows[1].text = sensor_line(first + 1u, lower);
    }
    display_module_write_menu_page(page, offset, height, rows);
  }

  /* Refresh one bounded hardware page per service pass. */
  page = (page + 1u) % DISPLAY_PAGE_COUNT;
}
