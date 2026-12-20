/* USB CDC dispatch for feeder selection and the Feeder 2 timing experiment.
 * Selection commands hand off only on/off intent to the existing panel
 * executor. Timing records stay isolated in their dry-run backend.
 * The ADS1015 reports the Hall voltage as raw counts as the spring shuttle's
 * magnet moves. The timing backend consumes the same signed STEP-rate
 * requests planned for motion but owns no timer, pin or motor driver.
 */

#include "feeder_timing.h"

#include "ads1015.h"
#include "feeder_panel.h"
#include "feeder_proportional.h"
#include "feeder_state.h"
#include "hal.h"
#include "usb_cdc.h"

enum {
  FEEDER_TWO = 1u, /* Zero-based feeder index, mapped to 0x48 A1. TODO: verify on hardware. */
  SAMPLE_MAX_AGE_MS = 100u, /* Reject old references while allowing the existing ADC scan. */
  HEX_RADIX = 16u, /* Fixed-width ASCII hexadecimal fields on the wire. */
  HEX_DIGIT_BITS = 4u, /* Bits represented by one hexadecimal digit. */
  HEX_WORD = 8u, /* Digits in a 32-bit session, sequence or millisecond tick. */
  HEX_HALF = 4u, /* Digits in a signed 16-bit two's-complement field. */
  HEX_FLAG = 1u, /* One digit for states and results. */
  HEX_SIGN = 0x8000u, /* Sign threshold for the 16-bit wire rate. */
  HEX_WRAP = 0x10000u, /* Subtract to decode a negative wire rate. */
  COMMAND_BYTES = 36u, /* C1, three space-prefixed words, opcode and halfword. */
  CONTROL_BYTES = 15u, /* U1, space-prefixed sequence, opcode and one-digit feeder. */
  CONTROL_FIRST_FEEDER = 1u, /* The first feeder number printed on the LCD. */
  CONTROL_GLOBAL = 0u, /* Channel field for commands that address all feeders. */
  CONTROL_QUERY = 'Q', /* Read the selected mask for initial connection or diagnosis. */
  CONTROL_RESET = 'R', /* Clear all selections and stop all motor activity. */
  CONTROL_ON = 'N', /* Select one feeder for onboard PID. */
  CONTROL_OFF = 'F', /* Remove one feeder from the host selection. */
  DRY_STEP_OUTPUT_PPS = 0u, /* The timing backend emits no physical STEP pulses. */
  ASCII_LF = '\n', /* Newline record delimiter. */
  ASCII_SPACE = ' ', /* Single field delimiter. */
  ASCII_COMMAND = 'C', /* Host command record. */
  ASCII_VERSION = '1', /* Version digit shared by all records. */
  OP_STATUS = 'Q', /* Query timing status without changing session state. */
  OP_MONITOR = 'M', /* Subscribe to all five proportional controller snapshots. */
  OP_ARM = 'A', /* Start a fresh dry-run session. */
  OP_RATE = 'R', /* Apply a signed rate to the dry-run backend. */
  OP_STOP = 'S', /* Clear requested rate and release dry-run authority. */
  OP_DISARM = 'D', /* Release dry-run authority at experiment shutdown. */
};

typedef enum {
  FAULT_NONE, /* A recent conversion is available. */
  FAULT_WAITING, /* The converter has yet to produce a result. */
  FAULT_ADC, /* The last ADC transaction failed. */
  FAULT_STALE, /* The cached conversion is too old. */
  FAULT_BOARD, /* The board fault latch is set. */
} sample_fault_t;

typedef enum {
  RESULT_OK, /* Command was accepted. */
  RESULT_SESSION, /* Missing, mismatched or already armed session. */
  RESULT_SEQUENCE, /* Command repeated or arrived out of order. */
  RESULT_SAMPLE, /* Reference is invalid, stale or no longer current. */
  RESULT_VALUE, /* A command field is outside its allowed range. */
  RESULT_FAULT, /* Board fault prevents activation. */
  RESULT_UNLOADED, /* Wire digit 6 means the feeder has no confirmed loaded state. */
} command_result_t;

