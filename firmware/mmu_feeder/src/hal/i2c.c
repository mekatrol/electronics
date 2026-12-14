/* I2C moves bytes over shared data (SDA) and clock (SCL) lines. The
 * controller addresses a device, then writes or reads bytes. A receiver
 * acknowledges each byte with ACK or signals the end of a read with NACK.
 * This driver advances a single transfer in foreground polls.
 */

#include "board_pins.h"
#include "clock.h"
#include "i2c.h"

#define REG(address) (*(volatile uint32_t *)(address))
#define PCONP REG(0x400FC0C4u)
#define PCLKSEL1 REG(0x400FC1ACu)
#define PINSEL0 REG(0x4002C000u)
#define PINMODE0 REG(0x4002C040u)
#define PINMODE_OD0 REG(0x4002C068u)
#define I2C_CONSET REG(0x4005C000u)
#define I2C_STAT REG(0x4005C004u)
#define I2C_DAT REG(0x4005C008u)
#define I2C_SCLH REG(0x4005C010u)
#define I2C_SCLL REG(0x4005C014u)
#define I2C_CONCLR REG(0x4005C018u)

/* CONSET sets selected control bits and CONCLR clears selected bits. STAT
 * identifies the event, DAT carries a byte, and SCLH/SCLL specify the number
 * of peripheral clock cycles spent high and low on the bus clock.
 */
enum {
  /* Set to acknowledge the next received byte and request another byte.
   * Clear to send a negative acknowledgement (NACK) on the final byte. */
  I2C_ASSERT_ACK = 1u << 2u,
  /* The serial interrupt (SI) flag holds the controller at a bus event.
   * Poll this flag and clear it after selecting the next action. */
  I2C_EVENT_PENDING = 1u << 3u,
  /* Request the bus STOP condition. Hardware clears this bit once sent. */
  I2C_REQUEST_STOP = 1u << 4u,
  /* Request START, or repeated START when this controller owns the bus. */
  I2C_REQUEST_START = 1u << 5u,
  /* Enable the I2C peripheral after clearing its previous control state. */
  I2C_CONTROLLER_ENABLE = 1u << 6u,
  /* Limit elapsed time for an entire transaction, including STOP.
   * This is a firmware limit used to recover from a stalled bus event. */
  I2C_TRANSFER_TIMEOUT_MS = 30u,
  /* PCONP bit that supplies power to the I2C1 peripheral. */
  I2C1_POWER = 1u << 19u,
  /* Clear the two PCLKSEL1 bits for I2C1 to select core clock divided by four. */
  I2C1_CLOCK_FIELD = 3u << 6u,
  /* Core-to-peripheral clock divisor selected by the cleared field. */
  I2C1_CLOCK_DIVISOR = 4u,
  /* Target bus clock in hertz for Standard-mode I2C. */
  I2C_BUS_HZ = 100000u,
  /* Split each clock period equally between high and low. */
  I2C_CLOCK_PHASE_COUNT = 2u,
  /* PINSEL0 and PINMODE0 assign two configuration bits to each pin. */
  PIN_FIELD_BITS = 2u,
  /* Unshifted mask covering both configuration bits for one pin. */
  PIN_FIELD_MASK = 3u,
  /* Disable internal pull resistors because the bus uses external pull-ups. */
  PIN_MODE_NO_PULL = 2u,
  /* Select I2C1 on the board SDA (data) and SCL (clock) pins. */
  PIN_FUNCTION_I2C1 = 3u,
  /* Shift the seven-bit device address above the low read/write bit. */
  I2C_ADDRESS_SHIFT = 1u,
};

/* I2C_STAT codes reported while the serial interrupt flag is set. */
enum {
  /* START was transmitted. Send the address and direction next. */
  I2C_STATUS_START_SENT = 0x08u,
  /* Repeated START was transmitted. Send the address in the new direction. */
  I2C_STATUS_RESTART_SENT = 0x10u,
  /* The device acknowledged its address with the write direction. */
  I2C_STATUS_WRITE_ADDRESS_ACKED = 0x18u,
  /* The device acknowledged an outgoing data byte. */
  I2C_STATUS_WRITE_DATA_ACKED = 0x28u,
  /* Another controller won arbitration and owns the bus. */
  I2C_STATUS_ARBITRATION_LOST = 0x38u,
  /* The device acknowledged its address with the read direction. */
  I2C_STATUS_READ_ADDRESS_ACKED = 0x40u,
  /* This controller received a byte and sent ACK to request more. */
  I2C_STATUS_READ_DATA_ACKED = 0x50u,
  /* This controller received a byte and sent NACK to end the read. */
  I2C_STATUS_READ_DATA_NACKED = 0x58u,
};

