/* This reusable menu combines built-in load and unload operations with
 * actions supplied by a caller. The controller decides which operations are
 * allowed. The menu handles selection, labels and action dispatch.
 */

#include <stddef.h>

#include "feeder_menu.h"

/* Keep each visible built-in label together with the matching operation
 * enum.
 */
static const struct {
  /* Static, null-terminated caption displayed for this built-in action. */
  const char *label;
  /* Controller operation requested for the selected channel when this
   * entry is activated.
   */
  feeder_state_t operation;
} operations[] = {
    {"Load filament", FEEDER_LOAD_FILAMENT},
    {"Unload filament", FEEDER_UNLOAD_FILAMENT},
};

#define OPERATION_COUNT (sizeof(operations) / sizeof(operations[0]))

/* The caller-supplied entries follow the built-in operations in the same
 * index space.
 */
uint16_t feeder_menu_count(const feeder_menu_t *menu) {
  return OPERATION_COUNT + menu->action_count;
}

const char *feeder_menu_label(const feeder_menu_t *menu, uint16_t entry) {
  /* Return a null label for an invalid index. Translate indices for the
   * extension entries by subtracting the built-in count.
   */
  if (entry >= feeder_menu_count(menu)) {
    return NULL;
  }
  if (entry < OPERATION_COUNT) {
    return operations[entry].label;
  }
  return menu->actions[entry - OPERATION_COUNT].label;
}

bool feeder_menu_enabled(const feeder_menu_t *menu, uint16_t entry) {
  /* Reject invalid entries or channels and suppress actions while an
   * exclusive job holds the feeder lock.
   */
  if (entry >= feeder_menu_count(menu) ||
      menu->channel >= FEEDER_CHANNEL_COUNT || feeder_locked(menu->controller)) {
    return false;
  }
  /* Ask the shared controller rules about built-in operations so menu
   * availability reflects operation arbitration.
   */
  if (entry < OPERATION_COUNT) {
    return feeder_can_start(menu->controller, menu->channel,
                            operations[entry].operation);
  }

  /* For extension actions, test the current state against the caller-
   * provided bit mask and require a callback.
   */
  const feeder_menu_action_t *action = &menu->actions[entry - OPERATION_COUNT];
  feeder_state_t state = menu->controller->channels[menu->channel];
  return action->run != NULL &&
         (action->allowed_states & FEEDER_MENU_STATE(state)) != 0u;
}

bool feeder_menu_select_channel(feeder_menu_t *menu, uint8_t channel) {
  /* Keep the previous selection if the channel is invalid or an exclusive
   * operation is active.
   */
  if (channel >= FEEDER_CHANNEL_COUNT || feeder_locked(menu->controller)) {
    return false;
  }
  menu->channel = channel;
  return true;
}

bool feeder_menu_move(feeder_menu_t *menu, bool forward) {
  /* Keep navigation stable while an exclusive operation is active.
   */
  if (feeder_locked(menu->controller)) {
    return false;
  }
  /* Wrap at either end so repeated turns can reach every entry.
   */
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
  /* Recheck permission at the time of activation, because channel state can
   * change after the menu is rendered.
   */
  if (!feeder_menu_enabled(menu, entry)) {
    return false;
  }
  /* Start the built-in operation through the controller or run the supplied
   * callback with its context.
   */
  if (entry < OPERATION_COUNT) {
    return feeder_start(menu->controller, menu->channel,
                        operations[entry].operation);
  }
  const feeder_menu_action_t *action = &menu->actions[entry - OPERATION_COUNT];
  action->run(action->context);
  return true;
}