typedef struct {
  uint32_t session; /* Nonzero host-generated identifier for this experiment. */
  uint32_t sequence; /* Host command identity, increasing within the session. */
  uint32_t sample; /* Referenced Feeder 2 conversion sequence. */
  char operation; /* One of the version 1 opcodes. */
  int32_t rate; /* Signed STEP pulses per second decoded from the wire. */
} command_t;

typedef struct {
  uint8_t bytes[USB_CDC_PACKET_BYTES]; /* ASCII record including LF, fits one bulk packet. */
  uint8_t length; /* Initialized byte count, zero when no record is ready. */
} record_t;

typedef struct {
  uint32_t session; /* Active dry-run owner, zero while disarmed. */
  uint32_t last_session; /* Most recently armed session on this USB stream. */
  uint32_t last_command; /* Most recent accepted sequence for the active session. */
  int16_t requested_pps; /* Last signed request accepted by the protocol, zero after stop. */
  int16_t shadow_pps; /* Rate consumed by the dry-run backend, never emitted as pulses. */
} dry_stepper_t;

static dry_stepper_t backend;
static uint32_t epoch; /* USB stream identity for all parser and backend state. */
static uint8_t packet[USB_CDC_PACKET_BYTES];
static uint8_t packet_size; /* Number of bytes copied from the USB OUT mailbox. */
static uint8_t packet_read; /* Next unread byte, retained while an ACK waits. */
static char line[COMMAND_BYTES];
static uint8_t line_size; /* Number of command bytes preceding LF. */
static bool discard_line; /* Oversize input is ignored through the next LF. */
static command_t pending;
static bool apply_pending; /* Accepted control request awaits the next backend pass. */
static uint32_t accepted_ms; /* Wrapping firmware tick at command acceptance. */
static record_t reply;
static bool publish_status = true;
static uint32_t published_sample;
static sample_fault_t published_fault;
static bool monitor_enabled; /* F1 replaces automatic T1 telemetry for this USB stream. */
static uint8_t monitor_next; /* First feeder index to inspect on the next transmit pass. */
static struct {
  bool sent; /* At least one record for this feeder entered the USB mailbox. */
  uint32_t sequence; /* Successful conversion counter last queued. */
  feeder_p_fault_t fault; /* Feedback fault last queued. */
  int16_t applied_pps; /* Signed ramped STEP rate last reported over USB, or zero while idle. */
} monitor_sent[FEEDER_CHANNEL_COUNT];

static const char hexadecimal[] = "0123456789abcdef";
/* Keep control records distinct from the diagnostic records and future MMU snapshots. */
static const char control_prefix[] = "U1";
static const char control_reply_prefix[] = "V1";
static const char ack_prefix[] = "A1";
static const char telemetry_prefix[] = "T1";
static const char monitor_prefix[] = "F1";

/* Prefix, fields and LF must all fit in one USB packet. The same field
 * widths are used by the host decoder to reject truncated records.
 */
_Static_assert(2u + 3u * (1u + HEX_WORD) + 3u * (1u + HEX_HALF) +
               3u * (1u + HEX_FLAG) + 1u <= USB_CDC_PACKET_BYTES,
               "Telemetry exceeds the bulk packet capacity");
_Static_assert(2u + 4u * (1u + HEX_WORD) + (1u + HEX_FLAG) +
               (1u + HEX_HALF) + 1u <= USB_CDC_PACKET_BYTES,
               "Acknowledgment exceeds the bulk packet capacity");

_Static_assert(2u + 3u * (1u + HEX_WORD) + 6u * (1u + HEX_HALF) +
               2u * (1u + HEX_FLAG) + 1u <= USB_CDC_PACKET_BYTES,
               "Proportional feedback exceeds the bulk packet capacity");

static void start_record(record_t *record, const char *prefix) {
  /* Every device record starts with its kind and version without a separator. */
  record->length = 0u;
  while (*prefix != '\0') {
    record->bytes[record->length++] = (uint8_t)*prefix++;
  }
}

