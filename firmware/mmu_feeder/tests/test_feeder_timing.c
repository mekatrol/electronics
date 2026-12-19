/* Exercise the foreground Feeder 2 timing protocol with a fake USB stream,
 * firmware clock and ADS1015 sample. No board registers or motor outputs
 * are linked. The scenarios cover packet boundaries and stream lifetime.
 */

#include "ads1015.h"
#include "feeder_timing.h"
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
static bool blocked; /* Simulate USB backpressure by declining IN packets. */

uint32_t hal_milliseconds(void) {
  /* Use a deterministic clock shared by the ADC and timing backend. */
  return tick;
}

bool hal_fault_latched(void) {
  /* Keep the board healthy so the stale scenario isolates sensor age. */
  return false;
}

ads1015_status_t ads1015_snapshot(uint8_t feeder_index, uint32_t now_ms,
                                 ads1015_sample_t *sample) {
  /* Return one real-conversion-shaped snapshot whose age can increase
   * without changing counts, sequence or the original acquisition time.
   */
  assert(feeder_index == 1u);
  *sample = (ads1015_sample_t){1u, INITIAL_MS, now_ms - INITIAL_MS, 800};
  return ADS1015_READY;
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
  feeder_timing_service();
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
  return 0;
}
