/* Exercise the foreground Feeder 2 timing protocol with a fake USB stream,
 * firmware clock and ADS1015 sample. No board registers or motor outputs
 * are linked. The scenarios cover packet boundaries, stream lifetime and
 * local PID math driven by timed Hall conversions.
 */

#include "ads1015.h"
#include "feeder_timing.h"
#include "feeder_panel.h"
#include "feeder_proportional.h"
#include "feeder_state.h"
#include "hal.h"
#include "usb_cdc.h"

#include <assert.h>
#include <string.h>

enum {
  BOOT_EPOCH = 1u, /* First mock USB configuration. */
  INITIAL_MS = 100u, /* Shared acquisition and host command tick. */
  SECOND_PASS_MS = 101u, /* Scheduler pass that consumes the first request. */
  RATE_ACCEPT_MS = 102u, /* Arrival tick for the fragmented rate command. */
  RATE_APPLY_MS = 103u, /* First backend dispatch after rate acceptance. */
  STALE_MS = 201u, /* One millisecond past the protocol freshness limit. */
};

/* Zero-based Feeder 2 index for existing single-channel regression cases. */
enum { TEST_FEEDER = 1 };

static uint32_t tick = INITIAL_MS; /* Mock wrapping millisecond clock. */
static uint32_t epoch = BOOT_EPOCH; /* Current mock USB session identity. */
static const char *incoming; /* One pending fake OUT packet, or NULL. */
static char outgoing[USB_CDC_PACKET_BYTES + 1u]; /* Last IN packet with C string terminator. */
static uint32_t acquisition = INITIAL_MS; /* Clock tick stamped on the current mock conversion. */
static uint32_t sequence = 1u; /* Incremented by scenarios that publish a new conversion. */
static int16_t hall_counts[FEEDER_CHANNEL_COUNT] = {800, 800, 800, 800, 800}; /* Per-channel mock ADC counts. */
static ads1015_status_t adc_status = ADS1015_READY; /* Set to ERROR to simulate a failed ADC read. */
/* Override the ADC result for one feeder to exercise isolated recovery. */
enum { NO_ADC_ERROR_FEEDER = FEEDER_CHANNEL_COUNT };
static uint8_t adc_error_feeder = NO_ADC_ERROR_FEEDER; /* Zero-based failing input or the no-error sentinel. */
static bool board_fault; /* Emulates the board-wide fault latch. */
static bool blocked; /* Simulate USB backpressure by declining IN packets. */

/* Capture selection requests at the panel boundary without linking hardware. */
static uint8_t selected_feeders;
static feeder_controller_t controller; /* Shared simulated filament and calibration state. */

feeder_panel_selection_result_t feeder_panel_request_servo(uint8_t index, bool active) {
  /* Simulate the panel's activation gates so the protocol tests can check
   * the reply reason and selection mask without starting motion.
   */
  assert(index < FEEDER_CHANNEL_COUNT);
  if (active && controller.filament[index].presence != FEEDER_FILAMENT_LOADED) {
    return FEEDER_PANEL_SELECTION_UNLOADED;
  }
  if (active && board_fault) {
    return FEEDER_PANEL_SELECTION_FAULT;
  }
  /* Apply accepted requests to the mock selection mask. */
  uint8_t const bit = (uint8_t)(1u << index);
  if (active) {
    selected_feeders |= bit;
  } else {
    selected_feeders &= (uint8_t)~bit;
  }
  return FEEDER_PANEL_SELECTION_OK;
}

uint8_t feeder_panel_active_feeders(void) {
  /* The acknowledgment describes selected channels independently of motion. */
  return selected_feeders;
}

void feeder_panel_stop_servo(void) {
  /* Observe the single global reset operation as a full-mask clear. */
  selected_feeders = 0u;
}

/* Use a deterministic image here to isolate framing from the storage codec
 * and exercise full-length requests without linking any motor hardware. */
static uint8_t config_writes; /* Count complete writes handed to the panel. */
static bool config_busy; /* Emulate a panel rejecting configuration access. */

bool feeder_panel_read_config(uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* A zero-filled fixture makes all five chunk payloads predictable. */
  memset(image, 0, FEEDER_SETTINGS_IMAGE_BYTES);
  return !config_busy;
}

feeder_panel_config_result_t feeder_panel_write_config(
    const uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* Verify every decoded byte, including those split across USB packets. */
  for (size_t i = 0u; i < FEEDER_SETTINGS_IMAGE_BYTES; ++i) {
    assert(image[i] == 0u);
  }
  ++config_writes;
  return config_busy ? FEEDER_PANEL_CONFIG_BUSY : FEEDER_PANEL_CONFIG_OK;
}

uint32_t hal_milliseconds(void) {
  /* Use a deterministic clock shared by the ADC and timing backend. */
  return tick;
}

bool hal_fault_latched(void) {
  /* Read the latch independently of ADC and USB health. */
  return board_fault;
}

