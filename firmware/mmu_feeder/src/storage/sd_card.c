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

enum {
  /* Bytes per logical block used by the card and the filesystem. */
  SD_BLOCK_SIZE = 512u,
  /* Bound byte polls for a command or write-data response. */
  SD_RESPONSE_ATTEMPTS = 16u,
  /* Bound CMD0 retries during entry into SPI mode. */
  SD_RESET_ATTEMPTS = 10u,
  /* Bound ACMD41 retries while the card powers up. */
  SD_READY_ATTEMPTS = 150u,
  /* Bound programming busy checks across calls to the SD service. */
  SD_WRITE_BUSY_POLLS = 100u,
  /* Bound byte polls while waiting for a read-data start token. */
  SD_READ_TOKEN_POLLS = 0xFFFFu,
  /* Send 80 clocks with chip select inactive before the first command. */
  SD_STARTUP_CLOCK_BYTES = 10u,
  /* Clock the card while holding the controller data output high. */
  SD_IDLE_BYTE = 0xFFu,
  /* Set the host transmission bit. The preceding start bit is zero. */
  SD_COMMAND_PREFIX = 0x40u,
  /* An R1 response has its most significant bit clear. */
  SD_R1_NOT_RESPONSE = 0x80u,
  /* R1 has no error bits set and the card is out of idle. */
  SD_R1_READY = 0u,
  /* R1 reports that the card is still in idle state. */
  SD_R1_IDLE = 1u,
  /* R1 reports idle and illegal command, as older cards can do for CMD8. */
  SD_R1_IDLE_ILLEGAL_COMMAND = 0x05u,
  /* CMD0 resets the card and enters SPI mode when selected. */
  SD_CMD_GO_IDLE = 0u,
  /* CMD8 checks the voltage code and echoes a test pattern. */
  SD_CMD_SEND_INTERFACE_CONDITION = 8u,
  /* CMD13 returns R1 plus a second status byte after programming. */
  SD_CMD_SEND_STATUS = 13u,
  /* CMD16 sets the block length for standard-capacity cards. */
  SD_CMD_SET_BLOCK_LENGTH = 16u,
  /* CMD17 reads one block. */
  SD_CMD_READ_SINGLE_BLOCK = 17u,
  /* CMD24 writes one block. */
  SD_CMD_WRITE_SINGLE_BLOCK = 24u,
  /* ACMD41 requests initialization after the CMD55 application prefix. */
  SD_ACMD_SEND_OPERATING_CONDITION = 41u,
  /* CMD55 marks the following command as an application command. */
  SD_CMD_APP_PREFIX = 55u,
  /* CMD58 reads the four-byte operating conditions register (OCR). */
  SD_CMD_READ_OCR = 58u,
  /* Required CRC7 check bits and end bit for CMD0 with a zero argument. */
  SD_CMD0_CRC_END = 0x95u,
  /* Required CRC7 check bits and end bit for the chosen CMD8 argument. */
  SD_CMD8_CRC_END = 0x87u,
  /* End bit with placeholder CRC where SPI command CRC checking is disabled. */
  SD_COMMAND_END_BIT = 1u,
  /* Voltage code for 2.7 to 3.6 V followed by the 0xAA check pattern. */
  SD_CMD8_TEST_ARGUMENT = 0x1AAu,
  /* Select the low twelve reply bits containing voltage code and pattern. */
  SD_CMD8_ECHO_MASK = 0xFFFu,
  /* Start token for a single-block read or write. */
  SD_DATA_START_TOKEN = 0xFEu,
  /* Select the zero start bit and one end bit of a write-data response. */
  SD_WRITE_REPLY_FRAME_MASK = 0x11u,
  /* Expected start and end bit values after applying the response mask. */
  SD_WRITE_REPLY_FRAME_BITS = 1u,
  /* Select the framing and three status bits in the data-response token. */
  SD_WRITE_REPLY_TOKEN_MASK = 0x1Fu,
  /* Data-response token indicating that the card accepted the block. */
  SD_WRITE_REPLY_ACCEPTED = 0x05u,
  /* The second CMD13 status byte has no error bits set. */
  SD_STATUS_OK = 0u,
  /* ACMD41 argument bit advertising that the host accepts block addresses. */
  SD_HOST_SUPPORTS_HIGH_CAPACITY = 1u << 30u,
};

/* Startup sends clocks, resets the card, checks its version and waits for
 * power-up. The final state reads the voltage and capacity information.
 */
