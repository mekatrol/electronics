/* The Mini 12864 LCD uses a UC1701 controller. Firmware sends settings and
 * pixel bytes over software-driven SPI. The controller stores pixels in
 * display RAM, organized as pages that contain eight vertical pixels per
 * column.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_pins.h"
#include "display.h"
#include "display_font.h"
#include "gpio.h"
#include "neopixel.h"

enum {
  /* Number of visible pixel columns to overwrite on each page refresh. */
  DISPLAY_WIDTH_PIXELS = 128u,
  /* Busy-wait iterations used for reset settling and the startup pixel test.
   * These are loop counts because interrupts are still masked at startup. */
  LCD_STARTUP_DELAY_ITERATIONS = 2000000u,
  /* Busy-wait iterations between data and clock transitions.
   * TODO: verify on hardware the resulting SPI timing. */
  LCD_BUS_DELAY_ITERATIONS = 12u,
  /* Number of clock pulses per command or pixel byte. */
  LCD_SERIAL_BYTE_BITS = 8u,
  /* Send the most significant bit first, then shift the next bit into place. */
  LCD_SERIAL_HIGH_BIT = 1u << 7u,
  /* Reset the UC1701 controller settings before setup. */
  LCD_SOFTWARE_RESET = 0xE2u,
  /* Map display row zero to the start of display RAM. */
  LCD_START_LINE_ZERO = 0x40u,
  /* Use normal mapping of RAM columns to segment outputs. */
  LCD_NORMAL_SEGMENT_ORDER = 0xA0u,
  /* Reverse mapping of RAM rows to common outputs. */
  LCD_REVERSE_COMMON_ORDER = 0xC8u,
  /* Use normal pixel polarity. */
  LCD_NORMAL_PIXELS = 0xA6u,
  /* Select the 1/9 LCD drive bias. */
  LCD_BIAS_ONE_NINTH = 0xA2u,
  /* Enable the internal booster, regulator and follower voltage circuits. */
  LCD_ENABLE_POWER_CIRCUITS = 0x2Fu,
  /* The following command byte selects the booster ratio. */
  LCD_SET_BOOSTER = 0xF8u,
  /* Parameter byte selecting the four-times booster ratio. */
  LCD_BOOSTER_TIMES_FOUR = 0x00u,
  /* Select the bring-up resistor ratio for the LCD operating voltage. */
  LCD_SET_RESISTOR_RATIO = 0x23u,
  /* The following command byte selects the electronic contrast setting. */
  LCD_SET_CONTRAST = 0x81u,
  /* Maximum contrast setting used during bring-up. TODO: verify on hardware. */
  LCD_BRINGUP_CONTRAST = 0x3Fu,
  /* The following command byte configures the indicator. */
  LCD_SET_INDICATOR = 0xACu,
  /* Parameter byte disabling the indicator. */
  LCD_INDICATOR_DISABLED = 0x00u,
  /* Enable the display output. */
  LCD_DISPLAY_ON = 0xAFu,
  /* Clear the upper part of the column address. */
  LCD_COLUMN_HIGH_ZERO = 0x10u,
  /* Clear the lower part of the column address. */
  LCD_COLUMN_LOW_ZERO = 0x00u,
  /* Combine with the RAM page index to select the row of pixel bytes. */
  LCD_SELECT_PAGE = 0xB0u,
  /* Show all pixels regardless of display RAM during the startup test. */
  LCD_ALL_PIXELS_ON = 0xA5u,
  /* Return to the pixels stored in RAM after the startup test. */
  LCD_SHOW_DISPLAY_RAM = 0xA4u,
  /* Pixel byte with every row off, used outside glyphs. */
  LCD_BLANK_COLUMN = 0u,
  /* Pixel byte with every row on, used for inverted backgrounds. */
  LCD_FILLED_COLUMN = 0xFFu,
  /* Send one RGB value to each of the three LEDs in the panel chain. */
  LCD_RGB_LED_COUNT = 3u,
};