ads1015_status_t ads1015_snapshot(uint8_t feeder_index, uint32_t now_ms,
                                 ads1015_sample_t *sample) {
  /* Return one real-conversion-shaped snapshot whose age can increase
   * without changing counts, sequence or the original acquisition time.
   */
  assert(feeder_index < FEEDER_CHANNEL_COUNT);
  *sample = (ads1015_sample_t){sequence, acquisition, now_ms - acquisition, hall_counts[feeder_index]};
  return feeder_index == adc_error_feeder ? ADS1015_ERROR : adc_status;
}

uint32_t usb_cdc_epoch(void) {
  /* The test increments this identity to simulate a bus reset. */
  return epoch;
}

uint8_t usb_cdc_receive(uint32_t expected_epoch, uint8_t bytes[USB_CDC_PACKET_BYTES]) {
  /* Transfer the scripted packet once, as the foreground reads it. */
  assert(expected_epoch == epoch);
  if (incoming == NULL) {
    return 0u;
  }
  size_t length = strlen(incoming);
  assert(length <= USB_CDC_PACKET_BYTES);
  memcpy(bytes, incoming, length);
  incoming = NULL;
  return (uint8_t)length;
}

bool usb_cdc_transmit(uint32_t expected_epoch, const uint8_t *bytes, uint8_t length) {
  /* Honor backpressure and capture the whole ASCII record for comparison. */
  assert(expected_epoch == epoch);
  assert(length <= USB_CDC_PACKET_BYTES);
  if (blocked) {
    return false;
  }
  memcpy(outgoing, bytes, length);
  outgoing[length] = '\0';
  return true;
}

/* The ADC and USB substitutes share the controller settings used by PID. */

static void pass(const char *packet) {
  /* Each call represents a new scheduler pass and tracks new output only. */
  assert(incoming == NULL);
  incoming = packet;
  outgoing[0] = '\0';
  feeder_proportional_service(&controller);
  feeder_timing_service();
}

static void test_usb_config(void) {
  /* The release query remains available even when configuration is busy. */
  config_busy = true;
  pass("K1 000000a0 V\n");
  pass(NULL);
  assert(strcmp(outgoing, "L1 000000a0 0 1.0.0\n") == 0);
  pass("K1 000000a1 R\n");
  pass(NULL);
  assert(strcmp(outgoing, "L1 000000a1 7\n") == 0);

  /* Preserve the snapshot under backpressure and emit chunks in byte order.
   * The final chunk contains the remaining three of the 83 image bytes. */
  config_busy = false;
  pass("K1 000000a2 R\n");
  blocked = true;
  pass(NULL);
  assert(outgoing[0] == '\0');
  blocked = false;
  static const char *const expected[] = {
      "L1 000000a2 0 00 0000000000000000000000000000000000000000\n",
      "L1 000000a2 0 14 0000000000000000000000000000000000000000\n",
      "L1 000000a2 0 28 0000000000000000000000000000000000000000\n",
      "L1 000000a2 0 3c 0000000000000000000000000000000000000000\n",
      "L1 000000a2 0 50 000000\n",
  };
  for (size_t i = 0u; i < sizeof(expected) / sizeof(expected[0]); ++i) {
    pass(NULL);
    assert(strcmp(outgoing, expected[i]) == 0);
    if (i + 1u < sizeof(expected) / sizeof(expected[0])) {
      pass(NULL); /* Queue the next chunk in its own scheduler pass. */
    }
  }

  /* A full upload must cross USB packets and reach the panel only at LF.
   * Split after the first nibble to also exercise a split hex byte. */
  static const char full_zeros[] = "0000000000000000000000000000000000000000000000000000000000000000";
  pass("K1 000000a3 W 0");
  pass(full_zeros);
  pass(full_zeros);
  assert(config_writes == 0u);
  pass("0000000000000000000000000000000000000\n");
  pass(NULL);
  assert(strcmp(outgoing, "L1 000000a3 0\n") == 0);
  assert(config_writes == 1u);

  /* A short write gets a value error and never reaches the settings layer. */
  pass("K1 000000a4 W 00\n");
  pass(NULL);
  assert(strcmp(outgoing, "L1 000000a4 4\n") == 0);
  assert(config_writes == 1u);
}

