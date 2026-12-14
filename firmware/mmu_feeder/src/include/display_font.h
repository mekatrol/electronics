#ifndef DISPLAY_FONT_H
#define DISPLAY_FONT_H

#include <stdint.h>

#define DISPLAY_FONT_WIDTH_PIXELS (5u)
#define DISPLAY_FONT_ADVANCE_PIXELS (6u)
#define DISPLAY_FONT_ICON_SPANNER "\x7f"

/* column must be less than DISPLAY_FONT_WIDTH_PIXELS. */
uint8_t display_font_column(char character, uint32_t column);

#endif
