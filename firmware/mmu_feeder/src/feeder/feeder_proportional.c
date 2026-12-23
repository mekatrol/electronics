/* The onboard feedback service uses Hall counts from the ADS1015,
 * an external analog-to-digital converter scanned in feeder order. It
 * calculates a signed STEP rate for the panel's local feedback executor.
 * A magnet on the spring shuttle changes the Hall sensor voltage as the
 * shuttle moves. STEP pulses advance a motor driver and DIR selects
 * direction. The panel owns motion authority and releases ENABLE at zero
 * rate. It publishes the applied rate for display and USB. Shadow channels
 * use proportional (P) feedback on raw ADC counts. Active feeders scale
 * each side of the midpoint using its own calibrated span, then can integrate
 * sustained error (I) and damp fast motion with a derivative term (D).
 */
#include "feeder_proportional.h"

#include "feeder_state.h"
#include "hal.h"

static feeder_p_snapshot_t channels[FEEDER_CHANNEL_COUNT] = {
    [0 ... FEEDER_CHANNEL_COUNT - 1u] = {
        .target_counts = FEEDER_SENSOR_DEFAULT_MID, .gain = FEEDER_P_GAIN, .fault = FEEDER_P_WAITING,
    },
};

enum {
  MS_PER_SECOND = 1000, /* Convert ADC acquisition intervals from milliseconds to seconds. */
  PID_FRACTION_SCALE = 1000, /* Fixed-point position units per whole unit and slope units per whole unit/s. */
  PID_RATE_SCALE = FEEDER_P_GAIN_SCALE * PID_FRACTION_SCALE, /* Stored rate units per pulse/s. */
  PID_D_FILTER_MS = 250, /* First-order derivative filter time constant, on the order of one ADC scan. TODO: verify on hardware. */
};

/* Even an overtravel reading can differ from Mid by at most the full
 * signed ADC range. Keep the position numerator safe in 32-bit arithmetic
 * before dividing by a calibrated span as small as one raw count. */
_Static_assert((int64_t)(FEEDER_ADC_MAX_COUNTS - FEEDER_ADC_MIN_COUNTS) *
               FEEDER_PID_REFERENCE_SPAN * PID_FRACTION_SCALE <= INT32_MAX,
               "Normalized ADC position must fit a signed 32-bit integer");

typedef struct {
  int64_t integral; /* Integrated rate contribution in PID_RATE_SCALE units per pulse/s. */
  int64_t velocity; /* Filtered normalized measurement slope in thousandths of a unit/s. */
  uint32_t tick; /* Wrapping acquisition tick of the previous valid out-of-band sample. */
  int32_t position; /* Midpoint-relative normalized measurement in thousandths of a unit at that tick. */
  bool seeded; /* True while the active servo has a preceding sample for time-based terms. */
} pid_history_t;

typedef struct {
  pid_history_t history; /* Timing, slope and effort belonging to this feeder alone. */
  uint16_t gain; /* Kp in hundredths of pulses/s per normalized unit while active. */
  uint16_t cap_pps; /* Symmetric actuator limit in pulses/s, zero in shadow mode. */
  uint16_t ki; /* Hundredths of pulses/s per normalized unit-second. */
  uint16_t kd; /* Hundredths of pulses/s per normalized unit/s. */
} pid_channel_t;

/* Foreground-owned settings and history indexed in ADC/feeder order. */
static pid_channel_t controllers[FEEDER_CHANNEL_COUNT];

void feeder_proportional_set_feed_cap(uint8_t index, uint16_t cap_pps) {
  pid_channel_t *const control = &controllers[index];
  /* Keep the original gain at a given rate cap using the equivalent
   * normalized error at either endpoint before deadband. Round up so the
   * gain reaches the cap at full span if the deadband is disabled. */
  uint16_t const gain_for_cap =
      (cap_pps * FEEDER_P_GAIN_SCALE + FEEDER_PID_REFERENCE_SPAN - 1u) / FEEDER_PID_REFERENCE_SPAN;
  control->gain = gain_for_cap > FEEDER_P_GAIN ? gain_for_cap : FEEDER_P_GAIN;

  /* A new cap changes gain and available actuator effort. Clear stored
   * effort and slope so neither carries across configuration or release. */
  if (control->cap_pps != cap_pps) {
    control->history.seeded = false;
    control->cap_pps = cap_pps;
  }
}