static void test_proportional_monitor(void) {
  /* Subscribe without arming. With USB blocked, P still updates each
   * independent channel, including both ends of its symmetric rate limit. */
  pass("C1 00000000 00000001 00000000 M 0000\n");
  blocked = true;
  hall_counts[0] = 600;
  hall_counts[1] = 1000;
  hall_counts[2] = 0;
  hall_counts[3] = 1500;
  ++sequence;
  pass(NULL);
  assert(outgoing[0] == '\0');
  assert(feeder_proportional_snapshot(0)->requested_pps == 50);
  assert(feeder_proportional_snapshot(1)->requested_pps == -50);
  assert(feeder_proportional_snapshot(2)->requested_pps == FEEDER_P_LIMIT_PPS);
  assert(feeder_proportional_snapshot(3)->requested_pps == -FEEDER_P_LIMIT_PPS);
  assert(feeder_proportional_snapshot(4)->requested_pps == 0);

  /* A newer conversion replaces the one held back by USB. An unchanged
   * sequence cannot recompute a rate, even if the mock changes its count. */
  hall_counts[0] = 500;
  pass(NULL);
  assert(feeder_proportional_snapshot(0)->requested_pps == 50);
  ++sequence;
  blocked = false;
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000000 00000001 0 00000064 00000064 0000\n") == 0);
  pass(NULL);
  assert(strcmp(outgoing,
                "F1 1 00000003 00000064 00000000 01f4 0320 012c 0019 004b 0000 0\n") == 0);
  for (uint8_t index = 1u; index < FEEDER_CHANNEL_COUNT; ++index) {
    /* The other four feeders get exactly one record initially. */
    pass(NULL);
    assert(outgoing[0] == 'F' && outgoing[3] == '1' + index);
  }
  pass(NULL);
  assert(outgoing[0] == '\0');

  /* A motor start or release on the same conversion is still observable.
   * Use a negative rate to verify it keeps its signed wire encoding.
   */
  feeder_proportional_set_applied(1u, -50);
  pass(NULL);
  assert(strcmp(outgoing,
                "F1 2 00000003 00000064 00000000 03e8 0320 ff38 0019 ffce ffce 0\n") == 0);
  feeder_proportional_set_applied(1u, 0);
  pass(NULL);
  assert(strcmp(outgoing,
                "F1 2 00000003 00000064 00000000 03e8 0320 ff38 0019 ffce 0000 0\n") == 0);

  /* Aging without a conversion produces a fault event and clears the
   * request. Board faults take precedence over an ADC transaction failure. */
  tick = acquisition + FEEDER_P_MAX_AGE_MS + 1u;
  /* The round-robin publisher starts after the last emitted feeder. */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT - 2u; ++index) {
    pass(NULL);
  }
  pass(NULL);
  assert(strcmp(outgoing,
                "F1 1 00000003 00000064 000000fb 01f4 0320 0000 0019 0000 0000 3\n") == 0);
  adc_status = ADS1015_ERROR;
  pass(NULL);
  assert(feeder_proportional_snapshot(0)->fault == FEEDER_P_ADC_ERROR);
  board_fault = true;
  pass(NULL);
  assert(feeder_proportional_snapshot(0)->fault == FEEDER_P_BOARD_FAULT);

  /* Recover on a new valid conversion. Resetting the USB epoch drops the
   * monitor subscription while local control calculation keeps running. */
  board_fault = false;
  adc_status = ADS1015_READY;
  acquisition = tick;
  ++sequence;
  ++epoch;
  pass(NULL);
  assert(outgoing[0] == 'T');
  assert(feeder_proportional_snapshot(0)->requested_pps == 75);
  pass(NULL);
  assert(outgoing[0] == '\0');
}