static void append_hex(record_t *record, uint32_t value, uint8_t digits) {
  /* Emit one space and the most significant digits first without stdio or
   * dynamic allocation. The fixed layouts below fit one USB bulk packet.
   */
  record->bytes[record->length++] = ASCII_SPACE;
  for (uint8_t digit = digits; digit != 0u; --digit) {
    record->bytes[record->length++] =
        (uint8_t)hexadecimal[(value >> ((digit - 1u) * HEX_DIGIT_BITS)) & (HEX_RADIX - 1u)];
  }
}

static void acknowledge(const command_t *command, command_result_t result,
                        uint32_t received, uint32_t applied) {
  /* Retain this acknowledgment until USB has room. Correlate by session and
   * command sequence and put both timestamps on the acquisition clock.
   */
  start_record(&reply, ack_prefix);
  append_hex(&reply, command->session, HEX_WORD);
  append_hex(&reply, command->sequence, HEX_WORD);
  append_hex(&reply, result, HEX_FLAG);
  append_hex(&reply, received, HEX_WORD);
  append_hex(&reply, applied, HEX_WORD);
  append_hex(&reply, (uint16_t)backend.shadow_pps, HEX_HALF);
  reply.bytes[reply.length++] = ASCII_LF;
}

static bool read_hex(const char **cursor, uint8_t digits, uint32_t *value) {
  /* Require exactly one separator and the specified number of lowercase
   * digits. The caller checks total length before reading any fields.
   */
  if (*(*cursor)++ != ASCII_SPACE) {
    return false;
  }
  *value = 0u;
  for (uint8_t index = 0u; index < digits; ++index) {
    char character = *(*cursor)++;
    uint8_t digit = 0u;
    while (digit < HEX_RADIX && hexadecimal[digit] != character) {
      ++digit;
    }
    if (digit == HEX_RADIX) {
      return false;
    }
    *value = *value * HEX_RADIX + digit;
  }
  return true;
}

static bool parse_command(command_t *command) {
  /* Validate the framing and parse the three word fields before looking for
   * the opcode and signed, two's-complement halfword rate.
   */
  const char *cursor = line;
  uint32_t rate;
  if (line_size != COMMAND_BYTES || *cursor++ != ASCII_COMMAND ||
      *cursor++ != ASCII_VERSION || !read_hex(&cursor, HEX_WORD, &command->session) ||
      !read_hex(&cursor, HEX_WORD, &command->sequence) ||
      !read_hex(&cursor, HEX_WORD, &command->sample) || *cursor++ != ASCII_SPACE) {
    return false;
  }
  command->operation = *cursor++;
  if (!read_hex(&cursor, HEX_HALF, &rate)) {
    return false;
  }
  command->rate = rate < HEX_SIGN ? (int32_t)rate : (int32_t)rate - HEX_WRAP;
  return true;
}

static sample_fault_t read_sample(uint32_t now, ads1015_sample_t *sample) {
  /* ADC errors and a stale cached result are distinct for bench diagnosis.
   * A board fault takes precedence over the external sensor's health.
   */
  ads1015_status_t status = ads1015_snapshot(FEEDER_TWO, now, sample);
  if (hal_fault_latched()) {
    return FAULT_BOARD;
  }
  if (status == ADS1015_WAITING) {
    return FAULT_WAITING;
  }
  if (status == ADS1015_ERROR) {
    return FAULT_ADC;
  }
  return sample->age_ms <= SAMPLE_MAX_AGE_MS ? FAULT_NONE : FAULT_STALE;
}

