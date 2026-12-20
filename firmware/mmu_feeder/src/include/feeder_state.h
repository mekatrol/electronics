/* In-memory state for the five zero-indexed feeder channels and the
 * stepper and panel preferences. Start and finish update operation
 * bookkeeping. The caller is responsible for actual mechanics and safe output
 * transitions.
 */

#ifndef FEEDER_STATE_H
#define FEEDER_STATE_H

#include "feeder_filament.h"
#include <stdbool.h>
#include <stdint.h>

#define FEEDER_CHANNEL_COUNT 5u

typedef enum {
  FEEDER_IDLE = 0,
  FEEDER_LOAD_FILAMENT,
  FEEDER_UNLOAD_FILAMENT,
  FEEDER_RETRACT,
  FEEDER_FEED,
  FEEDER_STATE_COUNT
} feeder_state_t;

/* Backlight choices are saved as settings bytes and mapped to RGB values by
 * the panel.
 */
typedef enum {
  FEEDER_BACKLIGHT_WHITE,
  FEEDER_BACKLIGHT_RED,
  FEEDER_BACKLIGHT_GREEN,
  FEEDER_BACKLIGHT_BLUE,
  FEEDER_BACKLIGHT_YELLOW,
  FEEDER_BACKLIGHT_CYAN,
  FEEDER_BACKLIGHT_MAGENTA,
  FEEDER_BACKLIGHT_COUNT
} feeder_backlight_t;

/* Brightness is stored as percent of the NeoPixel component range. */
enum {
  FEEDER_BRIGHTNESS_MIN = 5u,      /* Keep the LCD illuminated at minimum. */
  FEEDER_BRIGHTNESS_MAX = 100u,    /* Full component intensity. */
  FEEDER_BRIGHTNESS_STEP = 5u,     /* Percentage points per encoder detent. */
  FEEDER_BRIGHTNESS_DEFAULT = 25u, /* Rounds to the original 64/255 intensity. */
};

/* Store current in 1/32 fractions of the driver's reference limit and
 * jog length in groups of 100 STEP rising edges. Full scale uses the
 * carrier's hardware reference voltage and sense resistors.
 */
enum {
  FEEDER_CURRENT_MIN = 0u,                     /* Zero keeps the driver disabled. */
  FEEDER_CURRENT_HARDWARE_MIN = 1u,            /* Smallest nonzero TMC2209 scale. */
  FEEDER_CURRENT_DIVISOR = 32u,                /* Number of TMC2209 current scale levels. */
  FEEDER_CURRENT_MAX = FEEDER_CURRENT_DIVISOR, /* Full hardware reference. */
  FEEDER_CURRENT_DEFAULT = 16u,                /* Startup and SD reset scale from the shaft stall check. */
  FEEDER_JOG_PULSES_PER_UNIT = 100u,           /* Storage unit and fine encoder increment. */
  FEEDER_JOG_MIN = 1u,                         /* Start at the shortest bench jog. */
  FEEDER_IDLE_MIN_SECONDS = 1u, /* Keep automatic release enabled at every setting. */
  FEEDER_IDLE_MAX_SECONDS = 120u, /* Bound the hold to two minutes. */
  FEEDER_IDLE_DEFAULT_SECONDS = 20u, /* Startup, reset and older SD records. */
  FEEDER_JOG_COARSE_UNIT = 10u, /* At 1000 pulses, switch to 1000-pulse increments. */
  FEEDER_JOG_MAX = 300u, /* Bound a jog to 30,000 STEP pulses. */
  FEEDER_FEED_RATE_UNIT_PPS = 100u, /* STEP pulses/s per encoder detent and storage unit. */
  FEEDER_FEED_RATE_MIN = 1u, /* 100 STEP pulses/s for slow bench motion. */
  FEEDER_FEED_RATE_DEFAULT = 2u, /* Preserve the initial 200 STEP pulses/s. */
  FEEDER_FEED_RATE_MAX = 20u, /* 2000 STEP pulses/s, the Timer 0 speed ceiling. */
};

