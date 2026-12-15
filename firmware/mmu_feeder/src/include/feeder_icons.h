/* Monochrome home artwork shared by the firmware and host renderer tests.
 * The arrays use [row][column] in screen order, with 1 for a drawn pixel.
 */

#ifndef FEEDER_ICONS_H
#define FEEDER_ICONS_H

#include "feeder_state.h"

enum {
  FEEDER_ICON_NUMBER_WIDTH = 5u, /* Pixel columns in a channel number. */
  FEEDER_ICON_NUMBER_HEIGHT = 7u, /* Pixel rows in a channel number. */
  FEEDER_ICON_SYMBOL_SIZE = 13u, /* Width and height in pixels of each symbol. */
};

typedef bool feeder_icon_number_t[FEEDER_ICON_NUMBER_HEIGHT][FEEDER_ICON_NUMBER_WIDTH];
typedef bool feeder_icon_symbol_t[FEEDER_ICON_SYMBOL_SIZE][FEEDER_ICON_SYMBOL_SIZE];

/* Number artwork is indexed by zero-based feeder channel. */
extern const feeder_icon_number_t feeder_icon_numbers[FEEDER_CHANNEL_COUNT];

/* State and Setup artwork all use the same square canvas. */
extern const feeder_icon_symbol_t feeder_icon_idle;
extern const feeder_icon_symbol_t feeder_icon_feed;
extern const feeder_icon_symbol_t feeder_icon_retract;
extern const feeder_icon_symbol_t feeder_icon_loaded; /* Filament present while stopped. */
extern const feeder_icon_symbol_t feeder_icon_unloaded;
extern const feeder_icon_symbol_t feeder_icon_setup;

#endif
