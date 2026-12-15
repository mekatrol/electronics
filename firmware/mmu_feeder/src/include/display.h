/* LCD and backlight operations for the directly attached Mini 12864. Each
 * LCD page is an eight-pixel-high strip. Text inversion reverses lit and
 * unlit pixels across the strip for titles.
 */

#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

enum {
  DISPLAY_WIDTH_PIXELS = 128u, /* Visible pixel columns across the Mini 12864. */
  DISPLAY_PAGE_COUNT = 8u, /* Number of UC1701 RAM pages in 64 pixels. */
  DISPLAY_PAGE_HEIGHT = 8u, /* Vertical pixels represented by one RAM byte. */
  DISPLAY_TEXT_COLUMNS = 21u, /* Six-pixel character cells across 128 pixels. */
  DISPLAY_MENU_ROW_HEIGHT = 10u, /* Seven glyph pixels, two blank pixels and a boundary. */
  DISPLAY_MENU_ROW_COUNT = 6u, /* Complete ten-pixel rows in the 64-pixel LCD. */
  DISPLAY_READOUT_ROW_HEIGHT = 9u, /* Compact rows for the live motor readout without selection. */
  DISPLAY_READOUT_ROW_COUNT = 7u, /* Title and six diagnostic rows. */
};

/*
 * Interface for the Mini 12864 panel attached directly to the SKR 1.4 Turbo.
 * The module has no MCU, startup code, linker script, scheduler, or separate
 * firmware image.
 */
void display_module_initialize_hardware(void);

/* Optional symbol at the right edge of a menu row. */
typedef enum {
  DISPLAY_ARROW_NONE,
  DISPLAY_ARROW_NEXT,
  DISPLAY_ARROW_BACK,
} display_menu_arrow_t;

/* A physical page intersects at most two logical rows. */
typedef struct {
  const char *text; /* Null-terminated label held by the caller during the write. */
  display_menu_arrow_t arrow; /* Optional navigation symbol in the final cell. */
  bool title; /* Invert the title band behind the glyphs. */
  bool rule; /* Draw a rule at the row boundary above its text. */
} display_menu_row_t;

/* Write two adjacent logical strips into the physical page. The offset is
 * the number of pixels from the start of the first menu row to the RAM page.
 */
void display_module_write_menu_page(uint8_t page, uint8_t offset, uint8_t row_height,
                                    const display_menu_row_t rows[2]);

/* Write a composed RAM page, with its top pixel in bit zero of each byte. */
void display_module_write_pixel_page(uint8_t page, const uint8_t pixels[DISPLAY_WIDTH_PIXELS]);

/* Write one strip of the full-screen status dialog with centered text. */
void display_module_write_dialog_page(uint8_t page, const char *text);

/* Update the panel NeoPixels if their RGB value has changed. */
void display_module_set_backlight(uint8_t red, uint8_t green, uint8_t blue);

#endif
