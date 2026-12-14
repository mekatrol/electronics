/* LCD and backlight operations for the directly attached Mini 12864. Each
 * LCD page is an eight-pixel-high strip. Text inversion reverses lit and
 * unlit pixels across the strip for selection highlighting.
 */

#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#define DISPLAY_PAGE_COUNT 8u
#define DISPLAY_TEXT_COLUMNS 21u

/*
 * Interface for the Mini 12864 panel attached directly to the SKR 1.4 Turbo.
 * The module has no MCU, startup code, linker script, scheduler, or separate
 * firmware image.
 */
void display_module_initialize_hardware(void);

/* Write one page of text to the LCD. */
void display_module_write_text_page(uint8_t page, const char *text,
                                    bool inverted);

/* Update the panel NeoPixels if their RGB value has changed. */
void display_module_set_backlight(uint8_t red, uint8_t green, uint8_t blue);

#endif
