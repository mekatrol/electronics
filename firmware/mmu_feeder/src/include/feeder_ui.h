#ifndef FEEDER_UI_H
#define FEEDER_UI_H

#include "feeder_home.h"

typedef enum {
  FEEDER_UI_HOME,
  FEEDER_UI_MENU,
  FEEDER_UI_MATERIAL,
  FEEDER_UI_COLOR,
  FEEDER_UI_SENSOR,
  FEEDER_UI_SETUP,
  FEEDER_UI_BACKLIGHT,
  FEEDER_UI_SD_CONFIRM
} feeder_screen_t;

typedef struct {
  feeder_controller_t *controller;
  feeder_screen_t screen;
  uint8_t channel;
  uint8_t option;
  uint8_t value;
} feeder_ui_t;

void feeder_ui_move(feeder_ui_t *ui, bool forward);
typedef enum {
  FEEDER_UI_NO_CHANGE,
  FEEDER_UI_SAVE,
  FEEDER_UI_INITIALIZE_SD
} feeder_ui_action_t;

feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui);
feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui);
/* Returns true when the rendered row should be inverted. */
bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
