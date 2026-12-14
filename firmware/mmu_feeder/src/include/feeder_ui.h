#ifndef FEEDER_UI_H
#define FEEDER_UI_H

#include "feeder_home.h"

typedef enum {
  FEEDER_UI_HOME,
  FEEDER_UI_MENU,
  FEEDER_UI_MATERIAL,
  FEEDER_UI_COLOR
} feeder_screen_t;

typedef struct {
  feeder_controller_t *controller;
  feeder_screen_t screen;
  uint8_t channel;
  uint8_t option;
  uint8_t value;
} feeder_ui_t;

void feeder_ui_move(feeder_ui_t *ui, bool forward);
bool feeder_ui_press(feeder_ui_t *ui);
void feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                    char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