static void test_fast_proportional_servo(void) {
  enum {
    REFERENCE_COUNTS = FEEDER_P_SETPOINT_COUNTS - FEEDER_PID_REFERENCE_SPAN, /* Symmetric fixture low endpoint. */
    RETRACT_TEST_COUNTS = 1061, /* Reported high endpoint on the rising Hall branch. */
    BASELINE_REQUEST_PPS = 53, /* 215 counts times 0.25, truncated. */
    FAST_GAIN = 9303, /* Rounded-up hundredths needed for 20,000 pulses/s at the reference. */
    BAND = FEEDER_PID_DEADBAND_COUNTS, /* Normalized half-width, equal to raw counts in this symmetric fixture. */
    REFERENCE_SCALED_PPS = ((FEEDER_P_SETPOINT_COUNTS - REFERENCE_COUNTS - BAND) *
        FAST_GAIN) / FEEDER_P_GAIN_SCALE, /* Unclamped rate for error beyond the band. */
    REFERENCE_REQUEST_PPS = REFERENCE_SCALED_PPS > FEEDER_STEP_RATE_MAX_PPS ?
        FEEDER_STEP_RATE_MAX_PPS : REFERENCE_SCALED_PPS, /* Zero width reaches the limit. */
    EDGE_REQUEST_PPS = FAST_GAIN / FEEDER_P_GAIN_SCALE, /* Truncated request one count outside. */
    MATCHED_RETRACT_COUNTS = FEEDER_P_SETPOINT_COUNTS +
        (FEEDER_P_SETPOINT_COUNTS - REFERENCE_COUNTS), /* Same error magnitude with opposite sign. */
  };
  /* Establish a valid baseline sample, then raise the cap. The same
   * conversion must retain its original request and reported gain. */
  acquisition = tick;
  hall_counts[TEST_FEEDER] = REFERENCE_COUNTS;
  ++sequence;
  feeder_proportional_service(&controller);
  const feeder_p_snapshot_t *const state = feeder_proportional_snapshot(TEST_FEEDER);
  assert(state->requested_pps == BASELINE_REQUEST_PPS);
  feeder_proportional_set_feed_cap(TEST_FEEDER, FEEDER_STEP_RATE_MAX_PPS);
  feeder_proportional_service(&controller);
  assert(state->requested_pps == BASELINE_REQUEST_PPS);

  /* A fresh sample uses the new gain and the distance past the edge.
   * Matched raw errors give opposite rates. A reading far past the high
   * edge still hits the symmetric request limit. */
  ++sequence;
  feeder_proportional_service(&controller);
  assert(state->gain == FAST_GAIN && state->requested_pps == REFERENCE_REQUEST_PPS);
  hall_counts[TEST_FEEDER] = MATCHED_RETRACT_COUNTS;
  ++sequence;
  feeder_proportional_service(&controller);
  assert(state->gain == FAST_GAIN && state->requested_pps == -REFERENCE_REQUEST_PPS);
  hall_counts[TEST_FEEDER] = RETRACT_TEST_COUNTS;
  ++sequence;
  feeder_proportional_service(&controller);
  assert(state->fault == FEEDER_P_VALID);
  assert(state->gain == FAST_GAIN && state->requested_pps == -FEEDER_STEP_RATE_MAX_PPS);

  /* Sweep through the band in conversion order. Zero at the midpoint
   * and both edges lets the panel release the driver. One count beyond
   * either edge resumes correction at the smallest nonzero error. */
  static const int16_t errors[] = {BAND + 1, BAND, 0, -BAND, -BAND - 1};
  static const int16_t requests[] = {EDGE_REQUEST_PPS, 0, 0, 0, -EDGE_REQUEST_PPS};
  for (size_t point = 0; point < sizeof errors / sizeof errors[0]; ++point) {
    /* Publish a fresh conversion and check the command and raw error
     * separately so the band cannot hide displacement in telemetry. */
    hall_counts[TEST_FEEDER] = FEEDER_P_SETPOINT_COUNTS - errors[point];
    ++sequence;
    feeder_proportional_service(&controller);
    assert(state->error_counts == errors[point]);
    assert(state->requested_pps == requests[point]);
  }

  /* Releasing the servo restores shadow gain even with a fast entry cap. */
  feeder_proportional_set_feed_cap(TEST_FEEDER, FEEDER_P_FEED_CAP_INACTIVE);
  hall_counts[TEST_FEEDER] = REFERENCE_COUNTS;
  ++sequence;
  feeder_proportional_service(&controller);
  assert(state->gain == FEEDER_P_GAIN && state->requested_pps == BASELINE_REQUEST_PPS);
}

static int16_t pid_sample(int32_t error, uint32_t elapsed_ms) {
  /* Advance the firmware clock and publish the next successful conversion.
   * Convert signed midpoint error back to Hall counts as the ADC would. */
  tick += elapsed_ms;
  acquisition = tick;
  hall_counts[TEST_FEEDER] = FEEDER_P_SETPOINT_COUNTS - error;
  ++sequence;
  feeder_proportional_service(&controller);
  return feeder_proportional_snapshot(TEST_FEEDER)->requested_pps;
}