static command_result_t validate(const command_t *command, uint32_t now) {
  /* Check the opcode and encoding before considering session authority. */
  switch (command->operation) {
  case OP_STATUS:
  case OP_MONITOR:
  case OP_ARM:
  case OP_STOP:
  case OP_DISARM:
    if (command->rate != 0) {
      return RESULT_VALUE;
    }
    break;
  case OP_RATE:
    /* Validate the signed dry-run rate against the same per-channel STEP
     * range that the jog and feedback paths can command. */
    if (command->rate < -(int32_t)FEEDER_STEP_RATE_MAX_PPS ||
        command->rate > (int32_t)FEEDER_STEP_RATE_MAX_PPS) {
      return RESULT_VALUE;
    }
    break;
  default:
    return RESULT_VALUE;
  }

  /* Status is available without a session. Arming starts a new session.
   * Control commands must follow the last accepted sequence for that owner.
   */
  if (command->operation == OP_STATUS || command->operation == OP_MONITOR) {
    return RESULT_OK;
  }
  if (command->session == 0u) {
    return RESULT_VALUE;
  }
  if (command->operation == OP_ARM) {
    if (backend.session != 0u || command->session == backend.last_session) {
      return RESULT_SESSION;
    }
  } else {
    if (command->session != backend.session) {
      return RESULT_SESSION;
    }
    if (command->sequence <= backend.last_command) {
      return RESULT_SEQUENCE;
    }
  }

  /* Stop and disarm remain usable after a sensor failure. Arm and rate
   * require the latest successfully read conversion within the age limit.
   */
  if (command->operation == OP_ARM || command->operation == OP_RATE) {
    ads1015_sample_t sample;
    if (read_sample(now, &sample) != FAULT_NONE || sample.sequence != command->sample) {
      return RESULT_SAMPLE;
    }
  }
  return RESULT_OK;
}

static void accept_control(void) {
  /* The dispatcher checks the record kind and exact length first, so each
   * fixed-width read stays inside the received line. Require all fields
   * before applying any operation; malformed lines have no reliable reply.
   */
  const char *cursor = line + sizeof(control_prefix) - 1u;
  uint32_t sequence;
  uint32_t feeder;
  if (!read_hex(&cursor, HEX_WORD, &sequence) || *cursor++ != ASCII_SPACE) {
    return;
  }
  char const operation = *cursor++;
  if (!read_hex(&cursor, HEX_FLAG, &feeder)) {
    return;
  }

  /* Global commands require the reserved feeder number. Per-feeder
   * commands convert the LCD number to an index only after range checking.
   */
  command_result_t result = RESULT_VALUE;
  switch (operation) {
    case CONTROL_RESET:
    case CONTROL_QUERY:
      if (feeder == CONTROL_GLOBAL) {
        if (operation == CONTROL_RESET) {
          feeder_panel_stop_servo();
        }
        result = RESULT_OK;
      }
      break;
    case CONTROL_ON:
    case CONTROL_OFF:
      if (feeder >= CONTROL_FIRST_FEEDER && feeder <= FEEDER_CHANNEL_COUNT) {
        /* Preserve the rejection reason so the serial client can explain
         * why the requested feeder was left out of the selection.
         */
        switch (feeder_panel_request_servo((uint8_t)(feeder - CONTROL_FIRST_FEEDER),
                                          operation == CONTROL_ON)) {
          case FEEDER_PANEL_SELECTION_OK: result = RESULT_OK; break;
          case FEEDER_PANEL_SELECTION_INVALID: result = RESULT_VALUE; break;
          case FEEDER_PANEL_SELECTION_FAULT: result = RESULT_FAULT; break;
          case FEEDER_PANEL_SELECTION_UNLOADED: result = RESULT_UNLOADED; break;
        }
      }
      break;
    default:
      /* Unknown version-1 operations leave the selection untouched. */
      break;
  }

  /* Report the resulting full selection even on rejection. The normal
   * transmit path retains this response under USB backpressure.
   */
  start_record(&reply, control_reply_prefix);
  append_hex(&reply, sequence, HEX_WORD);
  append_hex(&reply, result, HEX_FLAG);
  append_hex(&reply, feeder_panel_active_feeders(), HEX_HALF);
  reply.bytes[reply.length++] = ASCII_LF;
}

