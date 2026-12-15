/* The panel adapter links actual pins, the encoder decoder, the menu state,
 * the SD settings service, the stepper timer and the display driver. It reads inputs and
 * translates menu events into requests for other modules.
 */

#include "ads1015.h"
#include "board_pins.h"
#include "display.h"
#include "encoder.h"
#include "feeder_panel.h"
#include "feeder_settings.h"
#include "feeder_ui.h"
#include "gpio.h"
#include "stepper.h"
#include "tmc2209.h"

static encoder_t encoder;
static feeder_ui_t ui;
static uint8_t page;

enum { BACKLIGHT_LEVEL = 64u };

/* Feeder order follows the physical socket labels on the SKR board. Keep
 * the translation explicit so the UI never uses Setup as a socket index.
 */
static const stepper_channel_t feeder_sockets[FEEDER_CHANNEL_COUNT] = {
    STEPPER_X, STEPPER_Y, STEPPER_Z, STEPPER_E0, STEPPER_E1,
};
/* Map each menu color to red, green and blue intensities. Values are per
 * component in the LED's 0 to 255 range.
 */
static const uint8_t backlight_rgb[FEEDER_BACKLIGHT_COUNT][3] = {
    [FEEDER_BACKLIGHT_WHITE] = {BACKLIGHT_LEVEL, BACKLIGHT_LEVEL, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_RED] = {BACKLIGHT_LEVEL, 0u, 0u},
    [FEEDER_BACKLIGHT_GREEN] = {0u, BACKLIGHT_LEVEL, 0u},
    [FEEDER_BACKLIGHT_BLUE] = {0u, 0u, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_YELLOW] = {BACKLIGHT_LEVEL, BACKLIGHT_LEVEL, 0u},
    [FEEDER_BACKLIGHT_CYAN] = {0u, BACKLIGHT_LEVEL, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_MAGENTA] = {BACKLIGHT_LEVEL, 0u, BACKLIGHT_LEVEL},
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
  (void)tmc2209_configure(STEPPER_X, FEEDER_CURRENT_DEFAULT);
}

/* Sample the commanded enable and timer activity for button interpretation
 * and rendering. The interrupt may complete a move between panel passes.
 */
static void sample_stepper_state(void) {
  ui.scope_running = stepper_continuous_scope_y_running();
  /* Setup has no socket. Only the Stepper screen consumes these samples. */
  if (ui.screen == FEEDER_UI_STEPPER) {
    stepper_channel_t const socket = feeder_sockets[ui.channel];
    ui.stepper_supported = tmc2209_supported(socket);
    ui.stepper_enabled = stepper_bench_enabled(socket);
    ui.stepper_running = stepper_bench_running(socket);
  }
}

/* Advance boot and pre-enable UART configuration without blocking input.
 * Only the user-initiated Enable transaction may energize a socket.
 */
static void service_motor_driver(void) {
  /* Drain the boot transaction as well as any request from the panel. */
  tmc2209_result_t const result = tmc2209_service();
  if (!ui.stepper_configuring || result == TMC2209_PENDING) {
    return;
  }

  /* The same feeder remains selected until Back cancels this transaction.
   * Only a verified write count authorizes assertion of ENABLE.
   */
  ui.stepper_configuring = false;
  if (result == TMC2209_CONFIGURED) {
    ui.stepper_rejected = !stepper_bench_enable(feeder_sockets[ui.channel]);
  } else {
    ui.stepper_uart_failed = result == TMC2209_FAILED;
  }
}

