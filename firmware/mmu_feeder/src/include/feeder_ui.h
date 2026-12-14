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
  FEEDER_UI_SCOPE_Y, /* Disabled-driver Y signal diagnostic. */
  FEEDER_UI_STEPPER, /* Powered bench controls for the selected feeder. */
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
  /* Electrical DIR level for the next Y diagnostic. */
  bool scope_dir_high;
  /* True while Timer 0 owns the continuous Y diagnostic waveform. */
  bool scope_running;
  /* Preview of the selected motor parameter, in current or jog units. */
  uint8_t stepper_preview;
  /* True when rotation adjusts the preview instead of changing rows. */
  bool stepper_editing;
  /* True when the selected socket has an approved driver configuration. */
  bool stepper_supported;
  /* Commanded ENABLE state, sampled by the panel before use. */
  bool stepper_enabled;
  /* True until the driver UART configuration attempt terminates. */
  bool stepper_configuring;
  /* Set when driver configuration cannot be confirmed over UART. */
  bool stepper_uart_failed;
  /* True while the selected socket is emitting a finite jog. */
  bool stepper_running;
  /* Latches a rejected request until the next click. */
  bool stepper_rejected;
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
  FEEDER_UI_STEPPER_ENABLE, /* Verify current before engaging the driver. */
  FEEDER_UI_STEPPER_DISABLE, /* Cancel a jog or pending enable and release. */
  FEEDER_UI_STEPPER_JOG_LOW, /* Jog with electrical DIR low. */
  FEEDER_UI_STEPPER_JOG_HIGH, /* Jog with electrical DIR high. */
} feeder_ui_action_t;

feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui);
feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui);
/* Returns true when the rendered row should be inverted. */
bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]);

#endif