static void accept_command(void) {
  command_t command;

  /* Route the feeder selection family before decoding diagnostic fields.
   * Both families share framing and acknowledgment backpressure.
   */
  if (line_size == CONTROL_BYTES && line[0] == control_prefix[0] &&
      line[1] == control_prefix[1]) {
    accept_control();
    return;
  }

  /* Malformed lines have no dependable identity to acknowledge. Complete
   * commands receive a rejection or proceed to the dry-run backend.
   */
  if (!parse_command(&command)) {
    return;
  }
  uint32_t now = hal_milliseconds();
  command_result_t result = validate(&command, now);
  if (result != RESULT_OK || command.operation == OP_STATUS || command.operation == OP_MONITOR) {
    if (result == RESULT_OK && command.operation == OP_STATUS) {
      publish_status = true;
    } else if (result == RESULT_OK) {
      /* An explicit subscription starts with one snapshot per feeder. The
       * ACK takes priority, and subscribing never grants motion authority. */
      monitor_enabled = true;
      monitor_next = 0u;
      for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
        monitor_sent[index].sent = false;
      }
    }
    acknowledge(&command, result, now, now);
    return;
  }

  /* Hand off one request. Consuming it on the next scheduler pass lets the
   * timing measurement include the firmware dispatch delay.
   */
  accepted_ms = now;
  backend.requested_pps = (int16_t)command.rate;
  pending = command;
  apply_pending = true;
}

static void service_dry_stepper(void) {
  /* This is the motor-disabled application boundary. Record the time of
   * consumption here, with no GPIO access and no Timer 0 state changes.
   */
  if (!apply_pending) {
    return;
  }
  if (pending.operation == OP_ARM) {
    backend.session = pending.session;
    backend.last_session = pending.session;
  } else if (pending.operation == OP_STOP || pending.operation == OP_DISARM) {
    backend.session = 0u;
  }
  backend.last_command = pending.sequence;
  /* Every command gets its ACK. Send telemetry as well when the visible
   * motion state or requested rate changes. Equal-rate requests already
   * have a complete ACK and need no duplicate sensor snapshot.
   */
  if (pending.operation != OP_RATE || backend.shadow_pps != backend.requested_pps) {
    publish_status = true;
  }
  backend.shadow_pps = backend.requested_pps;
  apply_pending = false;
  acknowledge(&pending, RESULT_OK, accepted_ms, hal_milliseconds());
}

static void service_input(void) {
  /* Drain up to the remainder of one packet. Retain unread bytes after
   * handling one complete line so another command cannot overwrite its ACK.
   */
  if (packet_read == packet_size) {
    packet_size = usb_cdc_receive(epoch, packet);
    packet_read = 0u;
  }
  while (packet_read < packet_size) {
    char byte = (char)packet[packet_read++];
    if (byte == ASCII_LF) {
      if (!discard_line) {
        accept_command();
      }
      line_size = 0u;
      discard_line = false;
      return;
    }

    /* Once oversized, discard through LF so a trailing substring cannot
     * be mistaken for a fresh command at a USB packet boundary.
     */
    if (line_size == sizeof(line)) {
      discard_line = true;
    }
    if (!discard_line) {
      line[line_size++] = byte;
    }
  }
}

static void service_telemetry(void) {
  ads1015_sample_t sample;
  sample_fault_t fault = read_sample(hal_milliseconds(), &sample);

  /* Publish fresh conversions and status transitions, or retry using the
   * newest snapshot if USB could not take the previous candidate. */
  if (!publish_status && sample.sequence == published_sample && fault == published_fault) {
    return;
  }
  record_t telemetry;
  start_record(&telemetry, telemetry_prefix);
  append_hex(&telemetry, sample.sequence, HEX_WORD);
  append_hex(&telemetry, sample.acquired_ms, HEX_WORD);
  append_hex(&telemetry, (uint16_t)sample.counts, HEX_HALF);
  append_hex(&telemetry, fault == FAULT_NONE, HEX_FLAG);
  append_hex(&telemetry, sample.age_ms, HEX_WORD);
  append_hex(&telemetry, backend.session != 0u, HEX_FLAG);
  append_hex(&telemetry, (uint16_t)backend.requested_pps, HEX_HALF);
  append_hex(&telemetry, DRY_STEP_OUTPUT_PPS, HEX_HALF);
  append_hex(&telemetry, fault, HEX_FLAG);
  telemetry.bytes[telemetry.length++] = ASCII_LF;
  if (usb_cdc_transmit(epoch, telemetry.bytes, telemetry.length)) {
    published_sample = sample.sequence;
    published_fault = fault;
    publish_status = false;
  }
}