typedef enum {
  SD_INIT_CLOCKS,
  SD_INIT_RESET,
  SD_INIT_CHECK_VOLTAGE,
  SD_INIT_WAIT_READY,
  SD_INIT_READ_OCR,
} sd_initialization_step_t;

/* OCR is the operating conditions register returned by CMD58. Inspect its
 * startup-complete bit, capacity flag and voltage-window bits for 3.3 V.
 */
#define SD_OCR_POWER_UP (1u << 31u)
#define SD_OCR_HIGH_CAPACITY (1u << 30u)
#define SD_OCR_3V3 (3u << 20u)

static sd_card_state_t state;
/* Each service call advances at most one initialization step. */
static sd_initialization_step_t initialization_step;
static bool high_capacity;
static bool version_two;
static uint8_t initialization_attempts;
static uint8_t write_polls;
static sd_write_state_t write_state;

/* Construct the six-byte command frame from its index, a four-byte argument
 * sent high byte first, and a CRC/end byte.
 */
static uint8_t command(uint8_t index, uint32_t argument, uint8_t crc) {
  /* Select the card and clock one idle byte before sending the frame. */
  uint8_t response = SD_IDLE_BYTE;
  gpio_write(BOARD_SD_CHIP_SELECT_PIN, false);
  (void)spi_transfer(SD_IDLE_BYTE);
  (void)spi_transfer((uint8_t)(SD_COMMAND_PREFIX | index));
  (void)spi_transfer((uint8_t)(argument >> 24u));
  (void)spi_transfer((uint8_t)(argument >> 16u));
  (void)spi_transfer((uint8_t)(argument >> 8u));
  (void)spi_transfer((uint8_t)argument);
  (void)spi_transfer(crc);
  /* Poll for an R1 response. Its top bit is zero, unlike the idle value
   * 0xFF. Leave the card selected so callers can read any follow-up bytes.
   */
  for (uint8_t attempt = 0u; attempt < SD_RESPONSE_ATTEMPTS; attempt++) {
    response = spi_transfer(SD_IDLE_BYTE);
    if ((response & SD_R1_NOT_RESPONSE) == 0u) {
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
  (void)spi_transfer(SD_IDLE_BYTE);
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
  initialization_step = SD_INIT_CLOCKS;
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
    if (spi_transfer(SD_IDLE_BYTE) == SD_IDLE_BYTE) {
      deselect();
      response = command(SD_CMD_SEND_STATUS, 0u, SD_COMMAND_END_BIT);
      uint8_t status = spi_transfer(SD_IDLE_BYTE);
      deselect();
      write_state = (response == SD_R1_READY && status == SD_STATUS_OK) ? SD_WRITE_DONE
                                                     : SD_WRITE_ERROR;
    } else if (++write_polls == SD_WRITE_BUSY_POLLS) {
      deselect();
      state = SD_CARD_ERROR;
      write_state = SD_WRITE_ERROR;
    }
    return;
  }
  /* Initialization only owns the bus while the card is starting. */
  if (state != SD_CARD_INITIALIZING) {
    return;
  }
  /* Supply 80 startup clocks with the card deselected before sending its
   * first command.
   */
  if (initialization_step == SD_INIT_CLOCKS) {
    for (uint8_t index = 0u; index < SD_STARTUP_CLOCK_BYTES; index++) {
      (void)spi_transfer(SD_IDLE_BYTE);
    }
    initialization_step = SD_INIT_RESET;
    return;
  }
  /* CMD0 resets the card and selects SPI mode. An R1 value of one indicates
   * idle.
   */
  if (initialization_step == SD_INIT_RESET) {
    response = command(SD_CMD_GO_IDLE, 0u, SD_CMD0_CRC_END);
    deselect();
    if (response == SD_R1_IDLE) {
      initialization_attempts = 0u;
      initialization_step = SD_INIT_CHECK_VOLTAGE;
    } else if (++initialization_attempts == SD_RESET_ATTEMPTS) {
      state = SD_CARD_ERROR;
    }
    return;
  }
  /* CMD8 sends a voltage code and check pattern. A matching echo identifies
   * a version-two card. Older cards can report an illegal command.
   */
  if (initialization_step == SD_INIT_CHECK_VOLTAGE) {
    response = command(SD_CMD_SEND_INTERFACE_CONDITION, SD_CMD8_TEST_ARGUMENT, SD_CMD8_CRC_END);
    if (response == SD_R1_IDLE) {
      uint32_t reply = 0u;
      for (uint8_t index = 0u; index < 4u; index++) {
        reply = (reply << 8u) | spi_transfer(SD_IDLE_BYTE);
      }
      version_two = (reply & SD_CMD8_ECHO_MASK) == SD_CMD8_TEST_ARGUMENT;
      if (!version_two) {
        state = SD_CARD_ERROR;
      }
    } else if (response != SD_R1_IDLE_ILLEGAL_COMMAND) {
      state = SD_CARD_ERROR;
    }
    deselect();
    initialization_step = SD_INIT_WAIT_READY;
    return;
  }
  /* CMD55 prefixes application command ACMD41, which asks the card to finish
   * powering up and indicates whether the host supports high-capacity
   * addressing.
   */
  if (initialization_step == SD_INIT_WAIT_READY) {
    response = command(SD_CMD_APP_PREFIX, 0u, SD_COMMAND_END_BIT);
    deselect();
    if (response != SD_R1_IDLE) {
      state = SD_CARD_ERROR;
      return;
    }
    response = command(SD_ACMD_SEND_OPERATING_CONDITION,
                       version_two ? SD_HOST_SUPPORTS_HIGH_CAPACITY : 0u,
                       SD_COMMAND_END_BIT);
    deselect();
    if (response == SD_R1_READY) {
      initialization_step = SD_INIT_READ_OCR;
    } else if (response != SD_R1_IDLE || ++initialization_attempts == SD_READY_ATTEMPTS) {
      state = SD_CARD_ERROR;
    }
    return;
  }
  /* CMD58 reads the operating conditions register (OCR). Check power-up
   * completion and the supply-voltage range before choosing an address
   * format.
   */
  response = command(SD_CMD_READ_OCR, 0u, SD_COMMAND_END_BIT);
  uint32_t ocr = 0u;
  for (uint8_t index = 0u; index < 4u; ++index) {
    ocr = (ocr << 8u) | spi_transfer(SD_IDLE_BYTE);
  }
  deselect();
  if (response != SD_R1_READY || (ocr & SD_OCR_POWER_UP) == 0u ||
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
    response = command(SD_CMD_SET_BLOCK_LENGTH, SD_BLOCK_SIZE, SD_COMMAND_END_BIT);
    deselect();
    if (response != SD_R1_READY) {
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
  uint16_t timeout = SD_READ_TOKEN_POLLS;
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
  if (command(SD_CMD_READ_SINGLE_BLOCK,
              high_capacity ? block : block * SD_BLOCK_SIZE,
              SD_COMMAND_END_BIT) != SD_R1_READY) {
    deselect();
    return false;
  }
  /* Wait for the data-start token 0xFE with a finite attempt budget. A
   * different non-idle token or an exhausted budget fails the read.
   */
  uint8_t token;
  do {
    token = spi_transfer(SD_IDLE_BYTE);
  } while (token == SD_IDLE_BYTE && --timeout != 0u);
  if (token != SD_DATA_START_TOKEN) {
    deselect();
    return false;
  }
  /* Receive the full block and clock out both CRC bytes before deselecting.
   * The read currently discards the CRC.
   */
  for (uint16_t index = 0u; index < SD_BLOCK_SIZE; index++) {
    destination[index] = spi_transfer(SD_IDLE_BYTE);
  }
  (void)spi_transfer(SD_IDLE_BYTE);
  (void)spi_transfer(SD_IDLE_BYTE);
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
  if (command(SD_CMD_WRITE_SINGLE_BLOCK,
              high_capacity ? block : block * SD_BLOCK_SIZE,
              SD_COMMAND_END_BIT) != SD_R1_READY) {
    deselect();
    return false;
  }
  (void)spi_transfer(SD_IDLE_BYTE);
  (void)spi_transfer(SD_DATA_START_TOKEN);
  for (uint16_t index = 0u; index < SD_BLOCK_SIZE; ++index) {
    (void)spi_transfer(source[index]);
  }
  (void)spi_transfer(SD_IDLE_BYTE);
  (void)spi_transfer(SD_IDLE_BYTE);
  /* Decode the card's data-response token. Acceptance means programming has
   * begun, so leave the card selected for later busy polling.
   */
  for (uint8_t attempt = 0; attempt < SD_RESPONSE_ATTEMPTS; ++attempt) {
    uint8_t reply = spi_transfer(SD_IDLE_BYTE);
    if ((reply & SD_WRITE_REPLY_FRAME_MASK) == SD_WRITE_REPLY_FRAME_BITS) {
      if ((reply & SD_WRITE_REPLY_TOKEN_MASK) == SD_WRITE_REPLY_ACCEPTED) {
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