static void display_delay(void) {
  /*
   * This startup-only busy wait lets the controller settle during reset and
   * keeps the all-pixels test visible. Startup still has interrupts masked,
   * so the millisecond tick cannot be used here.
   */
  for (volatile uint32_t count = 0u; count < LCD_STARTUP_DELAY_ITERATIONS; count++) {
    __asm volatile("nop");
  }
}

/* Allow brief settling time between changes to data and clock. TODO: verify
 * on hardware the SPI edge timing.
 */
static void display_bus_delay(void) {
  for (volatile uint32_t count = 0u; count < LCD_BUS_DELAY_ITERATIONS; count++) {
    __asm volatile("nop");
  }
}

/* Chip select is active low. Set the idle clock before selecting the LCD so
 * the change is outside the transaction.
 */
static void display_select(void) {
  /* Establish the mode-3 idle level before asserting CS. */
  gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, true);
  gpio_write(BOARD_DISPLAY_CHIP_SELECT_PIN, false);
}

/* Raise chip select before lowering the clock so the LCD ignores the return
 * to the idle level used elsewhere.
 */
static void display_deselect(void) {
  gpio_write(BOARD_DISPLAY_CHIP_SELECT_PIN, true);
  /* Return the shared EXP clock to its mode-0 idle level. */
  gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
}

static void display_write_selected_byte(bool is_data, uint8_t value) {
  /* The data/command pin tells the LCD whether the following byte changes a
   * controller setting or writes pixel data.
   */
  gpio_write(BOARD_DISPLAY_DATA_COMMAND_PIN, is_data);

  /* Use the panel driver's mode-3 sequence. Clock idles high and the LCD
   * samples on the rising edge. TODO: verify on hardware. */
  /* Send the most significant bit first. MOSI is the controller-to-LCD data
   * line. Drive it while the clock is low before raising the clock.
   */
  for (uint32_t bit = 0u; bit < LCD_SERIAL_BYTE_BITS; bit++) {
    bool const high = (value & LCD_SERIAL_HIGH_BIT) != 0u;

    gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
    display_bus_delay();
    gpio_write(BOARD_DISPLAY_SPI_MOSI_PIN, high);
    display_bus_delay();
    gpio_write(BOARD_DISPLAY_SPI_CLOCK_PIN, true);
    display_bus_delay();
    value <<= 1u;
  }
}

/* Pixel bytes use the data pin level while retaining the existing chip
 * selection.
 */
static void display_write_data(uint8_t data) {
  display_write_selected_byte(true, data);
}

