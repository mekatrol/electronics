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
  LCD_PAGE_TOP_PIXEL = 1u, /* UC1701 page bytes start with the top pixel at bit 0. */
  LCD_PAGE_BOTTOM_PIXEL = 1u << 7u, /* Bit 7 draws the last pixel in an eight-pixel strip. */
  LCD_ARROW_LEFT_PIXEL = DISPLAY_WIDTH_PIXELS - DISPLAY_FONT_ADVANCE_PIXELS,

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

/* Marlin menu symbols use the rightmost cell. The public-domain Marlin6x12
 * symbols are fitted to the same seven-pixel height as the menu text.
 */
static const uint8_t next_arrow[DISPLAY_FONT_WIDTH_PIXELS] = {0x08u, 0x08u, 0x3Eu, 0x1Cu, 0x08u};
static const uint8_t back_arrow[DISPLAY_FONT_WIDTH_PIXELS] = {0x44u, 0x46u, 0x7Fu, 0x06u, 0x04u};

/* Position the UC1701 RAM address for one complete strip. Callers supply
 * on-screen pages in sequence and deselect the controller after writing.
 */
static void begin_page(uint8_t page) {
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

}

/* Scan only the visible cells and reserve the trailing cell for a symbol. */
static uint8_t text_width(const char *text, display_menu_arrow_t arrow) {
  uint8_t length = 0u;
  uint8_t const capacity = DISPLAY_TEXT_COLUMNS - (arrow != DISPLAY_ARROW_NONE);
  while (length < capacity && text[length] != '\0') {
    ++length;
  }
  return length * DISPLAY_FONT_ADVANCE_PIXELS;
}

/* Resolve one column inside a run of six-pixel character cells. */
static uint8_t text_pixels(const char *text, uint8_t width, uint8_t x) {
  uint8_t const glyph_column = x % DISPLAY_FONT_ADVANCE_PIXELS;
  if (x >= width || glyph_column >= DISPLAY_FONT_WIDTH_PIXELS) {
    return LCD_BLANK_COLUMN;
  }
  return display_font_column(text[x / DISPLAY_FONT_ADVANCE_PIXELS], glyph_column);
}

/* Build a column of a logical row before slicing it into the RAM page.
 * Text always starts two pixels from the row boundary, regardless of focus.
 */
static uint16_t menu_pixels(const display_menu_row_t *row, uint8_t width, uint8_t x) {
  enum {
    ROW_GLYPH_Y = 2u, /* Leave the rule pixel and a blank pixel above the glyph. */
    ROW_RULE_PIXEL = 1u, /* The top pixel of the logical row. */
    ROW_TITLE_MASK = (1u << DISPLAY_READOUT_ROW_HEIGHT) - 1u, /* Invert the first nine pixels. */
  };

  /* Get the label pixels or the navigation symbol in the reserved cell. */
  uint16_t pixels = text_pixels(row->text, width, x);
  if (row->arrow != DISPLAY_ARROW_NONE && x >= LCD_ARROW_LEFT_PIXEL &&
      x < LCD_ARROW_LEFT_PIXEL + DISPLAY_FONT_WIDTH_PIXELS) {
    const uint8_t *symbol = row->arrow == DISPLAY_ARROW_NEXT ? next_arrow : back_arrow;
    pixels = symbol[x - LCD_ARROW_LEFT_PIXEL];
  }

  /* Invert the title independently of selection. Menu rows leave a blank
   * pixel after the glyph so the next boundary rule cannot touch it.
   */
  pixels <<= ROW_GLYPH_Y;
  if (row->title) {
    pixels ^= ROW_TITLE_MASK;
  }
  if (row->rule) {
    pixels |= ROW_RULE_PIXEL;
  }
  return pixels;
}

void display_module_write_menu_page(uint8_t page, uint8_t offset, uint8_t row_height,
                                    const display_menu_row_t rows[2]) {
  /* The upper row starts at or above this page. After shifting its pixels
   * down to bit zero, append any pixels from the following row.
   */
  uint8_t const first_width = text_width(rows[0].text, rows[0].arrow);
  uint8_t const second_width = text_width(rows[1].text, rows[1].arrow);
  uint8_t const split = row_height - offset;
  begin_page(page);
  for (uint8_t x = 0u; x < DISPLAY_WIDTH_PIXELS; ++x) {
    uint16_t pixels = menu_pixels(&rows[0], first_width, x) >> offset;
    if (split < DISPLAY_PAGE_HEIGHT) {
      pixels |= (uint32_t)menu_pixels(&rows[1], second_width, x) << split;
    }
    /* The UC1701 accepts only the low eight pixels of the composed column. */
    display_write_data((uint8_t)pixels);
  }
  display_deselect();
}

void display_module_write_pixel_page(uint8_t page, const uint8_t pixels[DISPLAY_WIDTH_PIXELS]) {
  /* Overwrite the full strip so stale pixels disappear on a layout change. */
  begin_page(page);
  for (uint8_t x = 0u; x < DISPLAY_WIDTH_PIXELS; ++x) {
    display_write_data(pixels[x]);
  }
  display_deselect();
}

void display_module_write_dialog_page(uint8_t page, const char *text) {
  /* Center the text within the full-width frame. */
  uint8_t const width = text_width(text, DISPLAY_ARROW_NONE);
  uint8_t const left = (DISPLAY_WIDTH_PIXELS - width) / 2u;
  begin_page(page);
  for (uint8_t x = 0u; x < DISPLAY_WIDTH_PIXELS; ++x) {
    uint8_t pixels = x >= left ? text_pixels(text, width, x - left) : LCD_BLANK_COLUMN;

    /* Sides run through every page. Close the rectangle at the top and bottom. */
    if (x == 0u || x == DISPLAY_WIDTH_PIXELS - 1u) {
      pixels = LCD_FILLED_COLUMN;
    } else if (page == 0u) {
      pixels |= LCD_PAGE_TOP_PIXEL;
    } else if (page == DISPLAY_PAGE_COUNT - 1u) {
      pixels |= LCD_PAGE_BOTTOM_PIXEL;
    }
    display_write_data(pixels);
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
