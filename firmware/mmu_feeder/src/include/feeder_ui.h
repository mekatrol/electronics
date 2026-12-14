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
  FEEDER_UI_SCOPE_Y, /* Signal-only Y test controls. */
  FEEDER_UI_MOTOR_X /* Powered X bench controls. */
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
   * a backlight cancel selection, an SD reset choice, or a bench menu row,
   * depending on screen.
   */
  uint8_t value;
  /* Selected electrical DIR level for the next continuous Y scope run. */
  bool scope_dir_high;
  /* Current continuous Y scope state, refreshed from the timer by the panel. */
  bool scope_running;
  /* X move units, one through nine, each a turn or 100 STEP pulses. */
  uint8_t x_count;
  /* True while knob rotation changes the count rather than the menu row. */
  bool x_edit_count;
  /* Electrical X DIR level for the next move. */
  bool x_dir_high;
  /* Whether X count entries represent measured turns instead of pulse groups. */
  bool x_calibrated;
  /* Commanded X driver enable, refreshed from the stepper module. */
  bool x_enabled;
  /* True while the driver UART is applying and verifying current. */
  bool x_configuring;
  /* Set when the UART receives no valid confirmation. */
  bool x_uart_failed;
  /* Whether the timer is emitting steps for a panel X move. */
  bool x_running;
  /* Latches a rejected X operation until the next menu click. */
  bool x_rejected;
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
  FEEDER_UI_SCOPE_STOP, /* Cancel the active scope signal. */
  FEEDER_UI_X_ENABLE, /* Engage X without moving it. */
  FEEDER_UI_X_DISABLE, /* Cancel motion and release X. */
  FEEDER_UI_X_MOVE /* Move the requested turns or pulses with X enabled. */
} feeder_ui_action_t;

feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui);
feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui);
/* Returns true when the rendered row should be inverted. */
bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
