/* A controller-backed menu with built-in actions followed by optional
 * caller-supplied actions. State masks use one bit per operation state. Keep
 * the action array and its callback contexts alive while the menu can use
 * them.
 */

#ifndef FEEDER_MENU_H
#define FEEDER_MENU_H

#include "feeder_state.h"

#define FEEDER_MENU_STATE(state) (1u << (state))
#define FEEDER_MENU_ALL_STATES ((1u << FEEDER_STATE_COUNT) - 1u)

typedef struct {
  const char *label;
  unsigned allowed_states;
  void (*run)(void *context);
  void *context;
} feeder_menu_action_t;

typedef struct {
  feeder_controller_t *controller;
  const feeder_menu_action_t *actions;
  uint8_t action_count;
  uint8_t channel;
  uint16_t selection;
} feeder_menu_t;

/* Initialize with channel and selection zero. Actions may be empty. */
uint16_t feeder_menu_count(const feeder_menu_t *menu);
const char *feeder_menu_label(const feeder_menu_t *menu, uint16_t entry);
bool feeder_menu_enabled(const feeder_menu_t *menu, uint16_t entry);
bool feeder_menu_select_channel(feeder_menu_t *menu, uint8_t channel);
bool feeder_menu_move(feeder_menu_t *menu, bool forward);
bool feeder_menu_activate(feeder_menu_t *menu);

#endif
