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

void feeder_panel_display(void) {
  char line[FEEDER_HOME_COLUMNS + 1u];
  const char *text = line;
  if (page == DISPLAY_PAGE_COUNT - 1u) {
    text = feeder_settings_status();
  } else {
    feeder_ui_line(&ui, page, line);
  }
  display_module_write_text_page(page, text, page == 0u);
  page = (page + 1u) % DISPLAY_PAGE_COUNT;
  display_module_run_feedback_tasks();
}
