/* Compose the graphical Home screen in LCD pages from filament reports
 * and activation and motion sampled by the panel. Provide spool labels for feeder submenus.
 */
#include <stddef.h>

#include "feeder_home.h"
#include "feeder_icons.h"

static const char *const material_labels[FEEDER_MATERIAL_COUNT] = {
    "-",  "PLA",  "PETG", "ASA", "PC",  "PVB", "ABS",  "HIPS",
    "PP", "FLEX", "PA",   "PPS", "PPA", "PVA", "BVOH", "Misc",
};

static const char *const color_labels[FEEDER_COLOR_COUNT] = {
    "-",    "Black",  "White", "Gray",  "Red",   "Orange", "Yellow", "Green",
    "Blue", "Purple", "Pink",  "Brown", "Clear", "Multi",  "Other",
};

/* Look up the display label using a valid material enum value.
 */
const char *feeder_material_label(feeder_material_t material) {
  return material_labels[material];
}

/* Look up the display label using a valid color enum value.
 */
const char *feeder_color_label(feeder_color_t color) {
  return color_labels[color];
}

enum {
  HOME_COLUMNS = 3u, /* Tiles per grid row. */
  HOME_X_STEP = 42u, /* Pixels between tile origins horizontally. */
  HOME_Y_STEP = 32u, /* Pixels between tile origins vertically. */
  HOME_LEFT = 3u, /* Left margin in pixels. */
  HOME_TOP = 2u, /* Top margin in pixels. */
  HOME_WIDTH = 38u, /* Tile width including the focus frame, in pixels. */
  HOME_HEIGHT = 28u, /* Tile height including the focus frame, in pixels. */
  HOME_CORNER_INSET = 3u, /* Pixels trimmed from each end of a straight edge. */
  HOME_CORNER_DIAGONAL_SUM = 3u, /* Distances to the two edges sum to three along a corner. */
  HOME_NUMBER_X = 7u, /* Number's left offset within the tile, in pixels. */
  HOME_NUMBER_Y = 10u, /* Number's top offset within the tile, in pixels. */
  HOME_STATE_X = 18u, /* State symbol's left offset beside the number, in pixels. */
  HOME_SYMBOL_Y = 7u, /* State and gear top offset within the tile, in pixels. */
  HOME_DOT_X = HOME_STATE_X + FEEDER_ICON_SYMBOL_SIZE + 2u, /* Leave two blank columns to separate the dot from rotating arrows. */
  HOME_DOT_SIZE = 2u, /* Width and height in pixels for a readable status dot. */
  HOME_DOT_Y = HOME_SYMBOL_Y + FEEDER_ICON_SYMBOL_SIZE - HOME_DOT_SIZE, /* Align the dot with the bottom of the symbol. */
  HOME_SETUP_X = 12u, /* Gear's centered left offset within the tile, in pixels. */
  HOME_TILE_COUNT = FEEDER_CHANNEL_COUNT + 1u, /* Five feeders followed by Setup. */
};

/* Home preview artwork in feeder order, independent of controller state. */
static const feeder_icon_symbol_t *const emulated_icons[FEEDER_CHANNEL_COUNT] = {
    &feeder_icon_idle, &feeder_icon_unloaded, &feeder_icon_loaded,
    &feeder_icon_feed, &feeder_icon_retract,
};

/* Active motion takes precedence over stored filament presence. */
static const feeder_icon_symbol_t *state_icon(const feeder_controller_t *controller,
                                              uint8_t channel, int16_t servo_rate) {
  /* Prefer the feedback motion sampled by the panel. These signed STEP
   * rates use filament direction, independent of electrical DIR polarity.
   */
  if (servo_rate != 0) {
    return servo_rate > 0 ? &feeder_icon_feed : &feeder_icon_retract;
  }

  /* Otherwise use the logical operation, then the stored filament report. */
  switch (controller->channels[channel]) {
    case FEEDER_FEED:
    case FEEDER_LOAD_FILAMENT:
      return &feeder_icon_feed;
    case FEEDER_RETRACT:
    case FEEDER_UNLOAD_FILAMENT:
      return &feeder_icon_retract;
    default:
      /* With no active motion, show the reported presence. The hourglass
       * remains available for channels whose presence is unknown.
       */
      switch (controller->filament[channel].presence) {
        case FEEDER_FILAMENT_LOADED: return &feeder_icon_loaded;
        case FEEDER_FILAMENT_UNLOADED: return &feeder_icon_unloaded;
        default: return &feeder_icon_idle;
      }
  }
}

/* Sample a square bitmap after a clockwise rotation. Map the destination
 * back to its source coordinate so the artwork stays in one editable array.
 */
static bool symbol_pixel(const feeder_icon_symbol_t *symbol, uint8_t turn,
                         uint8_t x, uint8_t y) {
  enum {
    HOME_EAST = 1u, /* One clockwise quarter-turn from the source orientation. */
    HOME_SOUTH = 2u, /* Two clockwise quarter-turns. */
    HOME_WEST = 3u, /* Three clockwise quarter-turns. */
    HOME_SYMBOL_LAST = FEEDER_ICON_SYMBOL_SIZE - 1u, /* Last pixel index on each axis. */
  };

  /* Each quarter-turn swaps or mirrors axes around the center pixel. */
  switch (turn) {
    case HOME_EAST: return (*symbol)[HOME_SYMBOL_LAST - x][y];
    case HOME_SOUTH: return (*symbol)[HOME_SYMBOL_LAST - y][HOME_SYMBOL_LAST - x];
    case HOME_WEST: return (*symbol)[x][HOME_SYMBOL_LAST - y];
    default: return (*symbol)[y][x];
  }
}

