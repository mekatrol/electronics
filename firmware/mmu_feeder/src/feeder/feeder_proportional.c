/* The onboard proportional (P) stage uses Hall counts from the ADS1015,
 * an external analog-to-digital converter scanned in feeder order. It
 * calculates a signed STEP rate for the panel's local feedback executor.
 * STEP pulses advance a driver, and DIR selects direction. The panel owns
 * motion authority and publishes the applied rate for display and USB.
 */
#include "feeder_proportional.h"

#include "feeder_state.h"
#include "hal.h"

static feeder_p_snapshot_t channels[FEEDER_CHANNEL_COUNT] = {
    [0 ... FEEDER_CHANNEL_COUNT - 1u] = {.fault = FEEDER_P_WAITING},
};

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
    int32_t rate = (int32_t)state->error_counts * FEEDER_P_GAIN / FEEDER_P_GAIN_SCALE;
    if (rate > FEEDER_P_LIMIT_PPS) {
      rate = FEEDER_P_LIMIT_PPS;
    } else if (rate < -FEEDER_P_LIMIT_PPS) {
      rate = -FEEDER_P_LIMIT_PPS;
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
