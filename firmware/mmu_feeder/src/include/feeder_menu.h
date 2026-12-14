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
  /* Caller-owned, null-terminated caption. Keep it valid while the menu
   * can display this action.
   */
  const char *label;
  /* Bit mask of permitted channel states. Form each bit with
   * FEEDER_MENU_STATE and combine allowed bits with OR.
   */
  unsigned allowed_states;
  /* Function to invoke on activation if the selected channel state permits
   * it. A null pointer disables the entry.
   */
  void (*run)(void *context);
  /* Caller-owned data passed unchanged to run. Keep it valid for any
   * invocation that uses it.
   */
  void *context;
} feeder_menu_action_t;

typedef struct {
  /* Caller-owned controller used to check permissions and start built-in
   * operations. Keep it valid during menu use.
   */
  feeder_controller_t *controller;
  /* Caller-owned array of extra actions appended to the built-in operation
   * entries. May be null when action_count is zero.
   */
  const feeder_menu_action_t *actions;
  /* Number of extra entries in actions. */
  uint8_t action_count;
  /* Zero-based feeder channel on which actions operate. */
  uint8_t channel;
  /* Zero-based highlighted entry in the combined built-in and extra action
   * list.
   */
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