void feeder_proportional_set_pid_gains(uint8_t index, uint16_t ki, uint16_t kd) {
  pid_channel_t *const control = &controllers[index];
  /* Discard history on a gain change because it was computed for the old
   * tuning. Reapplying the same gains does not disturb an active sample. */
  if (control->ki != ki || control->kd != kd) {
    control->history.seeded = false;
    control->ki = ki;
    control->kd = kd;
  }
}

bool feeder_proportional_calibrated(const feeder_sensor_settings_t *sensor) {
  /* Independent captures can temporarily cross the midpoint. Accept
   * either ADC slope, but require usable travel on each side. */
  return (sensor->low < sensor->midpoint && sensor->midpoint < sensor->high) ||
         (sensor->high < sensor->midpoint && sensor->midpoint < sensor->low);
}

bool feeder_proportional_at_limit(const feeder_sensor_settings_t *sensor, int16_t counts, int16_t rate) {
  /* Block outward motion at its physical endpoint, including readings
   * beyond it. An inward command remains available to recover travel. */
  feeder_sensor_settings_t const points = feeder_sensor_travel_points(*sensor);
  if (points.low > points.high) {
    return (rate > 0 && counts <= points.high) || (rate < 0 && counts >= points.low);
  }
  return (rate > 0 && counts >= points.high) || (rate < 0 && counts <= points.low);
}

static int32_t normalized_position(const feeder_sensor_settings_t *points, int32_t displacement) {
  /* Displacement is positive toward feed. Divide by the magnitude of
   * that side's ADC span so both endpoints have equal normalized travel.
   * Keep thousandths of a unit and extend the slope beyond the guards
   * so readings outside calibrated travel can still recover. */
  int32_t const span = displacement < 0 ? (int32_t)points->midpoint - points->low
                                        : (int32_t)points->high - points->midpoint;
  return displacement * FEEDER_PID_REFERENCE_SPAN * PID_FRACTION_SCALE /
         (span < 0 ? -span : span);
}

static int64_t pid_rate(pid_channel_t *control, const ads1015_sample_t *sample,
                        int32_t position, int32_t error, int32_t limit) {
  /* Work in scaled rate units so weak integral corrections can build up
   * across samples. Inside the deadband release the driver and forget
   * stored effort and slope. The next excursion starts on proportional only. */
  int64_t const proportional = (int64_t)error * control->gain;
  if (error == 0) {
    control->history.seeded = false;
    return 0;
  }

  /* Measure elapsed time using unsigned subtraction across a clock wrap.
   * The first sample, a same-tick sample or a gap beyond the freshness
   * cutoff supplies no reliable interval for integration or differentiation. */
  uint32_t const elapsed = sample->acquired_ms - control->history.tick;
  bool const timed = control->history.seeded && elapsed != 0 && elapsed <= FEEDER_P_MAX_AGE_MS;
  if (!timed) {
    control->history.integral = 0;
    control->history.velocity = 0;
  }

  /* Differentiate measured position, with a negative sign to oppose
   * motion toward the target. The first-order low-pass filter weights
   * the change by dt/(tau + dt) to attenuate Hall noise with irregular scans. */
  if (timed && control->kd != 0) {
    int64_t const velocity = ((int64_t)position - control->history.position) * MS_PER_SECOND / elapsed;
    control->history.velocity += (velocity - control->history.velocity) * elapsed / (PID_D_FILTER_MS + elapsed);
  }
  int64_t const derivative = -control->history.velocity * control->kd;

  /* Store the measured position and timestamp for the next conversion
   * before considering saturation, so derivative timing stays continuous. */
  control->history.tick = sample->acquired_ms;
  control->history.position = position;
  control->history.seeded = true;

  /* Conditional integration blocks changes that would push farther into
   * saturation. Use the smaller of the request and panel limits and the
   * same directional travel guards as the executor. An increment in the
   * opposite direction can unwind stored effort even while saturated. */
  if (timed && control->ki != 0) {
    int32_t const cap = control->cap_pps < limit ? control->cap_pps : limit;
    int64_t const bound = (int64_t)cap * PID_RATE_SCALE;
    /* Normalization maps either ADC slope to these same physical limits. */
    enum { TRAVEL_LIMIT = FEEDER_PID_REFERENCE_SPAN * PID_FRACTION_SCALE };
    int64_t const upper = position >= TRAVEL_LIMIT ? 0 : bound;
    int64_t const lower = position <= -TRAVEL_LIMIT ? 0 : -bound;
    int64_t const increment = (int64_t)error * control->ki * elapsed / MS_PER_SECOND;
    int64_t candidate = control->history.integral + increment;
    /* Also bound the stored term itself so cancellation by P or D cannot
     * hide more integral effort than the actuator can deliver. */
    if (candidate > bound) {
      candidate = bound;
    } else if (candidate < -bound) {
      candidate = -bound;
    }
    int64_t const trial = proportional + derivative + candidate;
    if ((increment > 0 && trial <= upper) || (increment < 0 && trial >= lower)) {
      control->history.integral = candidate;
    }
  }

  /* Convert once after summing, retaining the P-only truncation behavior. */
  return (proportional + control->history.integral + derivative) / PID_RATE_SCALE;
}

