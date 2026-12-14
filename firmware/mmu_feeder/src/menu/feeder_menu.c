#include <stddef.h>

#include "feeder_menu.h"

static const struct {
  const char *label;
  feeder_state_t operation;
} operations[] = {
    {"Load filament", FEEDER_LOAD_FILAMENT},
    {"Unload filament", FEEDER_UNLOAD_FILAMENT},
};

#define OPERATION_COUNT (sizeof(operations) / sizeof(operations[0]))

uint16_t feeder_menu_count(const feeder_menu_t *menu) {
  return OPERATION_COUNT + menu->action_count;
}

const char *feeder_menu_label(const feeder_menu_t *menu, uint16_t entry) {
  if (entry >= feeder_menu_count(menu)) {
    return NULL;
  }
  if (entry < OPERATION_COUNT) {
    return operations[entry].label;
  }
  return menu->actions[entry - OPERATION_COUNT].label;
}

bool feeder_menu_enabled(const feeder_menu_t *menu, uint16_t entry) {
  if (entry >= feeder_menu_count(menu) ||
      menu->channel >= FEEDER_CHANNEL_COUNT || feeder_locked(menu->controller)) {
    return false;
  }
  if (entry < OPERATION_COUNT) {
    return feeder_can_start(menu->controller, menu->channel,
                            operations[entry].operation);
  }

  const feeder_menu_action_t *action = &menu->actions[entry - OPERATION_COUNT];
  feeder_state_t state = menu->controller->channels[menu->channel];
  return action->run != NULL &&
         (action->allowed_states & FEEDER_MENU_STATE(state)) != 0u;
}

bool feeder_menu_select_channel(feeder_menu_t *menu, uint8_t channel) {
  if (channel >= FEEDER_CHANNEL_COUNT || feeder_locked(menu->controller)) {
    return false;
  }
  menu->channel = channel;
  return true;
}

bool feeder_menu_move(feeder_menu_t *menu, bool forward) {
  if (feeder_locked(menu->controller)) {
    return false;
  }
  if (forward) {
    ++menu->selection;
    if (menu->selection == feeder_menu_count(menu)) {
      menu->selection = 0;
    }
  } else if (menu->selection == 0) {
    menu->selection = feeder_menu_count(menu) - 1u;
  } else {
    --menu->selection;
  }
  return true;
}

bool feeder_menu_activate(feeder_menu_t *menu) {
  uint16_t entry = menu->selection;
  if (!feeder_menu_enabled(menu, entry)) {
    return false;
  }
  if (entry < OPERATION_COUNT) {
    return feeder_start(menu->controller, menu->channel,
                        operations[entry].operation);
  }
  const feeder_menu_action_t *action = &menu->actions[entry - OPERATION_COUNT];
  action->run(action->context);
  return true;
}
