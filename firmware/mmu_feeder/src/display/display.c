#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_pins.h"
#include "display.h"
#include "display_font.h"
#include "gpio.h"
#include "neopixel.h"

#define DISPLAY_WIDTH_PIXELS (128u)

static void display_delay(void) {
  /*
   * This deliberately conservative busy wait is used only during Phase 1
   * initialization, before the Phase 2 monotonic timer exists.
   */
  for (volatile uint32_t count = 0u; count < 2000000u; count++) {
    __asm volatile("nop");
  }
}

static void display_bus_delay(void) {
  for (volatile uint32_t count = 0u; count < 12u; count++) {
    __asm volatile("nop");
  }
}

static void display_select(void) {
  /* Establish the mode-3 idle level before asserting CS. */
  gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, true);
  gpio_write(BOARD_DISPLAY_CHIP_SELECT_PIN, false);
}

static void display_deselect(void) {
  gpio_write(BOARD_DISPLAY_CHIP_SELECT_PIN, true);
  /* Return the shared EXP clock to its mode-0 idle level. */
  gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
}

static void display_write_selected_byte(bool is_data, uint8_t value) {
  gpio_write(BOARD_DISPLAY_DATA_COMMAND_PIN, is_data);

  /* BTT/FYSETC Mini 12864 requires software SPI mode 3. */
  for (uint32_t bit = 0u; bit < 8u; bit++) {
    bool const high = (value & 0x80u) != 0u;

    gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
    display_bus_delay();
    gpio_write(BOARD_DISPLAY_SPI_MOSI_PIN, high);
    display_bus_delay();
    gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, true);
    display_bus_delay();
    value <<= 1u;
  }
}

static void display_write_data(uint8_t data) {
  display_write_selected_byte(true, data);
}

void display_module_write_text_page(uint8_t page, const char *text,
                                    bool inverted) {
  uint32_t current_column = 0u;
  size_t text_length = 0u;

  if (page >= DISPLAY_PAGE_COUNT) {
    return;
  }
  while (text_length < DISPLAY_TEXT_COLUMNS && text[text_length] != '\0') {
    text_length++;
  }

  /*
   * Refresh the Mini 12864 data-start sequence. These modules need the
   * controller setup refreshed before each page, particularly after startup.
   */
  display_select();
  display_write_selected_byte(false, 0x40u);
  display_write_selected_byte(false, 0xA0u);
  display_write_selected_byte(false, 0xC8u);
  display_write_selected_byte(false, 0xA6u);
  display_write_selected_byte(false, 0xA2u);
  display_write_selected_byte(false, 0x2Fu);
  display_write_selected_byte(false, 0xF8u);
  display_write_selected_byte(false, 0x00u);
  display_write_selected_byte(false, 0x23u);
  display_write_selected_byte(false, 0xACu);
  display_write_selected_byte(false, 0x00u);
  display_write_selected_byte(false, 0xAFu);
  display_write_selected_byte(false, 0x10u);
  display_write_selected_byte(false, (uint8_t)(0xB0u | page));
  display_write_selected_byte(false, 0x00u);

  while (current_column < DISPLAY_WIDTH_PIXELS) {
    uint8_t output = inverted ? 0xFFu : 0x00u;

    uint32_t const character_index =
        current_column / DISPLAY_FONT_ADVANCE_PIXELS;
    uint32_t const glyph_column = current_column % DISPLAY_FONT_ADVANCE_PIXELS;

    if (character_index < text_length && glyph_column < DISPLAY_FONT_WIDTH_PIXELS) {
      uint8_t const glyph = display_font_column(text[character_index], glyph_column);
      output = inverted ? (uint8_t)~glyph : glyph;
    }

    display_write_data(output);
    current_column++;
  }

  display_deselect();
}

void display_module_initialize_hardware(void) {
  gpio_configure_output(BOARD_DISPLAY_CHIP_SELECT_PIN, true);
  gpio_configure_output(BOARD_DISPLAY_DATA_COMMAND_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_RESET_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_SPI_MOSI_PIN, false);

  display_delay();
  gpio_write(BOARD_DISPLAY_RESET_PIN, true);
  display_delay();

  /*
   * UC1701 initialization sequence. Keep CS
   * asserted across the complete command sequence.
   */
  display_select();
  display_write_selected_byte(false, 0xE2u); /* Software reset. */
  display_write_selected_byte(false, 0x40u); /* Start line zero. */
  display_write_selected_byte(false, 0xA0u); /* Normal ADC direction. */
  display_write_selected_byte(false, 0xC8u); /* Reverse common direction. */
  display_write_selected_byte(false, 0xA6u); /* Normal pixels. */
  display_write_selected_byte(false, 0xA2u); /* 1/9 bias. */
  display_write_selected_byte(false, 0x2Fu); /* Enable all power circuits. */
  display_write_selected_byte(false, 0xF8u); /* Booster ratio follows. */
  display_write_selected_byte(false, 0x00u); /* 4x booster ratio. */
  display_write_selected_byte(false, 0x23u); /* Large V0 resistor ratio. */
  display_write_selected_byte(false, 0x81u); /* Contrast follows. */
  display_write_selected_byte(false, 0x3Fu); /* Bring-up contrast maximum. */
  display_write_selected_byte(false, 0xACu); /* Indicator follows. */
  display_write_selected_byte(false, 0x00u); /* Indicator disabled. */
  display_write_selected_byte(false, 0xAFu); /* Display on. */
  display_deselect();

  display_delay();
  display_select();
  display_write_selected_byte(false, 0xA5u); /* All pixels on test. */
  display_deselect();
  display_delay();
  display_delay();
  display_select();
  display_write_selected_byte(false, 0xA4u); /* Return to display RAM. */
  display_deselect();
  display_delay();

}

void display_module_set_backlight(uint8_t red, uint8_t green, uint8_t blue) {
  static uint32_t applied_rgb = UINT32_MAX;
  uint32_t const rgb = ((uint32_t)red << 16u) | ((uint32_t)green << 8u) | blue;
  if (rgb != applied_rgb) {
    /* TODO: verify on hardware the NeoPixel timing during scheduler operation. */
    neopixel_write_rgb_chain(BOARD_DISPLAY_NEOPIXEL_DATA_PIN, red, green, blue, 3u);
    applied_rgb = rgb;
  }
}
