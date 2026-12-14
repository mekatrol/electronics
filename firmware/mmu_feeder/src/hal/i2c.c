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
/* SI marks a hardware event that needs software attention. Clearing it lets
 * the controller proceed after software prepares the next action.
 */
enum {
  ACK = 1u << 2u,
  SI = 1u << 3u,
  STOP = 1u << 4u,
  START = 1u << 5u,
  ENABLE = 1u << 6u,
  TRANSFER_TIMEOUT_MS = 30u,
};

/* Keep buffer pointers and byte counts across polls. The caller owns the
 * buffers and must keep them valid until the transfer ends.
 */
static struct {
  const uint8_t *write_data;
  uint8_t *read_data;
  uint32_t started;
  uint8_t address;
  uint8_t write_remaining;
  uint8_t read_remaining;
  bool stopping;
  bool failed;
  i2c_result_t result;
} transfer;

/* Clear the previous controller state before enabling it for a fresh
 * transaction.
 */
static void enable_controller(void) {
  I2C_CONCLR = ENABLE | START | SI | ACK;
  I2C_CONSET = ENABLE;
}

void i2c_initialize(void) {
  const uint32_t sda = 2u * BOARD_I2C_SDA_PIN;
  const uint32_t scl = 2u * BOARD_I2C_SCL_PIN;
  const uint32_t pin_mask = (3u << sda) | (3u << scl);
  /* =|Power I2C1 and set both halves of the 100 kHz clock from the divided
   * CPU clock.
   */
  PCONP |= 1u << 19u;
  PCLKSEL1 &= ~(3u << 6u); /* I2C1 peripheral clock = core clock / 4. */
  I2C_SCLH = MMU_FEEDER_CORE_CLOCK_HZ / (4u * 2u * 100000u);
  I2C_SCLL = I2C_SCLH;
  /* Select open-drain pins, which pull the bus low or release it. External
   * pull-up resistors must bring both lines high. TODO: verify on hardware.
   */
  PINMODE0 = (PINMODE0 & ~pin_mask) | (2u << sda) | (2u << scl);
  PINMODE_OD0 |= (1u << BOARD_I2C_SDA_PIN) | (1u << BOARD_I2C_SCL_PIN);
  PINSEL0 = (PINSEL0 & ~pin_mask) | (3u << sda) | (3u << scl);
  enable_controller();
  transfer.result = I2C_DONE;
}

bool i2c_start(uint8_t address, const uint8_t *write_data, uint8_t write_length,
               uint8_t *read_data, uint8_t read_length, uint32_t now) {
  /* Refuse a new request until the old transfer and its STOP condition have
   * completed.
   */
  if (transfer.result == I2C_BUSY || (I2C_CONSET & STOP) != 0u) {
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
  I2C_CONSET = START;
  return true;
}

/* Request STOP and retain the final result until hardware has released the
 * bus.
 */
static void stop_transfer(bool failed) {
  transfer.failed = failed;
  transfer.stopping = true;
  I2C_CONSET = STOP;
}

i2c_result_t i2c_poll(uint32_t now) {
  if (transfer.result != I2C_BUSY) {
    return transfer.result;
  }
  /* The hardware clears STOP after sending it. Report completion only after
   * that point.
   */
  if (transfer.stopping && (I2C_CONSET & STOP) == 0u) {
    transfer.result = transfer.failed ? I2C_ERROR : I2C_DONE;
    return transfer.result;
  }
  /* Bound the lifetime of a transfer even if an expected event never
   * arrives. Re-enable the controller and tell the caller the transfer
   * failed.
   */
  if (now - transfer.started >= TRANSFER_TIMEOUT_MS) {
    enable_controller();
    transfer.result = I2C_ERROR;
    return I2C_ERROR;
  }
  /* Return promptly until the peripheral has an event ready for software.
   */
  if (transfer.stopping || (I2C_CONSET & SI) == 0u) {
    return I2C_BUSY;
  }

  switch (I2C_STAT) {
    case 0x08u: /* START */
    case 0x10u: /* Repeated START */
      /* The low bit of the address byte selects the direction. A register
       * read can first send a write address and then change direction with a
       * repeated START.
       */
      I2C_DAT = (transfer.address << 1u) | (transfer.write_remaining == 0u);
      I2C_CONCLR = START;
      break;
    case 0x18u: /* Address + write acknowledged */
    case 0x28u: /* Data acknowledged */
      /* Send the next byte while the device is acknowledging. When the
       * outbound bytes are exhausted, restart for a read or finish a write.
       */
      if (transfer.write_remaining > 0u) {
        I2C_DAT = *transfer.write_data++;
        --transfer.write_remaining;
      } else if (transfer.read_remaining > 0u) {
        I2C_CONSET = START;
      } else {
        stop_transfer(false);
      }
      break;
    /* Save an intermediate byte before choosing the acknowledgement for the
     * next one. The address-read event uses the same acknowledgement rule
     * without consuming data.
     */
    case 0x50u: /* Received a byte and returned ACK */
      *transfer.read_data++ = (uint8_t)I2C_DAT;
      --transfer.read_remaining;
      /* fall through */
    case 0x40u: /* Address + read acknowledged */
      /* Acknowledge intermediate bytes to request more data. NACK the final
       * byte so the device releases the data line for STOP.
       */
      if (transfer.read_remaining > 1u) {
        I2C_CONSET = ACK;
      } else {
        I2C_CONCLR = ACK;
      }
      break;
    /* The controller has already sent NACK for the last byte. Store that
     * byte before requesting STOP to release the bus.
     */
    case 0x58u: /* Received the last byte and returned NACK */
      *transfer.read_data = (uint8_t)I2C_DAT;
      stop_transfer(false);
      break;
    case 0x38u: /* Arbitration lost. The bus belongs to another master. */
      I2C_CONCLR = START | SI | ACK;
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
  I2C_CONCLR = SI;
  return I2C_BUSY;
}
