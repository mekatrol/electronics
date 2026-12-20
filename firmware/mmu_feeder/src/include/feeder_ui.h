/* Front-panel navigation state independent of the LCD wiring. Turn updates
 * the current selection, press returns an action and line produces text plus
 * a selection-highlight flag. Initialize with a controller and all other
 * fields zero for the home screen except for the default stall threshold.
 */

#ifndef FEEDER_UI_H
#define FEEDER_UI_H

#include "display.h"
#include "feeder_home.h"

/* Default bench threshold. The menu encoding reserves zero for Off, then
 * uses setting = (raw SG_RESULT / 2) + 1, so raw 20 is encoded as 11.
 */
enum { FEEDER_UI_STALL_THRESHOLD_DEFAULT = 11u };

/* Screen IDs determine how a turn or press is interpreted.
 */
typedef enum {
  FEEDER_UI_HOME,
  FEEDER_UI_MENU,
  FEEDER_UI_MATERIAL,
  FEEDER_UI_COLOR,
  FEEDER_UI_SENSOR, /* Unpowered live ADC view and calibration entry. */
  FEEDER_UI_CALIBRATION, /* Select one saved ADC point or toggle feedback direction. */
  FEEDER_UI_CAPTURE, /* Wait for the operator to position the shuttle and press. */
  FEEDER_UI_TEST_PID, /* Powered closed-loop test with live feedback diagnostics. */
  FEEDER_UI_SETUP,
  FEEDER_UI_BACKLIGHT,
  FEEDER_UI_STATUS_DURATION, /* Edit the dialog lifetime in whole seconds. */
  FEEDER_UI_BRIGHTNESS, /* Preview a panel intensity before saving. */
  FEEDER_UI_SD_CONFIRM,
  FEEDER_UI_STALL_TEST, /* Live load and press-to-stop for a powered motor. */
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
  /* True when Home previews the five icons. Starts false after reset and lives only in RAM. */
  bool emulate_icons;
  /* Pending editor choice. Holds a material, filament or backlight color,
   * a brightness percentage, a picker Back choice, an SD reset choice, or a bench menu row,
   * depending on screen.
   */
  uint8_t value;
  /* Latest signed raw ADC counts for this feeder, usable only when sensor_valid. */
  int16_t sensor_counts;
  /* True when the panel supplied a fresh, successful ADC conversion. */
  bool sensor_valid;
  /* Preview of the selected motor parameter, in its menu units. The SG
   * threshold uses the encoded setting described below.
   */
  uint16_t stepper_preview;
  /* True when rotation adjusts the preview instead of changing rows. */
  bool stepper_editing;
  /* True when the selected socket is mapped for TMC2209 UART setup. */
  bool stepper_supported;
  /* Commanded ENABLE state, sampled by the panel before use. */
  bool stepper_enabled;
  /* True until the driver UART configuration attempt terminates. */
  bool stepper_configuring;
  /* Set when driver configuration cannot be confirmed over UART. */
  bool stepper_uart_failed;
  /* True while the selected socket is emitting bench pulses. */
  bool stepper_running;
  /* Latches a rejected request until the next click. */
  bool stepper_rejected;
  /* Target stall test rate in STEP pulses/s. Reset on every entry. */
  uint16_t stall_speed;
  /* True once a CRC-checked load sample has arrived at the current speed. */
  bool stall_sample_valid;
  /* Most recent raw SG_RESULT value, valid while stall_sample_valid is true. */
  uint16_t stall_load;
  /* Lowest raw reading since the first valid sample at the current speed. */
  uint16_t stall_minimum;
  /* Bench threshold retained until reset. Zero means Off, and 1 through
   * 256 encode the even raw SG values 0 through 510.
   */
  uint16_t stall_threshold;
  /* True after a qualified sample reaches the configured stop threshold.
   * Retain it while stopped so the display can show the triggering load.
   */
  bool stall_tripped;
} feeder_ui_t;

void feeder_ui_move(feeder_ui_t *ui, bool forward);

/* Record a valid sample at the current speed and return true when the
 * caller must stop and disable the motor. The panel validates UART reads.
 */
bool feeder_ui_stall_sample(feeder_ui_t *ui, uint16_t load);
/* A press can request persistence, reset, or a bench motor action. The panel dispatches the request
 * separately from rendering.
 */
typedef enum {
  FEEDER_UI_NO_CHANGE,
  FEEDER_UI_SAVE,
  FEEDER_UI_INITIALIZE_SD,
  FEEDER_UI_STALL_START, /* Configure saved current and begin continuous rotation. */
  FEEDER_UI_STEPPER_ENABLE, /* Verify current before engaging the driver. */
  FEEDER_UI_STEPPER_DISABLE, /* Cancel a jog or pending enable and release. */
  FEEDER_UI_STEPPER_JOG_LOW, /* Jog with electrical DIR low. */
  FEEDER_UI_STEPPER_JOG_HIGH, /* Jog with electrical DIR high. */
} feeder_ui_action_t;

feeder_ui_action_t feeder_ui_press(feeder_ui_t *ui);
feeder_backlight_t feeder_ui_backlight(const feeder_ui_t *ui);
/* Return the live preview or committed intensity in percent. */
uint8_t feeder_ui_brightness(const feeder_ui_t *ui);
/* Format a row and report whether it is selected. The panel inverts titles
 * and draws horizontal rules around selected rows.
 */
bool feeder_ui_line(const feeder_ui_t *ui, uint8_t page,
                   char line[FEEDER_HOME_COLUMNS + 1u]);

/* Identify the navigation symbol for a visible row using the same scroll
 * offset as the text formatter.
 */
display_menu_arrow_t feeder_ui_arrow(const feeder_ui_t *ui, uint8_t page);

#endif