void feeder_panel_input(void) {
  bool click;
  /* The button is interpreted as pressed when low. Pass both raw inputs
   * through the decoder before using movement or clicks.
   */
  int8_t direction = encoder_sample(&encoder, encoder_pins(),
      !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN), &click);
  if (direction != 0) {
    feeder_ui_move(&ui, direction > 0);
  }
  /* Let each accepted click change screen or queue storage work. Suspend
   * clicks during load or initialization so an edit does not race with
   * restored settings.
   */
  if (click && !feeder_settings_loading()) {
    /* Read the actual timer state before interpreting Start/Stop. UART
     * cancellation can change it between panel clicks.
     */
    sample_stepper_state();
    feeder_ui_action_t const action = feeder_ui_press(&ui);
    switch (action) {
      case FEEDER_UI_SAVE:
        feeder_settings_changed();
        break;
      case FEEDER_UI_INITIALIZE_SD:
        feeder_settings_initialize_card();
        break;
      case FEEDER_UI_SCOPE_Y_LOW:
      case FEEDER_UI_SCOPE_Y_HIGH:
        /* Arm the continuous disabled-driver test and return to polling.
         * A busy timer leaves the toggle in its stopped state.
         */
        (void)stepper_start_continuous_scope_y(action == FEEDER_UI_SCOPE_Y_HIGH);
        break;
      case FEEDER_UI_SCOPE_STOP:
        /* Stop on the toggle or Back without cancelling an unrelated jog. */
        stepper_stop_continuous_scope_y();
        break;
      case FEEDER_UI_STEPPER_ENABLE:
        /* Supersede any pending boot setup so the user's request applies
         * the saved run and hold limit along with the fixed STEP resolution.
         * ENABLE stays inactive during configuration.
         */
        tmc2209_cancel();
        ui.stepper_configuring = tmc2209_configure(
            feeder_sockets[ui.channel], ui.controller->stepper[ui.channel].current);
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
        /* Translate the saved encoder units to the exact bounded edge count. */
        ui.stepper_rejected = !stepper_bench_move(
            feeder_sockets[ui.channel], action == FEEDER_UI_STEPPER_JOG_HIGH,
            ui.controller->stepper[ui.channel].jog * FEEDER_JOG_PULSES_PER_UNIT);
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

static const char *adc_line(char *line) {
  int16_t counts;
  /* Show a diagnostic status until the chosen channel has a usable raw ADC
   * sample.
   */
  switch (ads1015_feeder_sample(ui.channel, &counts)) {
    case ADS1015_WAITING:
      return "ADC: waiting";
    case ADS1015_ERROR:
      return "Sensor unavailable";
    case ADS1015_READY:
      break;
  }

  /* Build the short ADC label directly, including a minus sign for signed
   * counts.
   */
  char *out = line;
  *out++ = 'A';
  *out++ = 'D';
  *out++ = 'C';
  *out++ = ':';
  *out++ = ' ';
  if (counts < 0) {
    *out++ = '-';
    counts = -counts;
  }
  /* Print decimal digits without leading zeroes, retaining the units digit
   * so zero still appears as 0.
   */
  char *first_digit = out;
  for (int16_t place = 1000; place > 0; place /= 10) {
    if (counts >= place || place == 1 || out != first_digit) {
      *out++ = (char)('0' + counts / place);
      counts %= place;
    }
  }
  *out = '\0';
  return line;
}

void feeder_panel_display(void) {
  /* Apply either a preview color or the saved color. The driver caches the
   * applied color to avoid repeating unchanged LED data.
   */
  const uint8_t *rgb = backlight_rgb[feeder_ui_backlight(&ui)];
  display_module_set_backlight(rgb[0], rgb[1], rgb[2]);

  /* Render the actual timer state, including stops initiated through UART. */
  sample_stepper_state();
  char line[FEEDER_HOME_COLUMNS + 1u];
  const char *text = line;
  bool inverted = false;
  /* Use the full display for feeder menu entries. On other screens use
   * that page for SD status, and substitute live ADC text on the sensor
   * screen's reading row.
   */
  if (page == DISPLAY_PAGE_COUNT - 1u && ui.screen != FEEDER_UI_MENU) {
    text = feeder_settings_status(ui.screen == FEEDER_UI_HOME);
  } else if (page == 2u && ui.screen == FEEDER_UI_SENSOR) {
    text = adc_line(line);
  } else {
    inverted = feeder_ui_line(&ui, page, line);
  }
  /* Write one eight-pixel-high page on each service pass to spread display
   * work over time.
   */
  display_module_write_text_page(page, text, inverted);
  page = (page + 1u) % DISPLAY_PAGE_COUNT;
}
