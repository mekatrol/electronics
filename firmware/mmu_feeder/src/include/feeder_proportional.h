/* The feedback service converts fresh magnetic Hall sensor readings from
 * the ADS1015 analog-to-digital converter into stepper pulse rates. It
 * supports proportional–integral–derivative (PID) control for each active
 * feeder. The panel owns motion and publishes the active STEP rate.
 */
#ifndef FEEDER_PROPORTIONAL_H
#define FEEDER_PROPORTIONAL_H

#include "ads1015.h"
#include "feeder_state.h"

/* These trial parameters apply to every channel. The Hall signal is the
 * voltage from a magnetic sensor measuring the spring shuttle's position.
 */
enum {
  FEEDER_P_SETPOINT_COUNTS = FEEDER_SENSOR_DEFAULT_MID, /* Initial target in signed ADC counts. */
  FEEDER_PID_REFERENCE_SPAN = 215, /* Normalized units per half-travel, from the original 800 − 585 count trial. */
  FEEDER_P_GAIN_SCALE = 100,           /* Gain is stored in hundredths of pulses/s per position unit. */
  FEEDER_P_GAIN = 25,                  /* Small initial trial gain of 0.25 pulses/s per position unit. */
  FEEDER_P_LIMIT_PPS = 100,            /* Symmetric baseline P request limit. */
  FEEDER_PID_DEADBAND_COUNTS = 20, /* Half-width in normalized position units, zero for no band. */
  FEEDER_P_FAST_FEED_LIMIT_PPS = 2000, /* Symmetric request limit for active feedback. */
  FEEDER_PID_BASE_CAP_PPS = FEEDER_P_FAST_FEED_LIMIT_PPS, /* Entry and recovery cap for both directions in pulses/s. */
  FEEDER_P_FEED_CAP_INACTIVE = 0,      /* Restore shadow gain while the Sensor servo is inactive. */
  FEEDER_P_MAX_AGE_MS = 250,            /* Feedback cutoff above the measured 169 ms scan interval. */
  FEEDER_PID_DEFAULT_KI = 0,           /* Hundredths of pulses/s per normalized position unit-second. TODO: verify on hardware before enabling. */
  FEEDER_PID_DEFAULT_KD = 0,           /* Hundredths of pulses/s per normalized position unit/s. TODO: verify on hardware before enabling. */
};

typedef enum {
  FEEDER_P_VALID,       /* Current feedback is available. */
  FEEDER_P_WAITING,     /* No conversion has completed yet. */
  FEEDER_P_ADC_ERROR,   /* The most recent ADC transaction failed. */
  FEEDER_P_STALE,       /* The last good result exceeded the age limit. */
  FEEDER_P_BOARD_FAULT, /* The board fault latch overrides ADC health. */
} feeder_p_fault_t;

typedef struct {
  ads1015_sample_t sample; /* Latest successful result and age at the control pass, even on fault. */
  int16_t target_counts; /* Calibrated setpoint in signed raw ADC counts. */
  int16_t error_counts;    /* Raw setpoint minus reading before deadband, or zero while invalid. */
  uint16_t gain;           /* Kp in hundredths per normalized unit when active, or per raw ADC count in shadow. */
  int16_t requested_pps;   /* Signed controller request before the panel cap and travel guards, or zero while invalid. */
  int16_t applied_pps;     /* Signed Timer 0 stream rate, or zero while idle. */
  feeder_p_fault_t fault;  /* Validity decision associated with these values. */
} feeder_p_snapshot_t;

/* Call immediately after each ADC service pass, including passes without a
 * conversion so stale data and faults can clear the request independently. The caller
 * supplies current per-feeder calibration from the shared settings.
 */
void feeder_proportional_service(const feeder_controller_t *controller);

/* Points may be saved in any order. Powered control requires a midpoint
 * strictly between the numerical endpoints. */
bool feeder_proportional_calibrated(const feeder_sensor_settings_t *sensor);

/* Test inclusive travel limits for a rate expressed in physical feed
 * (positive) or retract (negative) pulses/s. */
bool feeder_proportional_at_limit(const feeder_sensor_settings_t *sensor, int16_t counts, int16_t rate);

/* Set the indexed feeder's bidirectional trial gain and select the local deadband
 * for the next fresh conversion.
 * The panel owns the cap and enforces it independently of this gain.
 * Changing the cap clears PID history. Pass FEEDER_P_FEED_CAP_INACTIVE
 * after releasing the servo to clear history and resume shadow P. */
void feeder_proportional_set_feed_cap(uint8_t index, uint16_t cap_pps);

/* Configure the indexed feeder’s PID terms in hundredths, using the units of
 * FEEDER_PID_DEFAULT_KI and FEEDER_PID_DEFAULT_KD. Applies on the next
 * conversion and clears history when either gain changes. */
void feeder_proportional_set_pid_gains(uint8_t index, uint16_t ki, uint16_t kd);

/* Publish the local executor's rate or zero after release, in STEP pulses/s.
 * The caller supplies a zero-based feeder index below FEEDER_CHANNEL_COUNT.
 */
void feeder_proportional_set_applied(uint8_t index, int16_t rate);

/* The caller supplies a zero-based feeder index below FEEDER_CHANNEL_COUNT.
 * The returned storage belongs to the controller and changes on its next pass.
 */
const feeder_p_snapshot_t *feeder_proportional_snapshot(uint8_t index);

#endif
