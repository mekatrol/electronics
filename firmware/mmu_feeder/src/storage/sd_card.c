/* The card stores data in 512-byte blocks. In SPI mode the controller
 * selects the card with a low chip-select level and provides clock pulses
 * even while receiving. Sending 0xFF supplies those pulses and leaves the
 * outbound data line high.
 */

#include <stdbool.h>
#include <stdint.h>

#include "board_pins.h"
#include "gpio.h"
#include "sd_card.h"
#include "spi.h"

#define SD_BLOCK_SIZE (512u)
#define SD_RESPONSE_ATTEMPTS (16u)
#define SD_RESET_ATTEMPTS (10u)
#define SD_READY_ATTEMPTS (150u)
/* OCR is the operating conditions register returned by CMD58. Inspect its
 * startup-complete bit, capacity flag and voltage-window bits for 3.3 V.
 */
#define SD_OCR_POWER_UP (1u << 31u)
#define SD_OCR_HIGH_CAPACITY (1u << 30u)
#define SD_OCR_3V3 (3u << 20u)

static sd_card_state_t state;
static uint8_t initialization_step;
static bool high_capacity;
static bool version_two;
static uint8_t initialization_attempts;
static uint8_t write_polls;
static sd_write_state_t write_state;

/* Construct the six-byte command frame from its index, a four-byte argument
 * sent high byte first, and a CRC/end byte.
 */
static uint8_t command(uint8_t index, uint32_t argument, uint8_t crc) {
  uint8_t response = 0xFFu;
  gpio_write(BOARD_SD_CHIP_SELECT_PIN, false);
  (void)spi_transfer(0xFFu);
  (void)spi_transfer((uint8_t)(0x40u | index));
  (void)spi_transfer((uint8_t)(argument >> 24u));
  (void)spi_transfer((uint8_t)(argument >> 16u));
  (void)spi_transfer((uint8_t)(argument >> 8u));
  (void)spi_transfer((uint8_t)argument);
  (void)spi_transfer(crc);
  /* Poll for an R1 response. Its top bit is zero, unlike the idle value
   * 0xFF. Leave the card selected so callers can read any follow-up bytes.
   */
  for (uint8_t attempt = 0u; attempt < SD_RESPONSE_ATTEMPTS; attempt++) {
    response = spi_transfer(0xFFu);
    if ((response & 0x80u) == 0u) {
      break;
    }
  }
  return response;
}

/* Release chip select and provide eight extra clocks so the card can release
 * the data line.
 */
static void deselect(void) {
  gpio_write(BOARD_SD_CHIP_SELECT_PIN, true);
  (void)spi_transfer(0xFFu);
}

/* Set chip select inactive, configure the detect input and restore the slow
 * startup clock. Reset software state for the cooperative initialization
 * steps.
 */
void sd_card_initialize(void) {
  gpio_configure_output(BOARD_SD_CHIP_SELECT_PIN, true);
  gpio_configure_input(BOARD_SD_DETECT_PIN, true);
  spi_initialize_sd();
  state = SD_CARD_INITIALIZING;
  initialization_step = 0u;
  initialization_attempts = 0u;
  write_state = SD_WRITE_IDLE;
  high_capacity = false;
  version_two = false;
}

