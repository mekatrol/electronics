/* Front-panel navigation state independent of the LCD wiring. Turn updates
 * the current selection, press returns an action and line produces text plus
 * a selection-highlight flag. Initialize with a controller and all other
 * fields zero for the home screen.
 */

#ifndef FEEDER_UI_H
#define FEEDER_UI_H

#include "feeder_home.h"

/* Screen IDs determine how a turn or press is interpreted.
 */
typedef enum {
  FEEDER_UI_HOME,
  FEEDER_UI_MENU,
  FEEDER_UI_MATERIAL,
  FEEDER_UI_COLOR,
  FEEDER_UI_SENSOR,
  FEEDER_UI_SETUP,
  FEEDER_UI_BACKLIGHT,
  FEEDER_UI_SD_CONFIRM,
  FEEDER_UI_SCOPE_Y /* Signal-only Y test controls. */
} feeder_screen_t;

/* The channel can equal the channel count on the home screen to represent
 * Setup. Option and value depend on the current screen.
 */
typedef struct {
  /* Caller-owned controller shared with storage. Keep it valid while the
   * panel uses this view to read and commit settings.
   */
  feeder_controller_t *controller;
  /* Active screen. Determines how the encoder input and the selection
   * fields are interpreted.
   */
  feeder_screen_t screen;
  /* Zero-based channel selection. FEEDER_CHANNEL_COUNT selects Setup on
   * the home screen and is outside the channel arrays.
   */
  uint8_t channel;
  /* Zero-based highlighted entry in the active channel or Setup menu.
   * Retained when opening a submenu so the highlight can be restored.
   */
  uint8_t option;
  /* Pending editor choice. Holds a material, filament or backlight color,
   * a backlight cancel selection, an SD reset choice, or a Y scope action,
   * depending on screen.
   */
  uint8_t value;
  /* Selected electrical DIR level for the next continuous Y scope run. */
  bool scope_dir_high;
  /* Current continuous Y scope state, refreshed from the timer by the panel. */
  bool scope_running;
} feeder_ui_t;

void feeder_ui_move(feeder_ui_t *ui, bool forward);
/* A press can request persistence, reset, or a bench signal test. The panel dispatches the request
 * separately from rendering.
 */
typedef enum {
  FEEDER_UI_NO_CHANGE,
  FEEDER_UI_SAVE,
  FEEDER_UI_INITIALIZE_SD,
  FEEDER_UI_SCOPE_Y_LOW, /* Start Y STEP with DIR low and ENABLE inactive. */
  FEEDER_UI_SCOPE_Y_HIGH, /* Start Y STEP with DIR high and ENABLE inactive. */
  FEEDER_UI_SCOPE_STOP /* Cancel the active burst. */
} feeder_ui_action_t;

feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui);
feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui);
/* Returns true when the rendered row should be inverted. */
bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