static void test_local_pid(void) {
  enum {
    CAP = 47, /* Original servo cap, retaining Kp = 0.25. */
    UNIT_GAIN = 100, /* Ki or Kd of 1.00 in their corresponding physical units. */
    DISABLED_GAIN = 0, /* Selectively isolate a term for its expected rate. */
    SHORT_MS = 100, /* Short conversion interval before and across wrap. */
    LONG_MS = 200, /* Longer interval to exercise time weighting. */
    SMALL_ERROR = FEEDER_PID_DEADBAND_COUNTS + 20, /* 20 counts of effective error. */
    STEP_ERROR = SMALL_ERROR + 10, /* 30 effective counts after a 10-count position change. */
    LARGE_ERROR = FEEDER_PID_DEADBAND_COUNTS + 200, /* P alone requests 50 pulses/s, above the local cap. */
    P_ONLY_RATE = 5, /* 20 counts times 0.25 pulses/s per count. */
    SHORT_I_RATE = 7, /* P plus 20 count * 0.100 s at unit Ki. */
    LONG_I_RATE = 11, /* P plus 20 count * 0.300 s of cumulative integral time. */
    COMBINED_RATE = 14, /* Truncate 7.5 P + 3 I + 4.285 D for a 10-count fall over 100 ms. */
    COMBINED_KD = 15, /* 0.15 pulses/s per count/s, to leave headroom for all three terms. */
    STEP_P_RATE = 7, /* 30 counts times 0.25, truncated. */
    D_RATE = -23, /* 5 P minus 100 count/s filtered by 100/(250+100), truncated. */
    DECAY_RATE = -10, /* D decays by 250/(250+200) when the measurement holds steady. */
    SATURATED_P_RATE = 50, /* P-only request before the panel clips it to CAP. */
  };

  /* Feed constant error across the millisecond wrap, then vary the
   * interval. A foreground pass without a conversion cannot add effort. */
  tick = UINT32_MAX - SHORT_MS / 2u;
  feeder_proportional_set_pid_gains(TEST_FEEDER, UNIT_GAIN, DISABLED_GAIN);
  feeder_proportional_set_feed_cap(TEST_FEEDER, CAP);
  assert(pid_sample(SMALL_ERROR, 0u) == P_ONLY_RATE);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == SHORT_I_RATE);
  feeder_proportional_service(&controller);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->requested_pps == SHORT_I_RATE);
  assert(pid_sample(SMALL_ERROR, LONG_MS) == LONG_I_RATE);

  /* At either deadband edge, even accumulated effort must drop to zero.
   * Exiting on the opposite side cannot reuse the previous integral. */
  assert(pid_sample(FEEDER_PID_DEADBAND_COUNTS, SHORT_MS) == 0);
  assert(pid_sample(-SMALL_ERROR, SHORT_MS) == -P_ONLY_RATE);
  assert(pid_sample(-SMALL_ERROR, SHORT_MS) == -SHORT_I_RATE);
  assert(pid_sample(-FEEDER_PID_DEADBAND_COUNTS, SHORT_MS) == 0);

  /* Compare P plus both time-dependent terms against the fixed-point sum.
   * Changing gains discards the history from the previous tuning. */
  feeder_proportional_set_pid_gains(TEST_FEEDER, UNIT_GAIN, COMBINED_KD);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == P_ONLY_RATE);
  assert(pid_sample(STEP_ERROR, SHORT_MS) == COMBINED_RATE);

  /* Isolate D. Movement toward the target subtracts effort, and its
   * contribution decays on a stationary reading. A duplicate timestamp
   * re-seeds P so no division by zero or stale derivative is possible. */
  feeder_proportional_set_pid_gains(TEST_FEEDER, DISABLED_GAIN, UNIT_GAIN);
  assert(pid_sample(STEP_ERROR, SHORT_MS) == STEP_P_RATE);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == D_RATE);
  assert(pid_sample(SMALL_ERROR, LONG_MS) == DECAY_RATE);
  assert(pid_sample(SMALL_ERROR, 0u) == P_ONLY_RATE);

  /* Hold a request beyond the panel cap in each direction. Once the
   * displacement drops, only one small integral increment may appear. */
  feeder_proportional_set_pid_gains(TEST_FEEDER, UNIT_GAIN, DISABLED_GAIN);
  assert(pid_sample(LARGE_ERROR, SHORT_MS) == SATURATED_P_RATE);
  assert(pid_sample(LARGE_ERROR, LONG_MS) == SATURATED_P_RATE);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == SHORT_I_RATE);
  assert(pid_sample(0, SHORT_MS) == 0);
  assert(pid_sample(-LARGE_ERROR, SHORT_MS) == -SATURATED_P_RATE);
  assert(pid_sample(-LARGE_ERROR, LONG_MS) == -SATURATED_P_RATE);
  assert(pid_sample(-SMALL_ERROR, SHORT_MS) == -SHORT_I_RATE);

  /* A stale foreground pass releases the request. A fresh sample after
   * the fault, or after stopping and restarting locally, must seed P. */
  tick += FEEDER_P_MAX_AGE_MS + 1u;
  feeder_proportional_service(&controller);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->fault == FEEDER_P_STALE);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->requested_pps == 0);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == P_ONLY_RATE);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == SHORT_I_RATE);
  feeder_proportional_set_feed_cap(TEST_FEEDER, FEEDER_P_FEED_CAP_INACTIVE);
  feeder_proportional_set_feed_cap(TEST_FEEDER, CAP);
  assert(pid_sample(SMALL_ERROR, SHORT_MS) == P_ONLY_RATE);

  /* Restore the inactive configuration for any later scenarios. */
  feeder_proportional_set_feed_cap(TEST_FEEDER, FEEDER_P_FEED_CAP_INACTIVE);
  feeder_proportional_set_pid_gains(TEST_FEEDER, DISABLED_GAIN, DISABLED_GAIN);
}

