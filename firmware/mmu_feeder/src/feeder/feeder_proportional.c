/* The onboard proportional (P) stage uses Hall counts from the ADS1015,
 * an external analog-to-digital converter scanned in feeder order. It
 * calculates a signed STEP rate for the panel's local feedback executor.
 * A magnet on the spring shuttle changes the Hall sensor voltage as the
 * shuttle moves. STEP pulses advance a motor driver and DIR selects
 * direction. The panel owns motion authority and releases ENABLE at zero
 * rate. It publishes the applied rate for display and USB.
 */
#include "feeder_proportional.h"

#include "feeder_state.h"
#include "hal.h"

static feeder_p_snapshot_t channels[FEEDER_CHANNEL_COUNT] = {
    [0 ... FEEDER_CHANNEL_COUNT - 1u] = {.gain = FEEDER_P_GAIN, .fault = FEEDER_P_WAITING},
};

static uint16_t servo_gain = FEEDER_P_GAIN; /* Feeder 2 bidirectional gain for the next conversion, in hundredths. */
static int16_t servo_deadband_counts; /* Feeder 2 half-width for the next conversion, zero while inactive. */

void feeder_proportional_set_feed_cap(uint16_t cap_pps) {
  /* Keep the original gain calibration against the raw error at 585
   * counts. Round up before integer division and retain the minimum gain
   * so a width comparison uses the same Kp at any given cap. */
  enum { TRIAL_ERROR = FEEDER_P_SETPOINT_COUNTS - FEEDER_P_FEEDER_2_TRIAL_COUNTS };
  uint16_t const gain_for_cap = (cap_pps * FEEDER_P_GAIN_SCALE + TRIAL_ERROR - 1u) / TRIAL_ERROR;
  servo_gain = gain_for_cap > FEEDER_P_GAIN ? gain_for_cap : FEEDER_P_GAIN;

  /* Select the deadband whenever the panel has configured a local servo
   * cap, even if that cap leaves Kp at its baseline value. A released
   * session goes back to the original diagnostic response. */
  servo_deadband_counts = cap_pps == FEEDER_P_FEED_CAP_INACTIVE ?
      0 : FEEDER_P_FEEDER_2_DEADBAND_COUNTS;
}

void feeder_proportional_service(void) {
  /* Use the board millisecond clock for every channel on this pass so
   * validity is independent of LCD refresh and USB availability. */
  uint32_t const now = hal_milliseconds();
  bool const board_fault = hal_fault_latched();
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    feeder_p_snapshot_t *const state = &channels[index];
    uint32_t const previous_sequence = state->sample.sequence;
    ads1015_status_t const status = ads1015_snapshot(index, now, &state->sample);

    /* Gate the result on board health, converter health and sample age.
     * Immediately clear the request even if no new conversion arrived. */
    if (board_fault) {
      state->fault = FEEDER_P_BOARD_FAULT;
    } else if (status == ADS1015_WAITING) {
      state->fault = FEEDER_P_WAITING;
    } else if (status == ADS1015_ERROR) {
      state->fault = FEEDER_P_ADC_ERROR;
    } else if (state->sample.age_ms > FEEDER_P_MAX_AGE_MS) {
      state->fault = FEEDER_P_STALE;
    } else {
      state->fault = FEEDER_P_VALID;
    }
    if (state->fault != FEEDER_P_VALID) {
      state->error_counts = 0;
      state->requested_pps = 0;
      state->applied_pps = 0;
      continue;
    }

    /* Sequence changes only on a successful read, including when the
     * counter wraps. Reusing a cached result must not trigger another update. */
    if (state->sample.sequence == previous_sequence) {
      continue;
    }

    /* P responds to the present error. Integral and derivative terms are
     * disabled, so no past error or elapsed time contributes to the command.
     * Widen the product before scaling. Division truncates toward zero. */
    state->error_counts = FEEDER_P_SETPOINT_COUNTS - state->sample.counts;

    /* Keep raw midpoint error in diagnostics. For Feeder 2, use only
     * the signed distance beyond the closest band edge for correction.
     * An inclusive band makes the request zero at both edges. */
    int32_t control_error = state->error_counts;
    if (index == FEEDER_P_FEEDER_2) {
      if (control_error > servo_deadband_counts) {
        control_error -= servo_deadband_counts;
      } else if (control_error < -servo_deadband_counts) {
        control_error += servo_deadband_counts;
      } else {
        control_error = 0;
      }
    }

    /* Apply the same gain and request limit to either sign on Feeder 2.
     * Read-only channels retain their baseline P settings. The panel
     * applies the selected rate cap and direction-specific travel guards. */
    bool const fast_servo = index == FEEDER_P_FEEDER_2 && servo_gain > FEEDER_P_GAIN;
    state->gain = fast_servo ? servo_gain : FEEDER_P_GAIN;
    int32_t const limit = fast_servo ? FEEDER_P_FAST_FEED_LIMIT_PPS : FEEDER_P_LIMIT_PPS;
    int32_t rate = control_error * state->gain / FEEDER_P_GAIN_SCALE;
    if (rate > limit) {
      rate = limit;
    } else if (rate < -limit) {
      rate = -limit;
    }
    state->requested_pps = (int16_t)rate;
  }
}

const feeder_p_snapshot_t *feeder_proportional_snapshot(uint8_t index) {
  /* Consumers run in the same cooperative foreground as the writer. */
  return &channels[index];
}

void feeder_proportional_set_applied(uint8_t index, int16_t rate) {
  /* Store the panel's reported rate only while feedback remains valid. */
  channels[index].applied_pps = channels[index].fault == FEEDER_P_VALID ? rate : 0;
}
