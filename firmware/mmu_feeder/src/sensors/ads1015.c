/* The ADS1015 is an external 12-bit analog-to-digital converter with four
 * selectable inputs. It is configured over I2C and returns signed counts,
 * which this driver caches for display diagnostics and USB timing. A Hall
 * sensor voltage changes as the magnet on the spring shuttle moves. The input mapping and
 * the use of these counts for filament sensing require bench verification.
 */

#include "ads1015.h"
#include "feeder_state.h"
#include "hal.h"
#include "i2c.h"

enum {
  /* Wait for a 1600-sample/second conversion with millisecond tick granularity. */
  CONVERSION_WAIT_MS = 2u,
  /* Wait one second before trying a failed channel again. */
  RETRY_INTERVAL_MS = 1000u,
  /* Seven-bit I2C address when the ADDR pin is strapped to ground. */
  ADC_ADDRESS_GND = 0x48u,
  /* Seven-bit I2C address when ADDR is strapped to the supply. */
  ADC_ADDRESS_VDD = 0x49u,
  /* Pointer value for the register that holds the most recent result. */
  ADC_CONVERSION_REGISTER = 0u,
  /* Pointer value for the register that controls conversion settings. */
  ADC_CONFIG_REGISTER = 1u,
  /* High-byte bit that starts one conversion when written in single-shot mode. */
  ADC_CONFIG_START = 1u << 7u,
  /* High-byte multiplexer base encoding for input AIN0 relative to ground. */
  ADC_CONFIG_SINGLE_ENDED = 1u << 6u,
  /* Insert the input index into the high byte to select AIN0 through AIN3. */
  ADC_CONFIG_INPUT_SHIFT = 4u,
  /* High-byte gain field for a full-scale range of plus or minus 4.096 V.
   * This sets the count scale. The supply still limits the input voltage. */
  ADC_CONFIG_GAIN_4V096 = 1u << 1u,
  /* High-byte operating-mode bit for one conversion per start command. */
  ADC_CONFIG_SINGLE_SHOT = 1u,
  /* Low-byte data-rate field for 1600 samples per second. */
  ADC_CONFIG_RATE_1600 = 1u << 7u,
  /* Low-byte comparator queue field that disables the alert output. */
  ADC_CONFIG_COMPARATOR_OFF = 3u,
  /* The configuration high byte follows the register pointer in a write. */
  ADC_CONFIG_HIGH_INDEX = 1u,
  /* The result register is transferred as two bytes, most significant first. */
  ADC_RESULT_BYTES = 2u,
  /* The low byte contains four result bits above four padding bits. */
  ADC_RESULT_NIBBLE_BITS = 4u,
  /* Bit 11 marks a negative result after removing the padding. */
  ADC_RESULT_SIGN = 1u << 11u,
  /* Subtract this modulus to decode a negative 12-bit two’s complement result. */
  ADC_RESULT_WRAP = 1u << 12u,
};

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
  /* Seven-bit I2C address of the ADC assigned to this feeder channel. */
  uint8_t address;
  /* Analog input index from 0 to 3 on that ADC, measured relative to
   * ground.
   */
  uint8_t input;
} feeder_inputs[FEEDER_CHANNEL_COUNT] = {
    {ADC_ADDRESS_GND, 0u}, {ADC_ADDRESS_GND, 1u},
    {ADC_ADDRESS_GND, 2u}, {ADC_ADDRESS_GND, 3u}, {ADC_ADDRESS_VDD, 0u},
};

static struct {
  /* Latest outcome for this feeder channel. Only ADS1015_READY makes
   * counts available to callers.
   */
  ads1015_status_t status;
  /* Raw signed 12-bit ADC result, in converter counts at the configured
   * gain.
   */
  int16_t counts;
  uint32_t sequence; /* Wrapping count of successful reads for this input. */
  uint32_t acquired_ms; /* Firmware tick of the most recent successful read. */
  bool measured; /* True after the first successful read, including after sequence wrap. */
  /* Wrapping millisecond tick of the last attempt completion. Used to
   * delay retries after an error.
   */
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
static const uint8_t conversion_register = ADC_CONVERSION_REGISTER;
static uint8_t config[] = {ADC_CONFIG_REGISTER, 0u,
                           ADC_CONFIG_RATE_1600 | ADC_CONFIG_COMPARATOR_OFF};
static uint8_t conversion[ADC_RESULT_BYTES];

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
  /* Snapshot the tick and resolve the current channel’s device address. */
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
      /* Set the converter input selector and start bit. The gain setting
       * defines the scale of the returned count. It does not raise the
       * permitted electrical input voltage.
       */
      config[ADC_CONFIG_HIGH_INDEX] =
          ADC_CONFIG_START | ADC_CONFIG_SINGLE_ENDED | ADC_CONFIG_GAIN_4V096 |
          ADC_CONFIG_SINGLE_SHOT |
          (feeder_inputs[channel].input << ADC_CONFIG_INPUT_SHIFT);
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
      if (i2c_start(address, &conversion_register, sizeof(conversion_register), conversion,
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
    uint16_t raw = ((uint16_t)conversion[0] << ADC_RESULT_NIBBLE_BITS) |
                   (conversion[1] >> ADC_RESULT_NIBBLE_BITS);
    samples[channel].counts =
        (int16_t)((int32_t)raw - ((raw & ADC_RESULT_SIGN) ? ADC_RESULT_WRAP : 0));
    /* Publish the identity and time only for a completed conversion. Errors
     * change health but never make a cached result look like a new reading.
     */
    samples[channel].acquired_ms = hal_milliseconds();
    ++samples[channel].sequence;
    samples[channel].measured = true;
    finish_sample(ADS1015_READY, samples[channel].acquired_ms);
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

ads1015_status_t ads1015_snapshot(uint8_t feeder_index, uint32_t now_ms,
                                  ads1015_sample_t *sample) {
  /* Give an invalid index the same empty snapshot as an unmeasured input. */
  if (feeder_index >= FEEDER_CHANNEL_COUNT) {
    sample->sequence = 0u;
    sample->acquired_ms = 0u;
    sample->counts = 0;
    sample->age_ms = UINT32_MAX;
    return ADS1015_ERROR;
  }

  /* The foreground owns both the writer and reader, so the result and its
   * metadata come from the same acquisition without masking interrupts.
   */
  sample->sequence = samples[feeder_index].sequence;
  sample->acquired_ms = samples[feeder_index].acquired_ms;
  sample->counts = samples[feeder_index].counts;
  if (samples[feeder_index].measured) {
    sample->age_ms = now_ms - sample->acquired_ms;
  }
  return samples[feeder_index].status;
}