void feeder_proportional_service(const feeder_controller_t *controller) {
  /* Use the board millisecond clock for every channel on this pass so
   * validity is independent of LCD refresh and USB availability. */
  uint32_t const now = hal_milliseconds();
  bool const board_fault = hal_fault_latched();
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    pid_channel_t *const control = &controllers[index];
    feeder_p_snapshot_t *const state = &channels[index];
    uint32_t const previous_sequence = state->sample.sequence;
    ads1015_status_t const status = ads1015_snapshot(index, now, &state->sample);

    /* Publish the configured target even before a conversion is available. */
    const feeder_sensor_settings_t *sensor = &controller->sensor[index];
    state->target_counts = sensor->midpoint;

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
      /* Faults invalidate both the immediate request and dynamic history,
       * even when the ADC has yet to deliver a new conversion. */
      state->error_counts = 0;
      state->requested_pps = 0;
      state->applied_pps = 0;
      control->history.seeded = false;
      continue;
    }

    /* Sequence changes only on a successful read, including when the
     * counter wraps. Reusing a cached result must not trigger another update. */
    if (state->sample.sequence == previous_sequence) {
      continue;
    }

    /* P responds to the present error. Keep the full midpoint error in
     * the snapshot even when the deadband suppresses correction. */
    state->error_counts = state->target_counts - state->sample.counts;

    /* Keep raw ADC error visible during an incomplete calibration. Clear
     * the command and history until all three positions are in order. */
    if (!feeder_proportional_calibrated(sensor)) {
      state->requested_pps = 0;
      control->history.seeded = false;
      continue;
    }

    /* Active control uses position as a fraction of the calibrated travel
     * on the current side. Apply the deadband in those same units so both
     * sides release at the same fraction of travel. Shadow P retains raw
     * count behavior for compatibility with unpowered diagnostics. */
    feeder_sensor_settings_t const points = feeder_sensor_travel_points(*sensor);
    int32_t const displacement = points.low > points.high ? state->error_counts
                                                           : -(int32_t)state->error_counts;
    bool const local_servo = control->cap_pps != FEEDER_P_FEED_CAP_INACTIVE;
    int32_t const position = local_servo ? normalized_position(&points, displacement)
                                         : displacement * PID_FRACTION_SCALE;
    int32_t error = -position;
    enum { DEADBAND = FEEDER_PID_DEADBAND_COUNTS * PID_FRACTION_SCALE };
    if (local_servo) {
      /* Subtract the distance to the nearest edge. At either inclusive
       * edge the correction is zero, allowing the panel to release ENABLE. */
      if (error > DEADBAND) {
        error -= DEADBAND;
      } else if (error < -DEADBAND) {
        error += DEADBAND;
      } else {
        error = 0;
      }
    }

    /* Apply the same gain and request limit to either sign on each active feeder.
     * Read-only channels retain their baseline P settings. The panel
     * applies the selected rate cap and direction-specific travel guards. */
    bool const fast_servo = local_servo && control->gain > FEEDER_P_GAIN;
    state->gain = fast_servo ? control->gain : FEEDER_P_GAIN;
    int32_t const limit = fast_servo ? FEEDER_STEP_RATE_MAX_PPS : FEEDER_P_LIMIT_PPS;
    int64_t rate = local_servo && (control->ki != 0 || control->kd != 0) ?
        pid_rate(control, &state->sample, position, error, limit) :
        (int64_t)error * state->gain / PID_RATE_SCALE;
    if (rate > limit) {
      rate = limit;
    } else if (rate < -limit) {
      rate = -limit;
    }
    /* Position already follows physical travel, so all PID terms and
     * both controller modes share the motor's feed/retract convention. */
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