/* Keep buffer pointers and byte counts across polls. The caller owns the
 * buffers and must keep them valid until the transfer ends.
 */
static struct {
  /* Next outgoing byte in the caller-owned buffer. Advances as bytes are
   * loaded into the controller.
   */
  const uint8_t *write_data;
  /* Next destination in the caller-owned buffer. Advances as intermediate
   * bytes are stored.
   */
  uint8_t *read_data;
  /* Wrapping millisecond tick captured before requesting START. The
   * timeout uses elapsed time from this tick.
   */
  uint32_t started;
  /* Seven-bit device address before the driver appends the read or write
   * direction bit.
   */
  uint8_t address;
  /* Number of outgoing data bytes still to load into the controller,
   * excluding the address byte.
   */
  uint8_t write_remaining;
  /* Number of incoming data bytes still expected during the read. Used to
   * decide when to send the final negative acknowledgement.
   */
  uint8_t read_remaining;
  /* True after STOP is requested while the driver waits for hardware to
   * release the bus.
   */
  bool stopping;
  /* Outcome queued when requesting STOP. True if the transfer should
   * report an error once STOP completes.
   */
  bool failed;
  /* Status returned by polling. Remains I2C_BUSY while the transfer or its
   * STOP condition is in progress.
   */
  i2c_result_t result;
} transfer;

/* Clear the previous controller state before enabling it for a fresh
 * transaction.
 */
static void enable_controller(void) {
  I2C_CONCLR = I2C_CONTROLLER_ENABLE | I2C_REQUEST_START | I2C_EVENT_PENDING | I2C_ASSERT_ACK;
  I2C_CONSET = I2C_CONTROLLER_ENABLE;
}

void i2c_initialize(void) {
  /* Locate the two-bit fields for the board pins before changing them. */
  const uint32_t sda = PIN_FIELD_BITS * BOARD_I2C_SDA_PIN;
  const uint32_t scl = PIN_FIELD_BITS * BOARD_I2C_SCL_PIN;
  const uint32_t pin_mask = (PIN_FIELD_MASK << sda) | (PIN_FIELD_MASK << scl);
  /* Power I2C1 and set both halves of the 100 kHz clock from the divided
   * CPU clock.
   */
  PCONP |= I2C1_POWER;
  PCLKSEL1 &= ~I2C1_CLOCK_FIELD; /* I2C1 peripheral clock = core clock / 4. */
  I2C_SCLH = MMU_FEEDER_CORE_CLOCK_HZ / (I2C1_CLOCK_DIVISOR * I2C_CLOCK_PHASE_COUNT * I2C_BUS_HZ);
  I2C_SCLL = I2C_SCLH;
  /* Select open-drain pins, which pull the bus low or release it. External
   * pull-up resistors must bring both lines high. TODO: verify on hardware.
   */
  PINMODE0 = (PINMODE0 & ~pin_mask) | (PIN_MODE_NO_PULL << sda) | (PIN_MODE_NO_PULL << scl);
  PINMODE_OD0 |= (1u << BOARD_I2C_SDA_PIN) | (1u << BOARD_I2C_SCL_PIN);
  PINSEL0 = (PINSEL0 & ~pin_mask) | (PIN_FUNCTION_I2C1 << sda) | (PIN_FUNCTION_I2C1 << scl);
  enable_controller();
  transfer.result = I2C_DONE;
}

bool i2c_start(uint8_t address, const uint8_t *write_data, uint8_t write_length,
               uint8_t *read_data, uint8_t read_length, uint32_t now) {
  /* Refuse a new request until the old transfer and its STOP condition have
   * completed.
   */
  if (transfer.result == I2C_BUSY || (I2C_CONSET & I2C_REQUEST_STOP) != 0u) {
    return false;
  }
  /* Record the work before requesting START, the bus transition that begins
   * a transaction.
   */
  transfer.address = address;
  transfer.write_data = write_data;
  transfer.write_remaining = write_length;
  transfer.read_data = read_data;
  transfer.read_remaining = read_length;
  transfer.started = now;
  transfer.stopping = false;
  transfer.failed = false;
  transfer.result = I2C_BUSY;
  I2C_CONSET = I2C_REQUEST_START;
  return true;
}