/* Reflect coordinates toward the nearest edges so all four corners use
 * the same one-pixel outline. Join the inset straight edges diagonally.
 */
static bool focus_pixel(uint8_t x, uint8_t y) {
  uint8_t const right = HOME_WIDTH - 1u - x;
  uint8_t const bottom = HOME_HEIGHT - 1u - y;
  uint8_t const edge_x = x < right ? x : right;
  uint8_t const edge_y = y < bottom ? y : bottom;

  /* Draw the horizontal and vertical runs and the two inner corner pixels. */
  return (edge_y == 0u && edge_x >= HOME_CORNER_INSET) ||
         (edge_x == 0u && edge_y >= HOME_CORNER_INSET) ||
         (edge_x != 0u && edge_y != 0u && edge_x + edge_y == HOME_CORNER_DIAGONAL_SUM);
}

/* Resolve one pixel using coordinates relative to the tile. */
static bool tile_pixel(const feeder_icon_symbol_t *symbol,
                       const feeder_icon_number_t *number, bool selected, bool active,
                       uint8_t turn, uint8_t x, uint8_t y) {
  /* Draw the same rounded focus outline around every tile. */
  if (selected && focus_pixel(x, y)) {
    return true;
  }

  /* Keep the activation dot fixed beside the artwork as arrows rotate. */
  if (active && x >= HOME_DOT_X && x < HOME_DOT_X + HOME_DOT_SIZE &&
      y >= HOME_DOT_Y && y < HOME_DOT_Y + HOME_DOT_SIZE) {
    return true;
  }

  /* Keep the channel number visible in every filament state. */
  if (number && x >= HOME_NUMBER_X && x < HOME_NUMBER_X + FEEDER_ICON_NUMBER_WIDTH &&
      y >= HOME_NUMBER_Y && y < HOME_NUMBER_Y + FEEDER_ICON_NUMBER_HEIGHT) {
    return (*number)[y - HOME_NUMBER_Y][x - HOME_NUMBER_X];
  }

  /* Place the state beside the number, or center the gear on its own. */
  uint8_t const symbol_x = number ? HOME_STATE_X : HOME_SETUP_X;
  return x >= symbol_x && x < symbol_x + FEEDER_ICON_SYMBOL_SIZE &&
         y >= HOME_SYMBOL_Y && y < HOME_SYMBOL_Y + FEEDER_ICON_SYMBOL_SIZE &&
         symbol_pixel(symbol, turn, x - symbol_x, y - HOME_SYMBOL_Y);
}

void feeder_home_page(const feeder_controller_t *controller,
                      const int16_t servo_rates[FEEDER_CHANNEL_COUNT], uint8_t active_feeders,
                      uint8_t selected,
                      bool emulate_icons, uint8_t arrow_frame, uint8_t page, uint8_t pixels[DISPLAY_WIDTH_PIXELS]) {
  /* Clear the full strip, including the gaps between tiles and around the grid. */
  for (uint8_t x = 0u; x < DISPLAY_WIDTH_PIXELS; ++x) {
    pixels[x] = 0u;
  }

  /* Visit only tiles that intersect this page. Its top pixel is bit zero. */
  uint8_t const page_y = page * DISPLAY_PAGE_HEIGHT;
  for (uint8_t entry = 0u; entry < HOME_TILE_COUNT; ++entry) {
    uint8_t const top = HOME_TOP + (entry / HOME_COLUMNS) * HOME_Y_STEP;
    if (page_y + DISPLAY_PAGE_HEIGHT <= top || page_y >= top + HOME_HEIGHT) {
      continue;
    }

    /* Resolve artwork once per tile before filling the overlapping rows. */
    uint8_t const left = HOME_LEFT + (entry % HOME_COLUMNS) * HOME_X_STEP;
    bool const setup = entry == FEEDER_CHANNEL_COUNT;
    /* The host selection stays active between moves. Require loaded
     * filament and suppress live state on the artwork preview and Setup.
     */
    bool const active = !setup && !emulate_icons && (active_feeders & (1u << entry)) != 0u &&
                        controller->filament[entry].presence == FEEDER_FILAMENT_LOADED;
    const feeder_icon_symbol_t *symbol = &feeder_icon_setup;
    if (!setup) {
      /* Preview changes only the artwork. Reuse the normal arrow animation. */
      symbol = emulate_icons ? emulated_icons[entry]
                             : state_icon(controller, entry, servo_rates ? servo_rates[entry] : 0);
    }
    const feeder_icon_number_t *number = setup ? NULL : &feeder_icon_numbers[entry];
    /* Reverse the frame order for retract. Idle, unloaded and Setup stay fixed. */
    uint8_t turn = 0u;
    if (symbol == &feeder_icon_feed) {
      turn = arrow_frame;
    } else if (symbol == &feeder_icon_retract) {
      turn = (FEEDER_HOME_ARROW_FRAMES - arrow_frame) % FEEDER_HOME_ARROW_FRAMES;
    }
    for (uint8_t bit = 0u; bit < DISPLAY_PAGE_HEIGHT; ++bit) {
      uint8_t const y = page_y + bit;
      if (y < top || y >= top + HOME_HEIGHT) {
        continue;
      }
      /* Pack each drawn pixel into its vertical column byte. */
      for (uint8_t x = 0u; x < HOME_WIDTH; ++x) {
        if (tile_pixel(symbol, number, selected == entry, active, turn, x, y - top)) {
          pixels[left + x] |= 1u << bit;
        }
      }
    }
  }
}