void sd_card_service(void) {
  uint8_t response;
  /* The card holds its output low while programming. Once it returns 0xFF,
   * CMD13 asks for final status. Bound the wait across service calls.
   */
  if (write_state == SD_WRITE_BUSY) {
    if (spi_transfer(0xFFu) == 0xFFu) {
      deselect();
      response = command(13u, 0u, 0x01u);
      uint8_t status = spi_transfer(0xFFu);
      deselect();
      write_state = (response == 0u && status == 0u) ? SD_WRITE_DONE
                                                     : SD_WRITE_ERROR;
    } else if (++write_polls == 100u) {
      deselect();
      state = SD_CARD_ERROR;
      write_state = SD_WRITE_ERROR;
    }
    return;
  }
  if (state != SD_CARD_INITIALIZING) {
    return;
  }
  /* Supply 80 startup clocks with the card deselected before sending its
   * first command.
   */
  if (initialization_step == 0u) {
    for (uint8_t index = 0u; index < 10u; index++) {
      (void)spi_transfer(0xFFu);
    }
    initialization_step++;
    return;
  }
  /* CMD0 resets the card and selects SPI mode. An R1 value of one indicates
   * idle.
   */
  if (initialization_step == 1u) {
    response = command(0u, 0u, 0x95u);
    deselect();
    if (response == 1u) {
      initialization_attempts = 0u;
      initialization_step++;
    } else if (++initialization_attempts == SD_RESET_ATTEMPTS) {
      state = SD_CARD_ERROR;
    }
    return;
  }
  /* CMD8 sends a voltage code and check pattern. A matching echo identifies
   * a version-two card. Older cards can report an illegal command.
   */
  if (initialization_step == 2u) {
    response = command(8u, 0x1AAu, 0x87u);
    if (response == 1u) {
      uint32_t reply = 0u;
      for (uint8_t index = 0u; index < 4u; index++) {
        reply = (reply << 8u) | spi_transfer(0xFFu);
      }
      version_two = (reply & 0xFFFu) == 0x1AAu;
      if (!version_two) {
        state = SD_CARD_ERROR;
      }
    } else if (response != 0x05u) {
      state = SD_CARD_ERROR;
    }
    deselect();
    initialization_step++;
    return;
  }
  /* CMD55 prefixes application command ACMD41, which asks the card to finish
   * powering up and indicates whether the host supports high-capacity
   * addressing.
   */
  if (initialization_step == 3u) {
    response = command(55u, 0u, 0x01u);
    deselect();
    if (response != 1u) {
      state = SD_CARD_ERROR;
      return;
    }
    response = command(41u, version_two ? SD_OCR_HIGH_CAPACITY : 0u, 0x01u);
    deselect();
    if (response == 0u) {
      initialization_step++;
    } else if (response != 1u || ++initialization_attempts == SD_READY_ATTEMPTS) {
      state = SD_CARD_ERROR;
    }
    return;
  }
  /* CMD58 reads the operating conditions register (OCR). Check power-up
   * completion and the supply-voltage range before choosing an address
   * format.
   */
  response = command(58u, 0u, 0x01u);
  uint32_t ocr = 0u;
  for (uint8_t index = 0u; index < 4u; ++index) {
    ocr = (ocr << 8u) | spi_transfer(0xFFu);
  }
  deselect();
  if (response != 0u || (ocr & SD_OCR_POWER_UP) == 0u ||
      (ocr & SD_OCR_3V3) == 0u) {
    state = SD_CARD_ERROR;
    return;
  }
  high_capacity = version_two && (ocr & SD_OCR_HIGH_CAPACITY) != 0u;
  /* Standard-capacity cards address data by byte, and CMD16 requests
   * 512-byte transfers. High-capacity cards already use 512-byte block
   * addresses.
   */
  if (!high_capacity) {
    response = command(16u, SD_BLOCK_SIZE, 0x01u);
    deselect();
    if (response != 0u) {
      state = SD_CARD_ERROR;
      return;
    }
  }
  /* Raise the clock only after the card is ready for ordinary commands.
   */
  spi_set_slow(false);
  state = SD_CARD_READY;
}

/* Expose initialization state to callers such as the settings service.
 */
sd_card_state_t sd_card_state(void) { return state; }

bool sd_card_read_block(uint32_t block, uint8_t *destination) {
  uint16_t timeout = 0xFFFFu;
  /* Reject a read during programming and guard against overflow when
   * translating a block index to a byte address.
   */
  if (state != SD_CARD_READY || write_state == SD_WRITE_BUSY ||
      (!high_capacity && block > UINT32_MAX / SD_BLOCK_SIZE)) {
    return false;
  }
  /* CMD17 requests one block. Continue only if the card accepted the
   * command.
   */
  if (command(17u, high_capacity ? block : block * SD_BLOCK_SIZE, 0x01u) !=
      0u) {
    deselect();
    return false;
  }
  /* Wait for the data-start token 0xFE with a finite attempt budget. A
   * different non-idle token or an exhausted budget fails the read.
   */
  uint8_t token;
  do {
    token = spi_transfer(0xFFu);
  } while (token == 0xFFu && --timeout != 0u);
  if (token != 0xFEu) {
    deselect();
    return false;
  }
  /* Receive the full block and clock out both CRC bytes before deselecting.
   * The read currently discards the CRC.
   */
  for (uint16_t index = 0u; index < SD_BLOCK_SIZE; index++) {
    destination[index] = spi_transfer(0xFFu);
  }
  (void)spi_transfer(0xFFu);
  (void)spi_transfer(0xFFu);
  deselect();
  return true;
}

/* Expose the asynchronous programming result after the write payload has
 * been sent.
 */
sd_write_state_t sd_card_write_state(void) { return write_state; }

bool sd_card_start_write(uint32_t block, const uint8_t *source) {
  /* Apply the same readiness, exclusivity and address checks as for a read.
   */
  if (state != SD_CARD_READY || write_state == SD_WRITE_BUSY ||
      (!high_capacity && block > UINT32_MAX / SD_BLOCK_SIZE)) {
    return false;
  }
  /* CMD24 accepts a single-block write. After acceptance send the start
   * token, payload and two placeholder CRC bytes.
   */
  if (command(24u, high_capacity ? block : block * SD_BLOCK_SIZE, 0x01u) != 0u) {
    deselect();
    return false;
  }
  (void)spi_transfer(0xFFu);
  (void)spi_transfer(0xFEu);
  for (uint16_t index = 0u; index < SD_BLOCK_SIZE; ++index) {
    (void)spi_transfer(source[index]);
  }
  (void)spi_transfer(0xFFu);
  (void)spi_transfer(0xFFu);
  /* Decode the card's data-response token. Acceptance means programming has
   * begun, so leave the card selected for later busy polling.
   */
  for (uint8_t attempt = 0; attempt < SD_RESPONSE_ATTEMPTS; ++attempt) {
    uint8_t reply = spi_transfer(0xFFu);
    if ((reply & 0x11u) == 0x01u) {
      if ((reply & 0x1Fu) == 0x05u) {
        write_polls = 0u;
        write_state = SD_WRITE_BUSY;
        return true;
      }
      break;
    }
  }
  deselect();
  return false;
}
