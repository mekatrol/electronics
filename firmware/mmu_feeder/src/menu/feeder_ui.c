#include "feeder_ui.h"

static const char *const options[] = {
    "Load", "Unload", "Material type", "Material color", "Back",
};

enum { LOAD, UNLOAD, MATERIAL, COLOR, BACK };

static uint8_t move(uint8_t value, uint8_t first, uint8_t last, bool forward) {
  if (forward) {
    return value == last ? first : value + 1u;
  }
  return value == first ? last : value - 1u;
}

void feeder_ui_move(feeder_ui_t *ui, bool forward) {
  switch (ui->screen) {
    case FEEDER_UI_HOME:
      ui->channel = move(ui->channel, 0, FEEDER_CHANNEL_COUNT - 1u, forward);
      break;
    case FEEDER_UI_MENU:
      ui->option = move(ui->option, LOAD, BACK, forward);
      break;
    case FEEDER_UI_MATERIAL:
      ui->value = move(ui->value, FEEDER_MATERIAL_PLA,
                       FEEDER_MATERIAL_COUNT - 1u, forward);
      break;
    case FEEDER_UI_COLOR:
      ui->value = move(ui->value, FEEDER_COLOR_BLACK,
                       FEEDER_COLOR_COUNT - 1u, forward);
      break;
  }
}

/* Load and unload record manual filament status during board bring-up. */
bool feeder_ui_press(feeder_ui_t *ui) {
  feeder_filament_t *filament = &ui->controller->filament[ui->channel];
  switch (ui->screen) {
    case FEEDER_UI_HOME:
      ui->option = LOAD;
      ui->screen = FEEDER_UI_MENU;
      return false;
    case FEEDER_UI_MATERIAL:
      filament->material = (feeder_material_t)ui->value;
      ui->screen = FEEDER_UI_MENU;
      return true;
    case FEEDER_UI_COLOR:
      filament->color = (feeder_color_t)ui->value;
      ui->screen = FEEDER_UI_MENU;
      return true;
    case FEEDER_UI_MENU:
      break;
  }

  switch (ui->option) {
    case LOAD:
    case UNLOAD:
      filament->presence = ui->option == LOAD ? FEEDER_FILAMENT_LOADED
                                             : FEEDER_FILAMENT_UNLOADED;
      ui->screen = FEEDER_UI_HOME;
      return true;
    case MATERIAL:
      ui->value = filament->material ? filament->material : FEEDER_MATERIAL_PLA;
      ui->screen = FEEDER_UI_MATERIAL;
      break;
    case COLOR:
      ui->value = filament->color ? filament->color : FEEDER_COLOR_BLACK;
      ui->screen = FEEDER_UI_COLOR;
      break;
    case BACK:
      ui->screen = FEEDER_UI_HOME;
      break;
  }
  return false;
}

void feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                    char line[FEEDER_HOME_COLUMNS + 1u]) {
  if (ui->screen == FEEDER_UI_HOME) {
    feeder_home_line(ui->controller, page, line);
    if (page == ui->channel + 1u) {
      line[1] = '<';
    }
    return;
  }

  line[0] = '\0';
  if (page == 0u) {
    const char title[] = "Feeder ";
    for (uint8_t i = 0; i < sizeof(title) - 1u; ++i) {
      line[i] = title[i];
    }
    line[sizeof(title) - 1u] = (char)('1' + ui->channel);
    line[sizeof(title)] = '\0';
    return;
  }

  const char *label;
  bool selected = false;
  if (ui->screen == FEEDER_UI_MENU && page <= BACK + 1u) {
    label = options[page - 1u];
    selected = page == ui->option + 1u;
  } else if (ui->screen != FEEDER_UI_MENU && page == 1u) {
    label = options[ui->option];
  } else if (ui->screen != FEEDER_UI_MENU && page == 2u) {
    label = ui->screen == FEEDER_UI_MATERIAL
                ? feeder_material_label((feeder_material_t)ui->value)
                : feeder_color_label((feeder_color_t)ui->value);
    selected = true;
  } else if (ui->screen != FEEDER_UI_MENU && page == 4u) {
    label = "Press to save";
  } else {
    return;
  }

  uint8_t column = 0;
  line[column++] = selected ? '>' : ' ';
  while (*label != '\0' && column < FEEDER_HOME_COLUMNS) {
    line[column++] = *label++;
  }
  line[column] = '\0';
}