void display_module_write_text_page(uint8_t page, const char *text,
                                    bool inverted) {
  uint32_t current_column = 0u;
  size_t text_length = 0u;

  /* Reject off-screen pages and bound the string scan to the number of cells
   * that fit across the LCD.
   */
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
  /* During refresh, restore start line, horizontal and vertical scan
   * directions, normal pixel polarity and LCD bias.
   */
  display_write_selected_byte(false, LCD_START_LINE_ZERO);
  display_write_selected_byte(false, LCD_NORMAL_SEGMENT_ORDER);
  display_write_selected_byte(false, LCD_REVERSE_COMMON_ORDER);
  display_write_selected_byte(false, LCD_NORMAL_PIXELS);
  display_write_selected_byte(false, LCD_BIAS_ONE_NINTH);
  /* Restore the internal voltage circuits, booster and resistor ratio needed
   * to drive the glass. Disable the indicator and enable the display.
   */
  display_write_selected_byte(false, LCD_ENABLE_POWER_CIRCUITS);
  display_write_selected_byte(false, LCD_SET_BOOSTER);
  display_write_selected_byte(false, LCD_BOOSTER_TIMES_FOUR);
  display_write_selected_byte(false, LCD_SET_RESISTOR_RATIO);
  display_write_selected_byte(false, LCD_SET_INDICATOR);
  display_write_selected_byte(false, LCD_INDICATOR_DISABLED);
  display_write_selected_byte(false, LCD_DISPLAY_ON);
  /* Set the controller's RAM page and both parts of the column address so
   * pixel bytes begin at column zero.
   */
  display_write_selected_byte(false, LCD_COLUMN_HIGH_ZERO);
  display_write_selected_byte(false, (uint8_t)(LCD_SELECT_PAGE | page));
  display_write_selected_byte(false, LCD_COLUMN_LOW_ZERO);

  /* A glyph supplies five pixel columns and a blank space follows. Write
   * every panel column so old text is erased. Invert both background and
   * glyph for selection highlighting.
   */
  while (current_column < DISPLAY_WIDTH_PIXELS) {
    uint8_t output = inverted ? LCD_FILLED_COLUMN : LCD_BLANK_COLUMN;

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
  /* Keep the LCD deselected while preparing its clock and data lines, and
   * hold it in hardware reset until the pins are ready.
   */
  gpio_configure_output(BOARD_DISPLAY_CHIP_SELECT_PIN, true);
  gpio_configure_output(BOARD_DISPLAY_DATA_COMMAND_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_RESET_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_SPI_CLOCK_PIN, false);
  gpio_configure_output(BOARD_DISPLAY_SPI_MOSI_PIN, false);

  /* Delay before releasing reset and again before the first command so the
   * controller has time to settle.
   */
  display_delay();
  gpio_write(BOARD_DISPLAY_RESET_PIN, true);
  display_delay();

  /*
   * UC1701 initialization sequence. Keep CS
   * asserted across the complete command sequence.
   */
  display_select();
  /* Reset the controller and choose where reading the display RAM begins and
   * which direction its rows and columns are scanned.
   */
  display_write_selected_byte(false, LCD_SOFTWARE_RESET);
  display_write_selected_byte(false, LCD_START_LINE_ZERO);
  display_write_selected_byte(false, LCD_NORMAL_SEGMENT_ORDER);
  display_write_selected_byte(false, LCD_REVERSE_COMMON_ORDER);
  display_write_selected_byte(false, LCD_NORMAL_PIXELS);
  display_write_selected_byte(false, LCD_BIAS_ONE_NINTH);
  /* Set the internal power and drive-voltage controls. The contrast command
   * adjusts LCD drive voltage during bring-up. TODO: verify on hardware the
   * contrast and orientation.
   */
  display_write_selected_byte(false, LCD_ENABLE_POWER_CIRCUITS);
  display_write_selected_byte(false, LCD_SET_BOOSTER);
  display_write_selected_byte(false, LCD_BOOSTER_TIMES_FOUR); /* 4x booster ratio. */
  display_write_selected_byte(false, LCD_SET_RESISTOR_RATIO);
  display_write_selected_byte(false, LCD_SET_CONTRAST);
  display_write_selected_byte(false, LCD_BRINGUP_CONTRAST);
  display_write_selected_byte(false, LCD_SET_INDICATOR);
  display_write_selected_byte(false, LCD_INDICATOR_DISABLED); /* Indicator disabled. */
  display_write_selected_byte(false, LCD_DISPLAY_ON);
  display_deselect();

  display_delay();
  display_select();
  /* Turn on all pixels briefly as a visual bring-up check, then return to
   * the image stored in display RAM.
   */
  display_write_selected_byte(false, LCD_ALL_PIXELS_ON);
  display_deselect();
  display_delay();
  display_delay();
  display_select();
  display_write_selected_byte(false, LCD_SHOW_DISPLAY_RAM);
  display_deselect();
  display_delay();

}

void display_module_set_backlight(uint8_t red, uint8_t green, uint8_t blue) {
  /* The initial sentinel is outside the 24-bit RGB range, ensuring that the
   * first color request is sent. Suppress duplicate frames because each
   * frame briefly masks interrupts.
   */
  static uint32_t applied_rgb = UINT32_MAX;
  uint32_t const rgb = ((uint32_t)red << 16u) | ((uint32_t)green << 8u) | blue;
  if (rgb != applied_rgb) {
    /* TODO: verify on hardware the NeoPixel timing during scheduler operation. */
    neopixel_write_rgb_chain(BOARD_DISPLAY_NEOPIXEL_DATA_PIN, red, green, blue, LCD_RGB_LED_COUNT);
    applied_rgb = rgb;
  }
}