static void test_concurrent_pid(void) {
  enum {
    CAP_PPS = 47, /* Preserve Kp at 0.25 for a simple expected integral. */
    UNIT_KI = 100, /* One pulse/s per count-second, in hundredths. */
    NO_KD = 0, /* Keep derivative disabled to isolate integral history. */
    CONVERSION_MS = 100, /* Time between mock conversions on each input. */
    ERROR_COUNTS = FEEDER_PID_DEADBAND_COUNTS + 20, /* Twenty counts of effective error. */
    SEED_RATE_PPS = 5, /* First sample contributes only the proportional term. */
    SECOND_RATE_PPS = 7, /* One integration interval adds two pulses/s. */
    THIRD_RATE_PPS = 9, /* Two integration intervals add four pulses/s. */
  };

  /* Activate all five controllers with alternating correction signs. This
   * exercises simultaneous feed and retract and independent history slots.
   */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    int const sign = index % 2u == 0u ? 1 : -1;
    hall_counts[index] = FEEDER_P_SETPOINT_COUNTS - sign * ERROR_COUNTS;
    feeder_proportional_set_pid_gains(index, UNIT_KI, NO_KD);
    feeder_proportional_set_feed_cap(index, CAP_PPS);
  }
  (void)pid_sample(-ERROR_COUNTS, CONVERSION_MS);
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    assert(feeder_proportional_snapshot(index)->requested_pps ==
           (index % 2u == 0u ? SEED_RATE_PPS : -SEED_RATE_PPS));
  }

  /* Fail one ADC input while its neighbors keep integrating. Restore it
   * on the next conversion and check that it alone restarts from P.
   */
  adc_error_feeder = TEST_FEEDER;
  (void)pid_sample(-ERROR_COUNTS, CONVERSION_MS);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->fault == FEEDER_P_ADC_ERROR);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->requested_pps == 0);
  assert(feeder_proportional_snapshot(0)->requested_pps == SECOND_RATE_PPS);

  adc_error_feeder = NO_ADC_ERROR_FEEDER;
  (void)pid_sample(-ERROR_COUNTS, CONVERSION_MS);
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    int const expected = index == TEST_FEEDER ? -SEED_RATE_PPS :
        index % 2u == 0u ? THIRD_RATE_PPS : -THIRD_RATE_PPS;
    assert(feeder_proportional_snapshot(index)->requested_pps == expected);
  }
}

static void test_calibrated_feedback(void) {
  enum {
    LOW = 791, /* Reported lower endpoint, 66 raw counts below Mid. */
    MID = 857, /* Reported setpoint in raw ADC counts. */
    HIGH = 1163, /* Reported upper endpoint, 306 raw counts above Mid. */
    HALF_LOW = (MID + LOW) / 2, /* ADC reading halfway toward Low. */
    HALF_HIGH = (MID + HIGH) / 2, /* ADC reading halfway toward Max. */
    BAND_LOW = 851, /* Six raw counts from Mid, inside the normalized band. */
    BAND_HIGH = 885, /* Twenty-eight raw counts from Mid, inside the normalized band. */
    FIXTURE_CAP_PPS = 2000, /* Rate in pulses/s for the expected 9.31 gain. */
    EXPECTED_HALF_PPS = 814, /* (215/2 − 20) × 9.31, truncated once to whole pulses/s. */
    EXPECTED_ENDPOINT_PPS = 1815, /* (215 − 20) × 9.31, truncated to whole pulses/s. */
    SAMPLE_MS = 100, /* Fixed interval for comparing mirrored derivative and integral history. */
    TEST_KI = 100, /* One pulse/s per normalized unit-second. */
    TEST_KD = 15, /* 0.15 pulses/s per normalized unit/s. */
    SWAPPED_RETRACT = 1242, /* Feeder 2 raw ADC counts at the retract limit. */
    SWAPPED_MID = 821, /* Feeder 2 raw ADC counts at the target deflection. */
    SWAPPED_FEED = 464, /* Feeder 2 raw ADC counts at the feed limit. */
  };
  feeder_sensor_settings_t *sensor = &controller.sensor[TEST_FEEDER];
  feeder_sensor_settings_t const original = *sensor;
  *sensor = (feeder_sensor_settings_t){.low = LOW, .midpoint = MID, .high = HIGH};

  /* Equal fractional positions must yield equal speed, despite unequal
   * raw counts. Keep telemetry in raw counts and exercise the scaled band. */
  assert(feeder_proportional_calibrated(sensor));
  /* Use the fixture rate for the expected gain and symmetry checks. */
  feeder_proportional_set_feed_cap(TEST_FEEDER, FIXTURE_CAP_PPS);
  int16_t const left = FEEDER_P_SETPOINT_COUNTS - HALF_LOW;
  int16_t const right = FEEDER_P_SETPOINT_COUNTS - HALF_HIGH;
  assert(pid_sample(left, SAMPLE_MS) == EXPECTED_HALF_PPS);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->error_counts == MID - HALF_LOW);
  assert(feeder_proportional_snapshot(TEST_FEEDER)->target_counts == MID);
  assert(pid_sample(right, SAMPLE_MS) == -EXPECTED_HALF_PPS);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - LOW, SAMPLE_MS) == EXPECTED_ENDPOINT_PPS);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - HIGH, SAMPLE_MS) == -EXPECTED_ENDPOINT_PPS);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - BAND_LOW, SAMPLE_MS) == 0);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - BAND_HIGH, SAMPLE_MS) == 0);

  /* Mirror the motion after a fresh start on each side. Moving toward
   * Mid over the same normalized distance gives mirror-image I and D. */
  feeder_proportional_set_pid_gains(TEST_FEEDER, TEST_KI, TEST_KD);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - LOW, SAMPLE_MS) == EXPECTED_ENDPOINT_PPS);
  int16_t const after_low = pid_sample(left, SAMPLE_MS);
  assert(after_low != EXPECTED_HALF_PPS);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - MID, SAMPLE_MS) == 0);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - HIGH, SAMPLE_MS) == -EXPECTED_ENDPOINT_PPS);
  assert(pid_sample(right, SAMPLE_MS) == -after_low);
  feeder_proportional_set_pid_gains(TEST_FEEDER, FEEDER_PID_DEFAULT_KI, FEEDER_PID_DEFAULT_KD);

  /* Flipping polarity changes only the physical sign. Guards continue to
   * use raw endpoints and block only motion farther out of travel. */
  assert(feeder_proportional_at_limit(sensor, HIGH, EXPECTED_HALF_PPS));
  assert(!feeder_proportional_at_limit(sensor, HIGH, -EXPECTED_HALF_PPS));
  assert(feeder_proportional_at_limit(sensor, LOW, -EXPECTED_HALF_PPS));
  sensor->reversed = true;
  assert(pid_sample(left, SAMPLE_MS) == -EXPECTED_HALF_PPS);
  assert(feeder_proportional_at_limit(sensor, HIGH, -EXPECTED_HALF_PPS));
  assert(!feeder_proportional_at_limit(sensor, HIGH, EXPECTED_HALF_PPS));
  assert(feeder_proportional_at_limit(sensor, LOW, EXPECTED_HALF_PPS));
  assert(!feeder_proportional_at_limit(sensor, LOW, -EXPECTED_HALF_PPS));

  /* Feeder 2 stores the endpoints in descending order. Check both output
   * signs, recovery at the guards, and inference with the saved bit clear. */
  *sensor = (feeder_sensor_settings_t){
      .low = SWAPPED_RETRACT, .midpoint = SWAPPED_MID, .high = SWAPPED_FEED, .reversed = true,
  };
  assert(feeder_proportional_calibrated(sensor));
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - SWAPPED_RETRACT, SAMPLE_MS) == EXPECTED_ENDPOINT_PPS);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - SWAPPED_MID, SAMPLE_MS) == 0);
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - SWAPPED_FEED, SAMPLE_MS) == -EXPECTED_ENDPOINT_PPS);
  assert(feeder_proportional_at_limit(sensor, SWAPPED_RETRACT, -EXPECTED_HALF_PPS));
  assert(!feeder_proportional_at_limit(sensor, SWAPPED_RETRACT, EXPECTED_HALF_PPS));
  assert(feeder_proportional_at_limit(sensor, SWAPPED_FEED, EXPECTED_HALF_PPS));
  assert(!feeder_proportional_at_limit(sensor, SWAPPED_FEED, -EXPECTED_HALF_PPS));
  sensor->reversed = false;
  assert(pid_sample(FEEDER_P_SETPOINT_COUNTS - SWAPPED_FEED, SAMPLE_MS) == -EXPECTED_ENDPOINT_PPS);

  /* An independently saved midpoint can temporarily cross an endpoint.
   * The controller must publish zero effort until the settings are usable. */
  sensor->midpoint = SWAPPED_FEED;
  assert(!feeder_proportional_calibrated(sensor));
  assert(pid_sample(left, SAMPLE_MS) == 0);
  feeder_proportional_set_feed_cap(TEST_FEEDER, FEEDER_P_FEED_CAP_INACTIVE);
  *sensor = original;
}

