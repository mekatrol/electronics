/* The ADS1015 is an external 12-bit analog-to-digital converter with four
 * selectable inputs. It is configured over I2C and returns signed counts,
 * which this driver caches for display diagnostics. The input mapping and
 * the use of these counts for filament sensing require bench verification.
 */

#include "ads1015.h"
#include "feeder_state.h"
#include "hal.h"
#include "i2c.h"

enum { CONVERSION_WAIT_MS = 2u, RETRY_INTERVAL_MS = 1000u };

/* Each phase corresponds to a separate bus or conversion step so foreground
 * polling can yield between events.
 */
typedef enum {
  START_CONVERSION,
  WRITE_CONFIG,
  WAIT_CONVERSION,
  READ_CONVERSION,
} sample_phase_t;

/* TODO: verify on hardware the full channel mapping and second ADC strap. */
static const struct {
  uint8_t address;
  uint8_t input;
} feeder_inputs[FEEDER_CHANNEL_COUNT] = {
    {0x48u, 0u}, {0x48u, 1u}, {0x48u, 2u}, {0x48u, 3u}, {0x49u, 0u},
};

static struct {
  ads1015_status_t status;
  int16_t counts;
  uint32_t retry_started;
} samples[FEEDER_CHANNEL_COUNT];

/* Keep outgoing and incoming bytes in static storage because I2C continues
 * to use them after the initiating function returns.
 */
static uint8_t channel;
static sample_phase_t phase;
static uint32_t conversion_started;
/* Register zero contains the result and register one accepts configuration.
 * Writes send the register number first, then the setting's high and low
 * bytes. The low byte selects 1600 samples per second and disables the
 * comparator output, which this driver does not use.
 */
static const uint8_t conversion_register = 0x00u;
static uint8_t config[3] = {0x01u, 0u, 0x83u};
static uint8_t conversion[2];

/* Publish the outcome for this feeder and continue round-robin so one
 * failing input does not stop the other channels.
 */
static void finish_sample(ads1015_status_t status, uint32_t now) {
  samples[channel].status = status;
  samples[channel].retry_started = now;
  channel = (channel + 1u) % FEEDER_CHANNEL_COUNT;
  phase = START_CONVERSION;
}

void ads1015_service(void) {
  uint32_t now = hal_milliseconds();
  uint8_t address = feeder_inputs[channel].address;

  switch (phase) {
    case START_CONVERSION:
      /* Back off failed reads for a second per feeder to limit repeated
       * traffic to missing hardware.
       */
      if (samples[channel].status == ADS1015_ERROR &&
          now - samples[channel].retry_started < RETRY_INTERVAL_MS) {
        channel = (channel + 1u) % FEEDER_CHANNEL_COUNT;
        return;
      }
      /* AINx vs GND, ±4.096 V, start one conversion at 1600 SPS. */
      /* Set the converter input selector and start bit. The gain setting
       * defines the scale of the returned count. It does not raise the
       * permitted electrical input voltage.
       */
      config[1] = 0xC3u | (feeder_inputs[channel].input << 4u);
      if (i2c_start(address, config, sizeof(config), 0, 0u, now)) {
        phase = WRITE_CONFIG;
      } else {
        finish_sample(ADS1015_ERROR, now);
      }
      return;
    case WAIT_CONVERSION:
      /* Wait for the single conversion with the shared millisecond clock,
       * then write the conversion register number and read its two bytes in
       * one transaction.
       */
      if (now - conversion_started < CONVERSION_WAIT_MS) {
        return;
      }
      if (i2c_start(address, &conversion_register, 1u, conversion,
                    sizeof(conversion), now)) {
        phase = READ_CONVERSION;
      } else {
        finish_sample(ADS1015_ERROR, now);
      }
      return;
    case WRITE_CONFIG:
    case READ_CONVERSION:
      break;
  }

  /* Poll one bus step. Start timing the conversion only after the
   * configuration has been delivered successfully.
   */
  i2c_result_t result = i2c_poll(now);
  if (result == I2C_BUSY) {
    return;
  }
  if (result == I2C_ERROR) {
    finish_sample(ADS1015_ERROR, now);
  } else if (phase == WRITE_CONFIG) {
    conversion_started = now;
    phase = WAIT_CONVERSION;
  } else {
    /* The 12-bit result is in the high bits of the two-byte reply, most
     * significant byte first. Subtract 4096 when the sign bit is set to
     * sign-extend the result.
     */
    uint16_t raw = ((uint16_t)conversion[0] << 4u) | (conversion[1] >> 4u);
    samples[channel].counts =
        (int16_t)((int32_t)raw - ((raw & 0x800u) ? 4096 : 0));
    finish_sample(ADS1015_READY, now);
  }
}

ads1015_status_t ads1015_feeder_sample(uint8_t feeder_index, int16_t *counts) {
  /* Leave the caller's count untouched until a valid sample is available for
   * that channel.
   */
  if (feeder_index >= FEEDER_CHANNEL_COUNT) {
    return ADS1015_ERROR;
  }
  if (samples[feeder_index].status == ADS1015_READY) {
    *counts = samples[feeder_index].counts;
  }
  return samples[feeder_index].status;
}
