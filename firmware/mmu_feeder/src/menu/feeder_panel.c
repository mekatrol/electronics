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
#include "tmc2209_x.h"

static encoder_t encoder;
static feeder_ui_t ui;
static uint8_t page;

enum { BACKLIGHT_LEVEL = 64u };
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
}

/* Sample the commanded enable and timer activity for button interpretation
 * and rendering. The interrupt may complete a move between panel passes.
 */
static void sample_stepper_state(void) {
  ui.scope_running = stepper_continuous_scope_y_running();
  ui.x_calibrated = stepper_x_bench_calibrated();
  ui.x_enabled = stepper_x_bench_enabled();
  ui.x_running = stepper_x_bench_running();
}

/* Apply current before energizing X. This check only advances completed
 * UART datagrams, so the encoder still handles Stop or Back during setup.
 */
static void service_x_driver(void) {
  if (!ui.x_configuring) {
    return;
  }

  tmc2209_x_result_t const result = tmc2209_x_service();
  if (result == TMC2209_X_PENDING) {
    return;
  }

  /* Only a verified accepted-write count authorizes the explicit panel
   * enable. A canceled or failed transaction leaves ENABLE inactive.
   */
  ui.x_configuring = false;
  if (result == TMC2209_X_CONFIGURED) {
    ui.x_rejected = !stepper_x_bench_enable();
  } else {
    ui.x_uart_failed = result == TMC2209_X_FAILED;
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
      case FEEDER_UI_X_ENABLE:
        /* Keep ENABLE inactive while the TMC2209 accepts its current. */
        ui.x_configuring = true;
        tmc2209_x_configure();
        break;
      case FEEDER_UI_X_DISABLE:
        /* Release X and discard any unfinished configuration. */
        tmc2209_x_cancel();
        ui.x_configuring = false;
        stepper_x_bench_disable();
        break;
      case FEEDER_UI_X_MOVE:
        /* Queue the finite move and return to the encoder and LCD. */
        ui.x_rejected = !stepper_x_bench_move(ui.x_dir_high, ui.x_count);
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
  service_x_driver();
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
  /* Reserve the bottom display page for SD status. Substitute the live ADC
   * text for the sensor screen's reading row.
   */
  if (page == DISPLAY_PAGE_COUNT - 1u) {
    text = feeder_settings_status();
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