typedef struct {
  uint8_t current; /* Committed run and hold scale, in 1/32 units. */
  uint16_t jog;     /* Committed jog length, in groups of 100 STEP pulses. */
  uint8_t idle_seconds; /* Rest time before automatic release, in whole seconds. */
  uint8_t feed_rate; /* Starting rate in units of FEEDER_FEED_RATE_UNIT_PPS. */
} feeder_stepper_settings_t;

/* Signed 12-bit ADS1015 counts and the original bench fixture defaults. */
enum {
  FEEDER_ADC_MIN_COUNTS = -2048, /* Most negative signed converter code. */
  FEEDER_ADC_MAX_COUNTS = 2047, /* Most positive signed converter code. */
  FEEDER_SENSOR_DEFAULT_LOW = 578, /* Original lower travel guard. */
  FEEDER_SENSOR_DEFAULT_MID = 800, /* Original deflection setpoint. */
  FEEDER_SENSOR_DEFAULT_HIGH = 950, /* Original upper travel guard. */
};

typedef struct {
  int16_t low; /* Lowest ADC count used as the lower travel guard. */
  int16_t midpoint; /* ADC count requested at the desired shuttle deflection. */
  int16_t high; /* Highest ADC count used as the upper travel guard. */
  bool reversed; /* True when counts fall toward the feed end of shuttle travel. */
} feeder_sensor_settings_t;

/* Stall Detect compares the TMC2209's raw load reading with a saved
 * threshold. Smaller readings indicate a more heavily loaded motor.
 */
enum {
  FEEDER_STALL_OFF = 0u, /* Readout only. Distinct from a raw threshold of zero. */
  FEEDER_STALL_FIRST = 1u, /* First enabled setting, representing raw zero. */
  FEEDER_STALL_RAW_STEP = 2u, /* One setting increment represents two raw counts. */
  FEEDER_STALL_MAX = 256u, /* Last enabled setting, representing raw 510. */
  FEEDER_STALL_DEFAULT = 11u, /* Original diagnostic default, representing raw 20. */
};

typedef enum {
  FEEDER_STALL_RETRACT, /* Motor retracts filament, using the board's retract DIR. */
  FEEDER_STALL_FEED, /* Motor advances filament, using the board's feed DIR. */
  FEEDER_STALL_DIRECTIONS, /* Number of threshold settings per feeder. */
} feeder_stall_direction_t;

/* Keep each channel's operation and filament metadata alongside the shared
 * panel preference.
 */
typedef struct {
  /* Current operation state for each zero-based feeder channel. The
   * controller uses these states to arbitrate new operations.
   */
  feeder_state_t channels[FEEDER_CHANNEL_COUNT];
  /* Reported presence and spool metadata per channel, using the same
   * indices as channels.
   */
  feeder_filament_t filament[FEEDER_CHANNEL_COUNT];
  /* Saved motor preferences, indexed by the same feeder as filament. */
  feeder_stepper_settings_t stepper[FEEDER_CHANNEL_COUNT];
  /* Saved Hall calibration indexed by feeder, in numeric ADC order. */
  feeder_sensor_settings_t sensor[FEEDER_CHANNEL_COUNT];
  /* Saved Stall Detect thresholds by feeder and direction, in menu units
   * (zero for Off, otherwise one plus half the raw load count).
   */
  uint16_t stall_threshold[FEEDER_CHANNEL_COUNT][FEEDER_STALL_DIRECTIONS];
  /* Committed panel backlight color used when no edit preview is active. */
  feeder_backlight_t backlight;
  /* Committed backlight intensity in percent, shared by all color choices. */
  uint8_t brightness;
  /* Committed display time for new status messages, in whole seconds. */
  uint8_t status_seconds;
} feeder_controller_t;

/* Initialize with {0}. Call from one service context, outside interrupts. */
bool feeder_locked(const feeder_controller_t *controller);
bool feeder_can_start(const feeder_controller_t *controller, uint8_t channel, feeder_state_t operation);
bool feeder_start(feeder_controller_t *controller, uint8_t channel, feeder_state_t operation);

/* Call once the active operation has ended and its outputs are safe. */
bool feeder_finish(feeder_controller_t *controller, uint8_t channel);

/* Report confirmed presence and any known spool metadata. */
bool feeder_report_filament(feeder_controller_t *controller, uint8_t channel, feeder_filament_t filament);

#endif