static void service_monitor(void) {
  /* Round-robin keeps a busy channel from starving its neighbors. Inspect
   * at most five snapshots and attempt at most one USB packet per pass. */
  for (uint8_t offset = 0u; offset < FEEDER_CHANNEL_COUNT; ++offset) {
    uint8_t const index = (monitor_next + offset) % FEEDER_CHANNEL_COUNT;
    const feeder_p_snapshot_t *const state = feeder_proportional_snapshot(index);
    if (monitor_sent[index].sent && monitor_sent[index].sequence == state->sample.sequence &&
        monitor_sent[index].fault == state->fault &&
        monitor_sent[index].applied_pps == state->applied_pps) {
      continue;
    }

    /* Capture the latest state when USB has room. If the host is slow,
     * skip obsolete conversions rather than queuing them in the control path. */
    record_t record;
    start_record(&record, monitor_prefix);
    append_hex(&record, index + 1u, HEX_FLAG);
    append_hex(&record, state->sample.sequence, HEX_WORD);
    append_hex(&record, state->sample.acquired_ms, HEX_WORD);
    append_hex(&record, state->sample.age_ms, HEX_WORD);
    append_hex(&record, (uint16_t)state->sample.counts, HEX_HALF);
    /* A calibrated target is signed just like the measured Hall count. */
    append_hex(&record, (uint16_t)state->target_counts, HEX_HALF);
    append_hex(&record, (uint16_t)state->error_counts, HEX_HALF);
    /* Report the gain used for this sample, including Feeder 2 trials. */
    append_hex(&record, state->gain, HEX_HALF);
    append_hex(&record, (uint16_t)state->requested_pps, HEX_HALF);
    append_hex(&record, (uint16_t)state->applied_pps, HEX_HALF);
    append_hex(&record, state->fault, HEX_FLAG);
    record.bytes[record.length++] = ASCII_LF;
    if (usb_cdc_transmit(epoch, record.bytes, record.length)) {
      monitor_sent[index].sent = true;
      monitor_sent[index].sequence = state->sample.sequence;
      monitor_sent[index].fault = state->fault;
      monitor_sent[index].applied_pps = state->applied_pps;
      monitor_next = (index + 1u) % FEEDER_CHANNEL_COUNT;
    }
    return;
  }
}

void feeder_timing_service(void) {
  /* Drop partial records, replies and dry-run authority on stream changes.
   * Feeder selections belong to the running controller and survive USB
   * reconnects. Do this cleanup before processing any new stream bytes.
   */
  uint32_t current_epoch = usb_cdc_epoch();
  if (epoch != current_epoch) {
    epoch = current_epoch;
    backend.session = 0u;
    backend.last_session = 0u;
    backend.last_command = 0u;
    backend.requested_pps = 0;
    backend.shadow_pps = 0;
    packet_size = 0u;
    packet_read = 0u;
    line_size = 0u;
    discard_line = false;
    apply_pending = false;
    reply.length = 0u;
    monitor_enabled = false;
    publish_status = true;
  }

  /* Finish pending work and prioritize ACKs over replaceable telemetry.
   * Do not parse another command until the previous reply is queued.
   */
  service_dry_stepper();
  if (reply.length != 0u) {
    if (usb_cdc_transmit(epoch, reply.bytes, reply.length)) {
      reply.length = 0u;
    }
    return;
  }
  service_input();
  if (!apply_pending && reply.length == 0u) {
    /* Preserve explicit timing status responses. Unsubscribed clients
     * continue receiving the original conversion and fault stream. */
    if (monitor_enabled && !publish_status) {
      service_monitor();
    } else {
      service_telemetry();
    }
  }
}
