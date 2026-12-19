/* Exercise the foreground Feeder 2 timing protocol with a fake USB stream,
 * firmware clock and ADS1015 sample. No board registers or motor outputs
 * are linked. The scenarios cover packet boundaries and stream lifetime.
 */

#include "ads1015.h"
#include "feeder_timing.h"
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

static uint32_t tick = INITIAL_MS;
static uint32_t epoch = BOOT_EPOCH;
static const char *incoming; /* One pending fake OUT packet, or NULL. */
static char outgoing[USB_CDC_PACKET_BYTES + 1u]; /* Last IN packet with C string terminator. */
static uint32_t acquisition = INITIAL_MS; /* Clock tick stamped on the current mock conversion. */
static uint32_t sequence = 1u; /* Incremented by scenarios that publish a new conversion. */
static int16_t hall_counts[FEEDER_CHANNEL_COUNT] = {800, 800, 800, 800, 800};
static ads1015_status_t adc_status = ADS1015_READY; /* Set to ERROR to simulate a failed ADC read. */
static bool board_fault; /* Emulates the board-wide fault latch. */
static bool blocked; /* Simulate USB backpressure by declining IN packets. */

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
  return adc_status;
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

static void pass(const char *packet) {
  /* Each call represents a new scheduler pass and tracks new output only. */
  assert(incoming == NULL);
  incoming = packet;
  outgoing[0] = '\0';
  feeder_proportional_service();
  feeder_timing_service();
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
    REFERENCE_COUNTS = FEEDER_P_FEEDER_2_TRIAL_COUNTS, /* Establish a 215-count feed error. */
    RETRACT_TEST_COUNTS = 1061, /* Reported high endpoint on the rising Hall branch. */
    BASELINE_REQUEST_PPS = 53, /* 215 counts times 0.25, truncated. */
    FAST_GAIN = 931, /* Rounded-up hundredths needed for 2000 pulses/s at the reference. */
    BAND = FEEDER_P_FEEDER_2_DEADBAND_COUNTS, /* Configured symmetric half-width in Hall counts. */
    REFERENCE_SCALED_PPS = ((FEEDER_P_SETPOINT_COUNTS - REFERENCE_COUNTS - BAND) *
        FAST_GAIN) / FEEDER_P_GAIN_SCALE, /* Unclamped rate for error beyond the band. */
    REFERENCE_REQUEST_PPS = REFERENCE_SCALED_PPS > FEEDER_P_FAST_FEED_LIMIT_PPS ?
        FEEDER_P_FAST_FEED_LIMIT_PPS : REFERENCE_SCALED_PPS, /* Zero width reaches the limit. */
    EDGE_REQUEST_PPS = FAST_GAIN / FEEDER_P_GAIN_SCALE, /* Truncated request one count outside. */
    MATCHED_RETRACT_COUNTS = FEEDER_P_SETPOINT_COUNTS +
        (FEEDER_P_SETPOINT_COUNTS - REFERENCE_COUNTS), /* Same error magnitude with opposite sign. */
  };
  /* Establish a valid baseline sample, then raise the cap. The same
   * conversion must retain its original request and reported gain. */
  acquisition = tick;
  hall_counts[FEEDER_P_FEEDER_2] = REFERENCE_COUNTS;
  ++sequence;
  feeder_proportional_service();
  const feeder_p_snapshot_t *const state = feeder_proportional_snapshot(FEEDER_P_FEEDER_2);
  assert(state->requested_pps == BASELINE_REQUEST_PPS);
  feeder_proportional_set_feed_cap(FEEDER_P_FAST_FEED_LIMIT_PPS);
  feeder_proportional_service();
  assert(state->requested_pps == BASELINE_REQUEST_PPS);

  /* A fresh sample uses the new gain and the distance past the edge.
   * Matched raw errors give opposite rates. A reading far past the high
   * edge still hits the symmetric request limit. */
  ++sequence;
  feeder_proportional_service();
  assert(state->gain == FAST_GAIN && state->requested_pps == REFERENCE_REQUEST_PPS);
  hall_counts[FEEDER_P_FEEDER_2] = MATCHED_RETRACT_COUNTS;
  ++sequence;
  feeder_proportional_service();
  assert(state->gain == FAST_GAIN && state->requested_pps == -REFERENCE_REQUEST_PPS);
  hall_counts[FEEDER_P_FEEDER_2] = RETRACT_TEST_COUNTS;
  ++sequence;
  feeder_proportional_service();
  assert(state->fault == FEEDER_P_VALID);
  assert(state->gain == FAST_GAIN && state->requested_pps == -FEEDER_P_FAST_FEED_LIMIT_PPS);

  /* Sweep through the band in conversion order. Zero at the midpoint
   * and both edges lets the panel release the driver. One count beyond
   * either edge resumes correction at the smallest nonzero error. */
  static const int16_t errors[] = {BAND + 1, BAND, 0, -BAND, -BAND - 1};
  static const int16_t requests[] = {EDGE_REQUEST_PPS, 0, 0, 0, -EDGE_REQUEST_PPS};
  for (size_t point = 0; point < sizeof errors / sizeof errors[0]; ++point) {
    /* Publish a fresh conversion and check the command and raw error
     * separately so the band cannot hide displacement in telemetry. */
    hall_counts[FEEDER_P_FEEDER_2] = FEEDER_P_SETPOINT_COUNTS - errors[point];
    ++sequence;
    feeder_proportional_service();
    assert(state->error_counts == errors[point]);
    assert(state->requested_pps == requests[point]);
  }

  /* Releasing the servo restores shadow gain even with a fast entry cap. */
  feeder_proportional_set_feed_cap(FEEDER_P_FEED_CAP_INACTIVE);
  hall_counts[FEEDER_P_FEEDER_2] = REFERENCE_COUNTS;
  ++sequence;
  feeder_proportional_service();
  assert(state->gain == FEEDER_P_GAIN && state->requested_pps == BASELINE_REQUEST_PPS);
}

int main(void) {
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

  /* A negative-rate command spanning two USB packets is decoded only after
   * LF. The ACK shows the signed shadow rate with independent timestamps.
   */
  tick = RATE_ACCEPT_MS;
  pass("C1 00000001 0000");
  pass("0002 00000001 R ff9c\n");
  assert(outgoing[0] == '\0');
  tick = RATE_APPLY_MS;
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000002 0 00000066 00000067 ff9c\n") == 0);
  pass(NULL);
  assert(strcmp(outgoing, "T1 00000001 00000064 0320 1 00000003 1 ff9c 0000 0\n") == 0);

  /* Repeating a rate with a fresh command identity still earns an ACK.
   * The conversion and status are unchanged, so no extra snapshot follows.
   */
  pass("C1 00000001 00000003 00000001 R ff9c\n");
  pass(NULL);
  assert(strcmp(outgoing, "A1 00000001 00000003 0 00000067 00000067 ff9c\n") == 0);
  pass(NULL);
  assert(outgoing[0] == '\0');

  /* An oversized prefix cannot turn the remainder into a valid command.
   * A fresh LF-delimited command is then checked normally for replay. */
  pass("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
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
  return 0;
}
