/* The proportional service converts fresh magnetic Hall sensor readings from
 * the ADS1015 analog-to-digital converter into stepper pulse rates. The panel
 * publishes the active local STEP rate. The panel and USB diagnostics read
 * the controller's foreground-owned state.
 */
#ifndef FEEDER_PROPORTIONAL_H
#define FEEDER_PROPORTIONAL_H

#include "ads1015.h"

/* These trial parameters apply to every channel. The Hall signal is the
 * voltage from a magnetic sensor measuring the spring shuttle's position.
 */
enum {
  FEEDER_P_SETPOINT_COUNTS = 800,      /* Initial target in signed ADC counts. */
  FEEDER_P_GAIN_SCALE = 100,           /* Gain is stored in hundredths of pulses/s per count. */
  FEEDER_P_GAIN = 25,                  /* Small initial trial gain of 0.25 pulses/s per count. */
  FEEDER_P_LIMIT_PPS = 100,            /* Symmetric baseline P request limit. */
  FEEDER_P_FEEDER_2 = 1,               /* Zero-based Feeder 2, the only powered P channel. */
  FEEDER_P_FEEDER_2_DEADBAND_COUNTS = 20, /* Half-width in Hall counts, with zero restoring the original response. */
  FEEDER_P_FAST_FEED_LIMIT_PPS = 2000, /* Symmetric request limit for Feeder 2 trials. */
  FEEDER_P_FEEDER_2_BASE_CAP_PPS = FEEDER_P_FAST_FEED_LIMIT_PPS, /* Entry and recovery cap for both directions in pulses/s. */
  FEEDER_P_FEED_CAP_INACTIVE = 0,      /* Restore shadow gain while the Sensor servo is inactive. */
  FEEDER_P_FEEDER_2_TRIAL_COUNTS = 585, /* Reference count for reaching the selected trial cap. */
  FEEDER_P_MAX_AGE_MS = 250,            /* Feedback cutoff above the measured 169 ms scan interval. */
  FEEDER_P_UNUSED_GAIN = 0,             /* Ki and Kd are zero in the proportional stage. */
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
  int16_t error_counts;    /* Raw setpoint minus reading before deadband, or zero while invalid. */
  uint16_t gain;           /* Kp in hundredths used for this sample. */
  int16_t requested_pps;   /* Signed, limited P request, or zero while invalid. */
  int16_t applied_pps;     /* Signed Timer 0 stream rate, or zero while idle. */
  feeder_p_fault_t fault;  /* Validity decision associated with these values. */
} feeder_p_snapshot_t;

/* Call immediately after each ADC service pass, including passes without a
 * conversion so stale data and faults can clear the request independently.
 */
void feeder_proportional_service(void);

/* Set Feeder 2's bidirectional trial gain and select the local deadband
 * for the next fresh conversion.
 * The panel owns the cap and enforces it independently of this gain.
 * Pass FEEDER_P_FEED_CAP_INACTIVE after releasing the servo. */
void feeder_proportional_set_feed_cap(uint16_t cap_pps);

/* Publish the local executor's rate or zero after release, in STEP pulses/s.
 * The caller supplies a zero-based feeder index below FEEDER_CHANNEL_COUNT.
 */
void feeder_proportional_set_applied(uint8_t index, int16_t rate);

/* The caller supplies a zero-based feeder index below FEEDER_CHANNEL_COUNT.
 * The returned storage belongs to the controller and changes on its next pass.
 */
const feeder_p_snapshot_t *feeder_proportional_snapshot(uint8_t index);

#endif