/* Request STOP and retain the final result until hardware has released the
 * bus.
 */
static void stop_transfer(bool failed) {
  /* The next poll reports this result after the hardware clears STOP. */
  transfer.failed = failed;
  transfer.stopping = true;
  I2C_CONSET = I2C_REQUEST_STOP;
}

i2c_result_t i2c_poll(uint32_t now) {
  /* Leave the controller untouched when there is no active transfer. */
  if (transfer.result != I2C_BUSY) {
    return transfer.result;
  }
  /* The hardware clears STOP after sending it. Report completion only after
   * that point.
   */
  if (transfer.stopping && (I2C_CONSET & I2C_REQUEST_STOP) == 0u) {
    transfer.result = transfer.failed ? I2C_ERROR : I2C_DONE;
    return transfer.result;
  }
  /* Bound the lifetime of a transfer even if an expected event never
   * arrives. Re-enable the controller and tell the caller the transfer
   * failed.
   */
  if (now - transfer.started >= I2C_TRANSFER_TIMEOUT_MS) {
    enable_controller();
    transfer.result = I2C_ERROR;
    return I2C_ERROR;
  }
  /* Return promptly until the peripheral has an event ready for software.
   */
  if (transfer.stopping || (I2C_CONSET & I2C_EVENT_PENDING) == 0u) {
    return I2C_BUSY;
  }

  switch (I2C_STAT) {
    case I2C_STATUS_START_SENT:
    case I2C_STATUS_RESTART_SENT:
      /* The low bit of the address byte selects the direction. A register
       * read can first send a write address and then change direction with a
       * repeated START.
       */
      I2C_DAT = (transfer.address << I2C_ADDRESS_SHIFT) | (transfer.write_remaining == 0u);
      I2C_CONCLR = I2C_REQUEST_START;
      break;
    case I2C_STATUS_WRITE_ADDRESS_ACKED:
    case I2C_STATUS_WRITE_DATA_ACKED:
      /* Send the next byte while the device is acknowledging. When the
       * outbound bytes are exhausted, restart for a read or finish a write.
       */
      if (transfer.write_remaining > 0u) {
        I2C_DAT = *transfer.write_data++;
        --transfer.write_remaining;
      } else if (transfer.read_remaining > 0u) {
        I2C_CONSET = I2C_REQUEST_START;
      } else {
        stop_transfer(false);
      }
      break;
    /* Save an intermediate byte before choosing the acknowledgement for the
     * next one. The address-read event uses the same acknowledgement rule
     * without consuming data.
     */
    case I2C_STATUS_READ_DATA_ACKED:
      *transfer.read_data++ = (uint8_t)I2C_DAT;
      --transfer.read_remaining;
      /* fall through */
    case I2C_STATUS_READ_ADDRESS_ACKED:
      /* Acknowledge intermediate bytes to request more data. NACK the final
       * byte so the device releases the data line for STOP.
       */
      if (transfer.read_remaining > 1u) {
        I2C_CONSET = I2C_ASSERT_ACK;
      } else {
        I2C_CONCLR = I2C_ASSERT_ACK;
      }
      break;
    /* The controller has already sent NACK for the last byte. Store that
     * byte before requesting STOP to release the bus.
     */
    case I2C_STATUS_READ_DATA_NACKED:
      *transfer.read_data = (uint8_t)I2C_DAT;
      stop_transfer(false);
      break;
    case I2C_STATUS_ARBITRATION_LOST:
      /* Release the event without requesting STOP on a bus we lost. */
      I2C_CONCLR = I2C_REQUEST_START | I2C_EVENT_PENDING | I2C_ASSERT_ACK;
      transfer.result = I2C_ERROR;
      return I2C_ERROR;
    /* Treat unhandled bus or device responses as failures and request STOP.
     */
    default:
      stop_transfer(true);
      break;
  }
  /* Release the event hold so the hardware can carry out the action selected
   * above.
   */
  I2C_CONCLR = I2C_EVENT_PENDING;
  return I2C_BUSY;
}
