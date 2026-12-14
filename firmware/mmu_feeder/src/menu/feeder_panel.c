#include "ads1015.h"
#include "board_pins.h"
#include "display.h"
#include "encoder.h"
#include "feeder_panel.h"
#include "feeder_settings.h"
#include "feeder_ui.h"
#include "gpio.h"

static encoder_t encoder;
static feeder_ui_t ui;
static uint8_t page;

enum { BACKLIGHT_LEVEL = 64u };
static const uint8_t backlight_rgb[FEEDER_BACKLIGHT_COUNT][3] = {
    [FEEDER_BACKLIGHT_WHITE] = {BACKLIGHT_LEVEL, BACKLIGHT_LEVEL, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_RED] = {BACKLIGHT_LEVEL, 0u, 0u},
    [FEEDER_BACKLIGHT_GREEN] = {0u, BACKLIGHT_LEVEL, 0u},
    [FEEDER_BACKLIGHT_BLUE] = {0u, 0u, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_YELLOW] = {BACKLIGHT_LEVEL, BACKLIGHT_LEVEL, 0u},
    [FEEDER_BACKLIGHT_CYAN] = {0u, BACKLIGHT_LEVEL, BACKLIGHT_LEVEL},
    [FEEDER_BACKLIGHT_MAGENTA] = {BACKLIGHT_LEVEL, 0u, BACKLIGHT_LEVEL},
};

static uint8_t encoder_pins(void) {
  return (gpio_read(BOARD_DISPLAY_ENCODER_A_PIN) << 1u) |
         gpio_read(BOARD_DISPLAY_ENCODER_B_PIN);
}

void feeder_panel_initialize(feeder_controller_t *controller) {
  /* TODO: verify on hardware the detent sequence and active-low button. */
  gpio_configure_input(BOARD_DISPLAY_ENCODER_A_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_B_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_BUTTON_PIN, true);
  encoder.previous = encoder_pins();
  encoder.pressed = !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN);
  ui.controller = controller;
  feeder_settings_defaults(controller);
}

void feeder_panel_input(void) {
  bool click;
  int8_t direction = encoder_sample(&encoder, encoder_pins(),
      !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN), &click);
  if (direction != 0) {
    feeder_ui_move(&ui, direction > 0);
  }
  if (click && !feeder_settings_loading()) {
    switch (feeder_ui_press(&ui)) {
      case FEEDER_UI_SAVE:
        feeder_settings_changed();
        break;
      case FEEDER_UI_INITIALIZE_SD:
        feeder_settings_initialize_card();
        break;
      case FEEDER_UI_NO_CHANGE:
        break;
    }
    page = 0u;
  }
}

static const char *adc_line(char *line) {
  int16_t counts;
  switch (ads1015_feeder_sample(ui.channel, &counts)) {
    case ADS1015_WAITING:
      return "ADC: waiting";
    case ADS1015_ERROR:
      return "Sensor unavailable";
    case ADS1015_READY:
      break;
  }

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
  const uint8_t *rgb = backlight_rgb[feeder_ui_backlight(&ui)];
  display_module_set_backlight(rgb[0], rgb[1], rgb[2]);

  char line[FEEDER_HOME_COLUMNS + 1u];
  const char *text = line;
  bool inverted = false;
  if (page == DISPLAY_PAGE_COUNT - 1u) {
    text = feeder_settings_status();
  } else if (page == 2u && ui.screen == FEEDER_UI_SENSOR) {
    text = adc_line(line);
  } else {
    inverted = feeder_ui_line(&ui, page, line);
  }
  display_module_write_text_page(page, text, inverted);
  page = (page + 1u) % DISPLAY_PAGE_COUNT;
}