static void test_usb_selection(void) {
  /* Use complete record vectors so field widths and one-based indexing are
   * checked independently of the firmware's encoder and decoder.
   */
  static const char *const requests[] = {
      "U1 00000001 N 1\n", "U1 00000002 N 2\n", "U1 00000003 N 3\n",
      "U1 00000004 N 4\n", "U1 00000005 N 5\n"};
  static const char *const replies[] = {
      "V1 00000001 0 0001\n", "V1 00000002 0 0003\n", "V1 00000003 0 0007\n",
      "V1 00000004 0 000f\n", "V1 00000005 0 001f\n"};
  static const char off_head[] = "U1 00000006";
  static const char off_tail_and_status[] = " F 3\nU1 00000007 Q 0\n";
  static const char off_reply[] = "V1 00000006 0 001b\n";
  static const char status_reply[] = "V1 00000007 0 001b\n";
  static const char bad_reset[] = "U1 00000008 R 1\n";
  static const char bad_reset_reply[] = "V1 00000008 4 001b\n";
  static const char reset[] = "U1 00000009 R 0\n";
  static const char reset_reply[] = "V1 00000009 0 0000\n";
  static const char retry_on[] = "U1 0000000a N 3\n";
  static const char unloaded_reply[] = "V1 0000000a 6 001b\n";

  /* All five commands accumulate. Each ACK includes the unchanged peers. */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    controller.filament[index].presence = FEEDER_FILAMENT_LOADED;
    pass(requests[index]);
    pass(NULL);
    assert(strcmp(outgoing, replies[index]) == 0);
  }

  /* Fragment the off command and hold its ACK so the following status in
   * the same packet has to wait. Only Feeder 3 should be cleared.
   */
  pass(off_head);
  blocked = true;
  pass(off_tail_and_status);
  pass(NULL);
  blocked = false;
  pass(NULL);
  assert(strcmp(outgoing, off_reply) == 0);
  pass(NULL);
  pass(NULL);
  assert(strcmp(outgoing, status_reply) == 0);

  /* Try selecting Feeder 3 after unloading it while the board is faulted.
   * The reply reports the missing filament and preserves the other four
   * selections.
   */
  controller.filament[2].presence = FEEDER_FILAMENT_UNLOADED;
  board_fault = true;
  pass(retry_on);
  pass(NULL);
  assert(strcmp(outgoing, unloaded_reply) == 0);
  board_fault = false;

  /* Reject an incorrectly addressed reset before applying a valid reset
   * to all the remaining feeders in one operation.
   */
  pass(bad_reset);
  pass(NULL);
  assert(strcmp(outgoing, bad_reset_reply) == 0);
  pass(reset);
  pass(NULL);
  assert(strcmp(outgoing, reset_reply) == 0);
}

