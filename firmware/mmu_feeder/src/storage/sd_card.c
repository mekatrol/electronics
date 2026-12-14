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
  for (uint8_t attempt = 0u; attempt < SD_RESPONSE_ATTEMPTS; attempt++) {
    response = spi_transfer(0xFFu);
    if ((response & 0x80u) == 0u) {
      break;
    }
  }
  return response;
}

static void deselect(void) {
  gpio_write(BOARD_SD_CHIP_SELECT_PIN, true);
  (void)spi_transfer(0xFFu);
}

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
  if (initialization_step == 0u) {
    for (uint8_t index = 0u; index < 10u; index++) {
      (void)spi_transfer(0xFFu);
    }
    initialization_step++;
    return;
  }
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
  if (!high_capacity) {
    response = command(16u, SD_BLOCK_SIZE, 0x01u);
    deselect();
    if (response != 0u) {
      state = SD_CARD_ERROR;
      return;
    }
  }
  spi_set_slow(false);
  state = SD_CARD_READY;
}

sd_card_state_t sd_card_state(void) { return state; }

bool sd_card_read_block(uint32_t block, uint8_t *destination) {
  uint16_t timeout = 0xFFFFu;
  if (state != SD_CARD_READY || write_state == SD_WRITE_BUSY ||
      (!high_capacity && block > UINT32_MAX / SD_BLOCK_SIZE)) {
    return false;
  }
  if (command(17u, high_capacity ? block : block * SD_BLOCK_SIZE, 0x01u) !=
      0u) {
    deselect();
    return false;
  }
  uint8_t token;
  do {
    token = spi_transfer(0xFFu);
  } while (token == 0xFFu && --timeout != 0u);
  if (token != 0xFEu) {
    deselect();
    return false;
  }
  for (uint16_t index = 0u; index < SD_BLOCK_SIZE; index++) {
    destination[index] = spi_transfer(0xFFu);
  }
  (void)spi_transfer(0xFFu);
  (void)spi_transfer(0xFFu);
  deselect();
  return true;
}

sd_write_state_t sd_card_write_state(void) { return write_state; }

bool sd_card_start_write(uint32_t block, const uint8_t *source) {
  if (state != SD_CARD_READY || write_state == SD_WRITE_BUSY ||
      (!high_capacity && block > UINT32_MAX / SD_BLOCK_SIZE)) {
    return false;
  }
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