int main(void) {
  /* Use a symmetric calibration in the baseline controller tests so one
   * raw ADC count equals one normalized unit. The asymmetric calibration
   * test then checks the behavior when those units differ. */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    controller.sensor[index] = (feeder_sensor_settings_t){
        .low = FEEDER_P_SETPOINT_COUNTS - FEEDER_PID_REFERENCE_SPAN,
        .midpoint = FEEDER_SENSOR_DEFAULT_MID,
        .high = FEEDER_P_SETPOINT_COUNTS + FEEDER_PID_REFERENCE_SPAN,
        .reversed = false,
    };
  }

  /* Initial telemetry has the expected wire layout and zero physical rate. */
  pass(NULL);
  assert(strcmp(outgoing, "T1 00000001 00000064 0320 1 00000000 0 0000 0000 0\n") == 0);

  /* Accept arm now, then apply it on a later tick. The ACK remains intact
   * when USB cannot initially queue it.
   */
  pass("C1 00000001 00000001 00000001 A 0000\n");
  assert(outgoing[0] == '\0');
  blocked = true;
  tick = SECOND_PASS_MS;
  pass(NULL);
  assert(outgoing[0] == '\0');
  blocked = false;
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000001 0 00000064 00000065 0000\n") == 0);

  /* The lower rate boundary, -20,000 pulses/s (B1E0 in signed 16-bit
   * hexadecimal), spans two USB packets. The ACK confirms the full rate
   * is accepted after LF and reports independent accept and apply ticks.
   */
  tick = RATE_ACCEPT_MS;
  pass("C1 00000001 0000");
  pass("0002 00000001 R b1e0\n");
  assert(outgoing[0] == '\0');
  tick = RATE_APPLY_MS;
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000002 0 00000066 00000067 b1e0\n") == 0);
  pass(NULL);
  assert(strcmp(outgoing, "T1 00000001 00000064 0320 1 00000003 1 b1e0 0000 0\n") == 0);

  /* Repeating a rate with a fresh command identity still earns an ACK.
   * The conversion and status are unchanged, so no extra snapshot follows.
   */
  pass("C1 00000001 00000003 00000001 R b1e0\n");
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000003 0 00000067 00000067 b1e0\n") == 0);
  pass(NULL);
  assert(outgoing[0] == '\0');

  /* An oversized prefix cannot turn the remainder into a valid command.
   * A fresh LF-delimited command is then checked normally for replay. */
  /* Three full packets exceed the input buffer sized for a config upload. */
  static const char oversize_packet[] =
      "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
  pass(oversize_packet);
  pass(oversize_packet);
  pass(oversize_packet);
  pass("C1 00000001 00000004 00000001 R 0000\n");
  assert(outgoing[0] == '\0');
  pass("C1 00000001 00000002 00000001 R 0000\n");
  pass(NULL);
  assert(strncmp(outgoing, "A1 00000001 00000002 2 ", 23u) == 0);

  /* A new command cannot reference an aged conversion. Stop remains
   * accepted even with stale feedback and clears the shadow rate. */
  tick = STALE_MS;
  pass("C1 00000001 00000004 00000001 R 0000\n");
  pass(NULL);
  assert(strncmp(outgoing, "A1 00000001 00000004 3 ", 23u) == 0);
  pass("C1 00000001 00000005 00000001 S 0000\n");
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000005 0 000000c9 000000c9 0000\n") == 0);

  /* Reset between acceptance and application drops the pending command.
   * A command for the old session then receives a session rejection. */
  tick = INITIAL_MS;
  pass("C1 00000002 00000001 00000001 A 0000\n");
  ++epoch;
  pass(NULL);
  assert(outgoing[0] == 'T');
  pass("C1 00000002 00000002 00000001 R 0001\n");
  pass(NULL);
  assert(strncmp(outgoing, "A1 00000002 00000002 1 ", 23u) == 0);
  test_proportional_monitor();
  test_fast_proportional_servo();
  test_local_pid();
  test_calibrated_feedback();
  test_concurrent_pid();
  test_usb_selection();
  test_usb_config();
  return 0;
}
