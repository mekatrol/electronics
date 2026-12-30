/* These host tests exercise controller states, menu behavior, rotary switch
 * decoding and settings persistence. A simulated SD driver supplies
 * synthetic FAT16 and FAT32 sectors, so firmware filesystem logic can be
 * tested without an SD card or a powered board.
 */

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "encoder.h"
#include "feeder_home.h"
#include "feeder_icons.h"
#include "feeder_menu.h"
#include "feeder_settings.h"
#include "feeder_ui.h"
#include "sd_card.h"
#include "status_message.h"
#include "stepper.h"

/* Use a counter as the action context to prove the menu dispatches exactly
 * the expected number of callbacks.
 */
static void count_action(void *context) { ++*(unsigned *)context; }

/* Check that arbitrary text replaces the previous post, with its own
 * duration measured from replacement across the millisecond rollover.
 */
static void test_status_message(void) {
  enum {
    REPLACEMENT_MS = 1000u,   /* Post a second message after one second. */
    REPLACEMENT_SECONDS = 2u, /* Exercise a duration other than the default. */
    LAST_VISIBLE_MS = 1999u,  /* Final millisecond of the replacement window. */
    FIRST_EXPIRED_MS = 2000u, /* First millisecond at which the row clears. */
  };
  static const char first_message[] = "First";
  static const char second_message[] = "Second";
  uint32_t const start_ms = UINT32_MAX - REPLACEMENT_MS;
  uint32_t const replaced_at_ms = start_ms + REPLACEMENT_MS;

  /* Post close to rollover and confirm only the new text survives. */
  status_message_show(first_message, start_ms, STATUS_MESSAGE_DEFAULT_SECONDS);
  assert(strcmp(status_message_text(start_ms), first_message) == 0);
  status_message_show(second_message, replaced_at_ms, REPLACEMENT_SECONDS);
  assert(strcmp(status_message_text(replaced_at_ms), second_message) == 0);

  /* The new text lasts through the last tick and then the dialog closes. */
  assert(strcmp(status_message_text(replaced_at_ms + LAST_VISIBLE_MS), second_message) == 0);
  assert(status_message_text(replaced_at_ms + FIRST_EXPIRED_MS)[0] == '\0');

  /* The status module still owns its current message when the UI opens
   * a channel menu or returns Home. Reading it never restarts the timer.
   */
  feeder_controller_t controller = {0};
  feeder_ui_t ui = {.controller = &controller};
  status_message_show(first_message, start_ms, REPLACEMENT_SECONDS);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(ui.screen == FEEDER_UI_MENU);
  assert(strcmp(status_message_text(replaced_at_ms), first_message) == 0);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(ui.screen == FEEDER_UI_HOME);
  assert(status_message_text(start_ms + FIRST_EXPIRED_MS)[0] == '\0');

  /* A click consumes an active dialog exactly once and an expired one
   * leaves the click available to the panel below it.
   */
  assert(!status_message_dismiss(start_ms + FIRST_EXPIRED_MS));
  status_message_show(first_message, replaced_at_ms, REPLACEMENT_SECONDS);
  assert(status_message_dismiss(replaced_at_ms));
  assert(status_message_text(replaced_at_ms)[0] == '\0');
  assert(!status_message_dismiss(replaced_at_ms));
}

/* Read a screen pixel using the LCD's low-bit-first vertical page encoding. */
static bool home_pixel(const feeder_controller_t *controller, const int16_t servo_rates[FEEDER_CHANNEL_COUNT],
                       uint8_t selected, uint8_t frame, uint8_t x, uint8_t y) {
  /* Compose the strip containing this pixel, then extract its packed bit. */
  uint8_t pixels[DISPLAY_WIDTH_PIXELS];
  feeder_home_page(controller, servo_rates, 0u, selected, false, frame, y / DISPLAY_PAGE_HEIGHT, pixels);
  return (pixels[x] & (1u << (y % DISPLAY_PAGE_HEIGHT))) != 0u;
}

static void test_home(void) {
  enum {
    FIRST_STATE_X = 21u,  /* State artwork starts at this screen column. */
    FIRST_STATE_Y = 9u,   /* State artwork starts at this screen row. */
    FIRST_NUMBER_X = 10u, /* Number artwork starts at this screen column. */
    FIRST_NUMBER_Y = 12u, /* Number artwork starts at this screen row. */
    SETUP_X = 99u,        /* Gear starts at this column in the last tile. */
    SETUP_Y = 41u,        /* Gear starts at this row in the last tile. */
    FIRST_FRAME_X = 3u,   /* Top-left focus corner of feeder 1. */
    FIRST_FRAME_Y = 2u,   /* Top-left focus row of feeder 1. */
    FRAME_WIDTH = 38u,    /* Expected tile width including the focus outline. */
    FRAME_HEIGHT = 28u,   /* Expected tile height including the focus outline. */
    FRAME_X_STEP = 42u,   /* Expected distance between adjacent tile columns. */
    FRAME_Y_STEP = 32u,   /* Expected distance between tile rows. */
    FRAME_COLUMNS = 3u,   /* Expected tiles in each row. */
    TEST_SERVO_PPS = 200u, /* Nonzero STEP pulses/s for the active waveform fixtures. */
    FRAME_INSET = 3u,     /* Expected offset of the straight edge from a corner. */
  };
  feeder_controller_t controller = {0};
  static const struct {
    feeder_state_t operation;            /* Controller operation supplied to the renderer. */
    feeder_filament_presence_t presence; /* Filament report supplied independently of motion. */
    int16_t servo_rate;                  /* Signed STEP pulses/s, zero when feedback is stopped. */
    const feeder_icon_symbol_t *symbol;  /* Expected bitmap at frame zero. */
  } cases[] = {
      {FEEDER_IDLE, FEEDER_FILAMENT_UNKNOWN, 0, &feeder_icon_idle},
      {FEEDER_IDLE, FEEDER_FILAMENT_LOADED, 0, &feeder_icon_loaded},
      {FEEDER_IDLE, FEEDER_FILAMENT_UNLOADED, 0, &feeder_icon_unloaded},
      {FEEDER_FEED, FEEDER_FILAMENT_LOADED, 0, &feeder_icon_feed},
      {FEEDER_RETRACT, FEEDER_FILAMENT_LOADED, 0, &feeder_icon_retract},
      {FEEDER_LOAD_FILAMENT, FEEDER_FILAMENT_UNLOADED, 0, &feeder_icon_feed},
      {FEEDER_UNLOAD_FILAMENT, FEEDER_FILAMENT_LOADED, 0, &feeder_icon_retract},
      {FEEDER_IDLE, FEEDER_FILAMENT_LOADED, TEST_SERVO_PPS, &feeder_icon_feed},
      {FEEDER_IDLE, FEEDER_FILAMENT_LOADED, -TEST_SERVO_PPS, &feeder_icon_retract},
      {FEEDER_IDLE, FEEDER_FILAMENT_LOADED, 0, &feeder_icon_loaded},
  };

  /* Compare each state across LCD page boundaries. Exercise active motion
   * with stored presence to confirm that the arrows take priority. Finish
   * with feed, retract and stop while the logical operation stays idle.
   */
  for (size_t state = 0u; state < sizeof(cases) / sizeof(cases[0]); ++state) {
    /* Supply the feedback snapshot separately from the logical operation. */
    int16_t const servo_rates[FEEDER_CHANNEL_COUNT] = {cases[state].servo_rate};
    controller.channels[0] = cases[state].operation;
    controller.filament[0].presence = cases[state].presence;
    for (uint8_t y = 0u; y < FEEDER_ICON_SYMBOL_SIZE; ++y) {
      for (uint8_t x = 0u; x < FEEDER_ICON_SYMBOL_SIZE; ++x) {
        assert(home_pixel(&controller, servo_rates, 0u, 0u, FIRST_STATE_X + x, FIRST_STATE_Y + y) == (*cases[state].symbol)[y][x]);
        assert(home_pixel(&controller, NULL, 0u, 0u, SETUP_X + x, SETUP_Y + y) == feeder_icon_setup[y][x]);
      }
    }
  }

  /* Check the same dot location on loaded feeders with different host
   * selections and on an unloaded feeder whose selection bit is set.
   */
  enum {
    DOT_X = 36u, /* Screen column of the first tile's dot. */
    DOT_Y = 20u, /* Screen row of the first tile's dot. */
    DOT_SIZE = 2u, /* Width and height in pixels. */
    TEST_ACTIVE_MASK = (1u << 0) | (1u << 2), /* Feeders 1 and 3 are switched on. */
  };
  controller.filament[1].presence = FEEDER_FILAMENT_LOADED;
  controller.filament[2].presence = FEEDER_FILAMENT_UNLOADED;
  uint8_t dot_page[DISPLAY_WIDTH_PIXELS];
  feeder_home_page(&controller, NULL, TEST_ACTIVE_MASK, FEEDER_CHANNEL_COUNT, false,
                   0u, DOT_Y / DISPLAY_PAGE_HEIGHT, dot_page);
  for (uint8_t offset = 0u; offset < DOT_SIZE; ++offset) {
    /* Both rows must appear only in the first tile, which is loaded and on. */
    uint8_t const mask = ((1u << DOT_SIZE) - 1u) << (DOT_Y % DISPLAY_PAGE_HEIGHT);
    assert((dot_page[DOT_X + offset] & mask) == mask);
    assert((dot_page[DOT_X + FRAME_X_STEP + offset] & mask) == 0u);
    assert((dot_page[DOT_X + 2u * FRAME_X_STEP + offset] & mask) == 0u);
  }

  /* A quarter-turn must move source pixels in opposite directions for the
   * two active states. Check every pixel so a reversed or skipped turn fails.
   */
  enum {
    NEXT_ARROW_FRAME = 1u,                      /* First quarter-turn after the source artwork. */
    SYMBOL_EDGE = FEEDER_ICON_SYMBOL_SIZE - 1u, /* Last pixel on each symbol axis. */
  };
  for (uint8_t y = 0u; y < FEEDER_ICON_SYMBOL_SIZE; ++y) {
    for (uint8_t x = 0u; x < FEEDER_ICON_SYMBOL_SIZE; ++x) {
      controller.channels[0] = FEEDER_FEED;
      assert(home_pixel(&controller, NULL, 0u, NEXT_ARROW_FRAME, FIRST_STATE_X + x, FIRST_STATE_Y + y) ==
             feeder_icon_feed[SYMBOL_EDGE - x][y]);
      controller.channels[0] = FEEDER_RETRACT;
      assert(home_pixel(&controller, NULL, 0u, NEXT_ARROW_FRAME, FIRST_STATE_X + x, FIRST_STATE_Y + y) ==
             feeder_icon_retract[x][SYMBOL_EDGE - y]);
    }
  }
  controller.channels[0] = FEEDER_IDLE;
  controller.filament[0].presence = FEEDER_FILAMENT_UNLOADED;

  /* The first number remains visible after unloading. Focus moves away
   * from that tile when the encoder selects Setup.
   */
  for (uint8_t y = 0u; y < FEEDER_ICON_NUMBER_HEIGHT; ++y) {
    for (uint8_t x = 0u; x < FEEDER_ICON_NUMBER_WIDTH; ++x) {
      assert(home_pixel(&controller, NULL, FEEDER_CHANNEL_COUNT, 0u, FIRST_NUMBER_X + x, FIRST_NUMBER_Y + y) ==
             feeder_icon_numbers[0][y][x]);
    }
  }
  /* Each entry uses the same rounded bounds. The diagonal joins the inset
   * top edge, and the opposite edge sits at the same offset from the bottom.
   */
  for (uint8_t entry = 0u; entry <= FEEDER_CHANNEL_COUNT; ++entry) {
    uint8_t const x = FIRST_FRAME_X + (entry % FRAME_COLUMNS) * FRAME_X_STEP;
    uint8_t const y = FIRST_FRAME_Y + (entry / FRAME_COLUMNS) * FRAME_Y_STEP;
    assert(!home_pixel(&controller, NULL, entry, 0u, x, y));
    assert(home_pixel(&controller, NULL, entry, 0u, x + FRAME_INSET, y));
    assert(home_pixel(&controller, NULL, entry, 0u, x + FRAME_INSET - 1u, y + 1u));
    assert(home_pixel(&controller, NULL, entry, 0u, x + FRAME_WIDTH - 1u, y + FRAME_INSET));
    assert(home_pixel(&controller, NULL, entry, 0u, x + FRAME_INSET, y + FRAME_HEIGHT - 1u));
  }
  assert(!home_pixel(&controller, NULL, FEEDER_CHANNEL_COUNT, 0u, FIRST_FRAME_X + FRAME_INSET, FIRST_FRAME_Y));

  /* Boot defaults mark all five feeders unloaded. Compare the complete
   * symbol in each tile and require visible artwork even without focus.
   */
  feeder_settings_defaults(&controller);
  for (uint8_t entry = 0u; entry < FEEDER_CHANNEL_COUNT; ++entry) {
    uint8_t const left = FIRST_STATE_X + (entry % FRAME_COLUMNS) * FRAME_X_STEP;
    uint8_t const top = FIRST_STATE_Y + (entry / FRAME_COLUMNS) * FRAME_Y_STEP;
    bool visible = false;
    for (uint8_t y = 0u; y < FEEDER_ICON_SYMBOL_SIZE; ++y) {
      for (uint8_t x = 0u; x < FEEDER_ICON_SYMBOL_SIZE; ++x) {
        bool const pixel = home_pixel(&controller, NULL, FEEDER_CHANNEL_COUNT, 0u, left + x, top + y);
        assert(pixel == feeder_icon_unloaded[y][x]);
        visible |= pixel;
      }
    }
    assert(visible);
  }

  /* With all real feeders unloaded, check the preview's five distinct
   * bitmaps at frame zero and the direction of each arrow at frame one.
   */
  static const feeder_icon_symbol_t *const preview[] = {
      &feeder_icon_idle, &feeder_icon_unloaded, &feeder_icon_loaded, &feeder_icon_feed, &feeder_icon_retract,
  };
  for (uint8_t entry = 0u; entry < FEEDER_CHANNEL_COUNT; ++entry) {
    uint8_t const left = FIRST_STATE_X + (entry % FRAME_COLUMNS) * FRAME_X_STEP;
    uint8_t const top = FIRST_STATE_Y + (entry / FRAME_COLUMNS) * FRAME_Y_STEP;
    for (uint8_t frame = 0u; frame <= NEXT_ARROW_FRAME; ++frame) {
      for (uint8_t y = 0u; y < FEEDER_ICON_SYMBOL_SIZE; ++y) {
        uint8_t pixels[DISPLAY_WIDTH_PIXELS];
        uint8_t const screen_y = top + y;
        feeder_home_page(&controller, NULL, 0u, FEEDER_CHANNEL_COUNT, true, frame, screen_y / DISPLAY_PAGE_HEIGHT, pixels);
        for (uint8_t x = 0u; x < FEEDER_ICON_SYMBOL_SIZE; ++x) {
          /* Static icons retain their source pixels on the second frame. */
          bool expected = (*preview[entry])[y][x];
          if (frame == NEXT_ARROW_FRAME && preview[entry] == &feeder_icon_feed) {
            expected = feeder_icon_feed[SYMBOL_EDGE - x][y];
          } else if (frame == NEXT_ARROW_FRAME && preview[entry] == &feeder_icon_retract) {
            expected = feeder_icon_retract[x][SYMBOL_EDGE - y];
          }
          assert(((pixels[left + x] >> (screen_y % DISPLAY_PAGE_HEIGHT)) & 1u) == expected);
        }
      }
    }
  }

  /* Pressing a focused feeder opens its menu and retains the chosen channel. */
  for (uint8_t entry = 0u; entry < FEEDER_CHANNEL_COUNT; ++entry) {
    feeder_ui_t ui = {.controller = &controller, .screen = FEEDER_UI_HOME, .channel = entry};
    assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
    assert(ui.screen == FEEDER_UI_MENU);
    assert(ui.channel == entry);
  }
}

/* FAT32 superfloppy with FEEDER.CFG in the first root directory sector. */
/* A version 13 settings record with distinctive spool metadata exercises
 * startup restore and retains default drive polarity before migration. */
static uint8_t settings_sector[512] = {
    'M', 'M', 'U', 13, /* Signature and legacy current-only layout version. */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 5, /* Five spool records. Feeder five is loaded PETG in orange. */
    0, /* White backlight. */
    16, 1, 16, 1, 16, 1, 16, 1, 16, 1, /* Default current and low jog bytes. */
    20, 20, 20, 20, 20, /* Hold timeout in seconds. */
    25, 1, /* Brightness in percent and dialog duration in seconds. */
    0, 0, 0, 0, 0, /* Upper jog bytes. */
    2, 2, 2, 2, 2, /* Feed rates in 100 pulses/s units. */
    66, 10, 32, 11, 182, 11, 0, /* Default biased Hall endpoints, midpoint and polarity. */
    66, 10, 32, 11, 182, 11, 0, /* Same calibration for the next feeder. */
    66, 10, 32, 11, 182, 11, 0, /* Same calibration for the next feeder. */
    66, 10, 32, 11, 182, 11, 0, /* Same calibration for the next feeder. */
    66, 10, 32, 11, 182, 11, 0, /* Same calibration for the next feeder. */
    10, /* CRC-8 over bytes 0 through 81. */
};
static sd_card_state_t card_state = SD_CARD_INITIALIZING;
static sd_write_state_t write_state;
static unsigned writes;
static bool later_root_sector;
static bool settings_missing;
static uint8_t settings_attributes;
static bool fat16_partition;
static bool boot_read_failed;
static bool create_fixture;
static uint8_t create_root[512];
static uint8_t create_fat[2][512];
static uint8_t create_fsinfo[512];
static uint32_t create_write_order[5];
static unsigned create_writes;

/* Map the file-creation fixture's sparse sectors to separate arrays so tests
 * can inspect each copy independently.
 */
static uint8_t *create_fixture_sector(uint32_t block) {
  switch (block) {
  case 1:
    return create_fsinfo;
  /* Mark FAT32 cluster three terminal. The synthetic directory points the
   * file at that cluster.
   */
  case 32:
    return create_fat[0];
  /* For a multi-sector root, simulate deleted entries through the first
   * sector so the search must continue.
   */
  case 800:
    return create_fat[1];
  case 1568:
    return create_root;
  case 1569:
    return settings_sector;
  default:
    return NULL;
  }
}

/* The fake starts ready immediately. Tests control the read and write
 * results directly.
 */
void sd_card_initialize(void) { card_state = SD_CARD_READY; }

sd_card_state_t sd_card_state(void) { return card_state; }
sd_write_state_t sd_card_write_state(void) { return write_state; }

/* Return deterministic filesystem sectors. Sparse fixtures synthesize only
 * the sectors needed by each scenario.
 */
bool sd_card_read_block(uint32_t block, uint8_t *destination) {
  memset(destination, 0, 512);
  /* Read back the arrays modified by simulated file creation to exercise the
   * production verification path.
   */
  if (create_fixture && block != 0u) {
    uint8_t *source = create_fixture_sector(block);
    assert(source);
    memcpy(destination, source, 512);
    return true;
  }
  switch (block) {
  case 0: {
    if (boot_read_failed) {
      return false;
    }
    /* Use an MBR with its second slot pointing at a FAT16 boot sector at
     * block one.
     */
    if (fat16_partition) {
      destination[466] = 0x0Eu; /* Second MBR entry. */
      destination[470] = 1u;
      destination[474] = 0x88u;
      destination[475] = 0x13u; /* 5000 sectors. */
      destination[510] = 0x55u;
      destination[511] = 0xAAu;
      return true;
    }
    /* Use a FAT32 boot sector at block zero for the unpartitioned case.
     * Adjust its layout for mirrored allocation tables or a multi-sector
     * root cluster.
     */
    const uint8_t boot[] = {
        [0] = 0xEB,  [12] = 2, [13] = 1, [14] = 32, [16] = 1,     [32] = 0x40,
        [33] = 0x0D, [34] = 1, [37] = 3, [44] = 2,  [510] = 0x55, [511] = 0xAA,
    };
    memcpy(destination, boot, sizeof(boot));
    if (create_fixture) {
      destination[16] = 2u;
      destination[48] = 1u;
    } else if (later_root_sector) {
      destination[13] = 2u;
      destination[34] = 2u;
    }
    return true;
  }
  case 1: {
    /* The FAT16 fixture uses a one-sector root directory immediately
     * before its data area.
     */
    const uint8_t boot[] = {
        [0] = 0xEB,  [12] = 2,    [13] = 1,  [14] = 1,     [16] = 1,     [17] = 16,
        [19] = 0x88, [20] = 0x13, [22] = 20, [510] = 0x55, [511] = 0xAA,
    };
    memcpy(destination, boot, sizeof(boot));
    return fat16_partition;
  }
  /* Mark FAT16 cluster two as the end of the settings allocation.
   */
  case 2:
    memset(destination + 4, 0xFF, 2);
    return fat16_partition;
  case 22:
    memcpy(destination, "FEEDER  CFG", 11);
    destination[26] = 2u;
    destination[29] = 2u;
    return fat16_partition;
  case 23:
    memcpy(destination, settings_sector, 512);
    return fat16_partition;
  case 32:
    memset(destination + 12, 0xFF, 4);
    return true;
  case 800:
    if (later_root_sector) {
      memset(destination, 0xE5, 512);
      return true;
    }
    break;
  case 801:
    if (later_root_sector) {
      break;
    }
    memcpy(destination, settings_sector, 512);
    return true;
  case 802:
    memcpy(destination, settings_sector, 512);
    return true;
  default:
    return false;
  }
  /* Supply the short-name entry with configurable attributes and a one-
   * sector file at cluster three.
   */
  if (!settings_missing) {
    memcpy(destination, "FEEDER  CFG", 11);
    destination[11] = settings_attributes;
    destination[26] = 3;
    destination[29] = 2;
  }
  return true;
}

/* Copy submitted bytes into the fake card immediately but keep the simulated
 * operation busy until the test supplies a terminal result. Record target
 * blocks to check write order.
 */
bool sd_card_start_write(uint32_t block, const uint8_t *source) {
  if (create_fixture) {
    uint8_t *destination = create_fixture_sector(block);
    assert(destination);
    if (create_writes < 5u) {
      create_write_order[create_writes] = block;
    }
    ++create_writes;
    memcpy(destination, source, 512);
  } else {
    assert(block == (fat16_partition ? 23u : (later_root_sector ? 802u : 801u)));
    memcpy(settings_sector, source, sizeof(settings_sector));
  }
  ++writes;
  write_state = SD_WRITE_BUSY;
  return true;
}

static void test_panel(void) {
  encoder_t encoder = {.previous = 3};
  bool click;
  /* Feed four A/B levels in each direction. Assert that the decoder reports
   * movement only on the final step of each detent.
   */
  const uint8_t clockwise[] = {1, 0, 2, 3};
  const uint8_t counterclockwise[] = {2, 0, 1, 3};
  for (uint8_t i = 0; i < 4; ++i) {
    assert(encoder_sample(&encoder, clockwise[i], false, &click) == (i == 3 ? -1 : 0));
    assert(!click);
  }
  for (uint8_t i = 0; i < 4; ++i) {
    assert(encoder_sample(&encoder, counterclockwise[i], false, &click) == (i == 3 ? 1 : 0));
  }
  /* A held button should yield one click after twenty consecutive samples.
   */
  for (uint8_t i = 1; i <= 25; ++i) {
    assert(encoder_sample(&encoder, 3, true, &click) == 0);
    assert(click == (i == 20));
  }

  /* Check startup defaults while the fake card is still initializing.
   */
  feeder_controller_t controller = {0};
  feeder_ui_t ui = {.controller = &controller};
  uint32_t now_ms = 0u; /* Simulated firmware clock in milliseconds. */
  enum {
    SD_STATUS_VISIBLE_MS = 999u,  /* Last millisecond of the success window. */
    SD_STATUS_EXPIRED_MS = 1000u, /* First millisecond after the window. */
  };
  feeder_settings_defaults(&controller);
  feeder_settings_service(&controller, now_ms);
  assert(feeder_settings_loading());
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    assert(controller.filament[i].presence == FEEDER_FILAMENT_UNLOADED);
    assert(controller.filament[i].material == FEEDER_MATERIAL_PLA);
    assert(controller.filament[i].color == FEEDER_COLOR_BLACK);
    assert(controller.stepper[i].current == FEEDER_CURRENT_DEFAULT);
    assert(controller.stepper[i].jog == FEEDER_JOG_MIN);
    assert(controller.stepper[i].feed_rate == FEEDER_FEED_RATE_DEFAULT);
    assert(controller.stepper[i].idle_seconds == FEEDER_IDLE_DEFAULT_SECONDS);
  }

  /* Load the current record and verify both its spool data and defaults. */
  card_state = SD_CARD_READY;
  feeder_settings_service(&controller, now_ms);
  assert(!feeder_settings_loading());
  assert(controller.status_seconds == STATUS_MESSAGE_DEFAULT_SECONDS);

  /* A successful boot restore reports the configuration load for exactly
   * one second. Setup initialization has its own confirmation below.
   */
  static const char config_loaded_message[] = "Config loaded";
  assert(strcmp(status_message_text(now_ms), config_loaded_message) == 0);
  now_ms = SD_STATUS_VISIBLE_MS;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), config_loaded_message) == 0);
  now_ms = SD_STATUS_EXPIRED_MS;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "") == 0);
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  assert(controller.filament[4].material == FEEDER_MATERIAL_PETG);
  assert(controller.filament[4].color == FEEDER_COLOR_ORANGE);
  assert(controller.sensor[4].low == FEEDER_SENSOR_DEFAULT_LOW);
  assert(controller.sensor[4].midpoint == FEEDER_SENSOR_DEFAULT_MID);
  assert(controller.sensor[4].high == FEEDER_SENSOR_DEFAULT_HIGH);
  assert(!controller.sensor[4].reversed);
  assert(controller.backlight == FEEDER_BACKLIGHT_WHITE);
  assert(controller.brightness == FEEDER_BRIGHTNESS_DEFAULT);
  /* The current record supplies motor fields alongside the spool data. */
  assert(controller.stepper[4].current == FEEDER_CURRENT_DEFAULT);
  assert(!controller.stepper[4].drive_reversed);
  assert(controller.stepper[4].jog == FEEDER_JOG_MIN);

  /* Turning above Feeder 1 keeps it selected. Walk down to Feeder 5
   * and open its menu to check scrolling and the sensor view.
   */
  feeder_ui_move(&ui, false);
  assert(ui.channel == 0u);
  for (uint8_t channel = 1u; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    feeder_ui_move(&ui, true);
    assert(ui.channel == channel);
  }
  assert(!feeder_ui_press(&ui));
  char line[FEEDER_HOME_COLUMNS + 1u];
  feeder_ui_line(&ui, 0, line);
  assert(strcmp(line, "Feeder 5") == 0);
  /* Walking down from Back scrolls Stepper into the bottom visible row.
   * Returning toward Sensor scrolls the earlier entries back into view.
   */
  assert(feeder_ui_line(&ui, 1u, line));
  assert(strcmp(line, "Back") == 0);
  feeder_ui_move(&ui, false);
  assert(feeder_ui_line(&ui, 1u, line));
  /* Seven detents reach Stepper. The extra detent checks the bottom stop. */
  for (unsigned detent = 0u; detent < 8u; ++detent) {
    feeder_ui_move(&ui, true);
  }
  assert(feeder_ui_line(&ui, DISPLAY_MENU_ROW_COUNT - 1u, line));
  assert(strcmp(line, "Stepper") == 0);
  assert(!feeder_ui_line(&ui, 1u, line));
  assert(strcmp(line, "Material type") == 0);
  assert(feeder_ui_arrow(&ui, 1u) == DISPLAY_ARROW_NEXT);
  assert(feeder_ui_arrow(&ui, DISPLAY_MENU_ROW_COUNT - 1u) == DISPLAY_ARROW_NEXT);
  /* Test PID is a separate channel entry and returns with its focus intact. */
  feeder_ui_move(&ui, false);
  assert(feeder_ui_line(&ui, DISPLAY_MENU_ROW_COUNT - 1u, line));
  assert(strcmp(line, "Test PID") == 0);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(ui.screen == FEEDER_UI_TEST_PID);
  /* A PID detent updates the same per-feeder rate that Stepper edits.
   * Restoring the value keeps this UI fixture independent of later saves. */
  uint8_t const original_rate = controller.stepper[ui.channel].feed_rate;
  feeder_ui_move(&ui, true);
  assert(controller.stepper[ui.channel].feed_rate == original_rate + 1u);
  feeder_ui_move(&ui, false);
  assert(controller.stepper[ui.channel].feed_rate == original_rate);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&ui, false);
  assert(!feeder_ui_line(&ui, 1u, line));
  assert(strcmp(line, "Load") == 0);
  assert(feeder_ui_arrow(&ui, 1u) == DISPLAY_ARROW_NONE);
  assert(feeder_ui_line(&ui, DISPLAY_MENU_ROW_COUNT - 1u, line));
  assert(strcmp(line, "Sensor") == 0);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(ui.screen == FEEDER_UI_SENSOR && ui.channel == 4u);
  feeder_ui_line(&ui, 0u, line);
  assert(strcmp(line, "Sensor") == 0);

  /* Start at Back, open Calibrate, and capture Mid first. It can be
   * saved before moving either endpoint, and only affects the selected feeder. */
  enum {
    MID_ROW = 3u, /* Calibration midpoint display row, including the title. */
    NEW_LOW_COUNTS = 1040, /* Retract limit above Mid with the poles swapped. */
    NEW_MID_COUNTS = 701, /* Distinct setpoint within the remembered endpoints. */
    NEW_HIGH_COUNTS = -211, /* Feed limit below Mid, exercising signed capture. */
  };
  assert(controller.sensor[4].midpoint == FEEDER_SENSOR_DEFAULT_MID);
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_CALIBRATION);
  /* The title follows the live ADC independently of the saved point rows.
   * A missing sample has a placeholder and signed readings fit the title. */
  assert(!feeder_ui_line(&ui, 0u, line));
  assert(strcmp(line, "Calibrate ADC --") == 0);
  ui.sensor_valid = true;
  ui.sensor_counts = NEW_HIGH_COUNTS;
  assert(!feeder_ui_line(&ui, 0u, line));
  assert(strcmp(line, "Calibrate ADC -211") == 0);
  ui.sensor_counts = NEW_LOW_COUNTS;
  assert(!feeder_ui_line(&ui, 0u, line));
  assert(strcmp(line, "Calibrate ADC 1040") == 0);
  ui.sensor_valid = false;

  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  assert(feeder_ui_line(&ui, MID_ROW, line));
  assert(strcmp(line, "Mid ADC 800") == 0);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_CAPTURE);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_CAPTURE);
  ui.sensor_valid = true;
  ui.sensor_counts = NEW_MID_COUNTS;
  assert(feeder_ui_press(&ui) == FEEDER_UI_SAVE && ui.screen == FEEDER_UI_CALIBRATION);
  assert(controller.sensor[4].midpoint == NEW_MID_COUNTS);
  assert(controller.sensor[4].low == FEEDER_SENSOR_DEFAULT_LOW);
  assert(controller.sensor[4].high == FEEDER_SENSOR_DEFAULT_HIGH);
  assert(controller.sensor[0].midpoint == FEEDER_SENSOR_DEFAULT_MID);

  /* Capture both physical endpoints. The descending readings must set
   * flipped polarity without a separate direction selection. */
  feeder_ui_move(&ui, false);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_CAPTURE);
  ui.sensor_counts = NEW_LOW_COUNTS;
  assert(feeder_ui_press(&ui) == FEEDER_UI_SAVE);
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_CAPTURE);
  ui.sensor_counts = NEW_HIGH_COUNTS;
  assert(feeder_ui_press(&ui) == FEEDER_UI_SAVE);
  assert(controller.sensor[4].reversed && !controller.sensor[0].reversed);
  assert(controller.sensor[4].low == NEW_LOW_COUNTS && controller.sensor[4].high == NEW_HIGH_COUNTS);

  /* Back out of Calibrate and Sensor. The channel highlight stays on Sensor. */
  for (unsigned detent = 0u; detent < 4u; ++detent) {
    feeder_ui_move(&ui, false);
  }
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_SENSOR);
  feeder_ui_move(&ui, false);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE && ui.screen == FEEDER_UI_MENU);
  assert(feeder_ui_line(&ui, DISPLAY_MENU_ROW_COUNT - 1u, line));
  /* Move from Sensor back up to Unload. */
  feeder_ui_move(&ui, false);
  feeder_ui_move(&ui, false);
  feeder_ui_move(&ui, false);
  assert(feeder_ui_press(&ui));
  /* Manual unloading changes presence while retaining the configured spool
   * color.
   */
  assert(controller.filament[4].presence == FEEDER_FILAMENT_UNLOADED);
  assert(controller.filament[4].color == FEEDER_COLOR_ORANGE);

  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui));
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  /* Open the material picker and save the previous material in the list. */
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, false);
  assert(feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui));

  /* Save the edited values and confirm the complete current record layout.
   * Repeated service while busy must avoid duplicate writes.
   */
  controller.backlight = FEEDER_BACKLIGHT_CYAN;
  controller.brightness = FEEDER_BRIGHTNESS_MAX;
  controller.status_seconds = STATUS_MESSAGE_MAX_SECONDS;
  /* Different settings on both ends of the array verify per-feeder layout. */
  controller.stepper[0].current = FEEDER_CURRENT_MIN;
  controller.stepper[4].current = FEEDER_CURRENT_MAX;
  controller.stepper[4].jog = FEEDER_JOG_MAX;
  controller.stepper[4].feed_rate = FEEDER_FEED_RATE_MAX;
  controller.stepper[0].idle_seconds = FEEDER_IDLE_MIN_SECONDS;
  controller.stepper[4].idle_seconds = FEEDER_IDLE_MAX_SECONDS;
  enum {
    TEST_BACKLIGHT_OFFSET = 19u,       /* Color byte after the last filament record. */
    TEST_VERSION_OFFSET = 3u,          /* Version byte follows MMU signature. */
    TEST_MOTOR_ONE_OFFSET = 20u,       /* First current byte after the backlight. */
    TEST_MOTOR_FIVE_OFFSET = 28u,      /* Fifth current byte at two bytes per feeder. */
    TEST_MOTOR_JOG_FIELD = 1u,         /* Jog byte follows the current byte. */
    TEST_IDLE_TIMEOUT_OFFSET = 30u,    /* Timeout array follows motor records. */
    TEST_BRIGHTNESS_OFFSET = 35u,      /* Percentage byte follows the timeout array. */
    TEST_STATUS_DURATION_OFFSET = 36u, /* Whole seconds after brightness. */
    TEST_MOTOR_FIVE_JOG_HIGH = 41u,   /* Upper byte of the extended jog count. */
    TEST_MOTOR_FIVE_RATE = 46u,       /* Feed rate in units of 100 pulses/s. */
    TEST_JOG_BYTE_BITS = 8u,          /* Bits per on-card jog count byte. */
    TEST_SETTINGS_VERSION = 14u,     /* Current record with a drive flag. */
    TEST_LEGACY_DRIVE_VERSION = 13u,  /* Compatible current-only motor record. */
    TEST_PREVIOUS_VERSION = 12u,     /* Rejected record with a jog-only rate field. */
    TEST_SETTINGS_CRC = 82u,         /* Checksum immediately after the Hall records. */
    TEST_SENSOR_FIVE_LOW = 75u,        /* First byte of feeder five's biased low ADC count. */
    TEST_SENSOR_FIVE_DIRECTION = 81u,  /* Reversed polarity byte for feeder five. */
  };
  /* An ordinary edit must leave an old record alone. Restore the current
   * fixture version before checking the normal save path. */
  settings_sector[TEST_VERSION_OFFSET] = TEST_PREVIOUS_VERSION;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 0u);
  assert(settings_sector[TEST_VERSION_OFFSET] == TEST_PREVIOUS_VERSION);
  assert(strcmp(status_message_text(now_ms), "Check FEEDER.CFG") == 0);
  settings_sector[TEST_VERSION_OFFSET] = TEST_LEGACY_DRIVE_VERSION;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 1u);
  assert(settings_sector[TEST_VERSION_OFFSET] == TEST_SETTINGS_VERSION);
  /* A negative ADC count is encoded relative to the minimum 12-bit code. */
  uint16_t const low_code = NEW_LOW_COUNTS - FEEDER_ADC_MIN_COUNTS;
  assert(settings_sector[TEST_SENSOR_FIVE_LOW] == (uint8_t)low_code);
  assert(settings_sector[TEST_SENSOR_FIVE_LOW + 1u] == (low_code >> TEST_JOG_BYTE_BITS));
  assert(settings_sector[TEST_SENSOR_FIVE_DIRECTION] == 1u);
  assert(settings_sector[TEST_IDLE_TIMEOUT_OFFSET] == FEEDER_IDLE_MIN_SECONDS);
  assert(settings_sector[TEST_IDLE_TIMEOUT_OFFSET + 4u] == FEEDER_IDLE_MAX_SECONDS);
  assert(settings_sector[TEST_MOTOR_ONE_OFFSET] == FEEDER_CURRENT_MIN);
  assert(settings_sector[TEST_MOTOR_ONE_OFFSET + TEST_MOTOR_JOG_FIELD] == FEEDER_JOG_MIN);
  assert(settings_sector[TEST_MOTOR_FIVE_OFFSET] == FEEDER_CURRENT_MAX);
  assert(settings_sector[TEST_MOTOR_FIVE_OFFSET + TEST_MOTOR_JOG_FIELD] == (uint8_t)FEEDER_JOG_MAX);
  assert(settings_sector[TEST_MOTOR_FIVE_JOG_HIGH] == FEEDER_JOG_MAX >> TEST_JOG_BYTE_BITS);
  assert(settings_sector[TEST_MOTOR_FIVE_RATE] == FEEDER_FEED_RATE_MAX);
  assert(settings_sector[TEST_BACKLIGHT_OFFSET] == FEEDER_BACKLIGHT_CYAN);
  assert(settings_sector[TEST_BRIGHTNESS_OFFSET] == FEEDER_BRIGHTNESS_MAX);
  assert(settings_sector[TEST_STATUS_DURATION_OFFSET] == STATUS_MESSAGE_MAX_SECONDS);
  assert(settings_sector[16] == FEEDER_FILAMENT_LOADED);
  assert(settings_sector[17] == FEEDER_MATERIAL_PLA);
  assert(settings_sector[18] == FEEDER_COLOR_YELLOW);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 1u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD saved") == 0);

  /* Corrupt the simulated card contents after submitting a write. Even a
   * successful card status must fail verification if bytes differ.
   */
  controller.filament[4].color = FEEDER_COLOR_ORANGE;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 2u);
  settings_sector[18] = FEEDER_COLOR_YELLOW;
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD save failed") == 0);

  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 3u);
  /* Queue a newer change during a failed write and verify that the next save
   * carries the new value.
   */
  controller.filament[4].color = FEEDER_COLOR_BLACK;
  feeder_settings_changed(&controller, now_ms);
  write_state = SD_WRITE_ERROR;
  feeder_settings_service(&controller, now_ms);
  assert(writes == 3u);
  assert(strcmp(status_message_text(now_ms), "SD save pending") == 0);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 4u);
  assert(settings_sector[18] == FEEDER_COLOR_BLACK);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD saved") == 0);

  /* A missing file in a multi-sector directory takes more than one search
   * pass. An ordinary save must leave the card untouched.
   */
  later_root_sector = true;
  settings_missing = true;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD save pending") == 0);
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "FEEDER.CFG missing") == 0);
  assert(writes == 4u);

  settings_missing = false;
  /* A read-only settings entry must be rejected before any new write.
   */
  settings_attributes = 1u;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "Check FEEDER.CFG") == 0);
  assert(writes == 4u);

  /* Make the second-sector entry writable and check that the next save finds
   * it.
   */
  settings_attributes = 0u;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 5u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD saved") == 0);

  /* Repeat the save using a FAT16 volume located through the MBR instead of
   * a direct FAT32 boot sector.
   */
  fat16_partition = true;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 6u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD saved") == 0);

  /* A failed initial sector read prevents the code from locating a safe
   * write destination.
   */
  boot_read_failed = true;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(writes == 6u);
  assert(strcmp(status_message_text(now_ms), "SD boot read failed") == 0);

  boot_read_failed = false;
  /* An explicit reset can overwrite an unfamiliar existing record. Runtime
   * defaults take effect after the write is verified.
   */
  memset(settings_sector, 0x55, sizeof(settings_sector));
  feeder_settings_initialize_card(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(feeder_settings_loading());
  feeder_settings_service(&controller, now_ms);
  assert(writes == 7u);
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD initialised") == 0);
  /* A verified reset starts a fresh window after the boot message expires. */
  now_ms += SD_STATUS_VISIBLE_MS;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD initialised") == 0);
  ++now_ms;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "") == 0);

  assert(!feeder_settings_loading());
  assert(controller.filament[4].presence == FEEDER_FILAMENT_UNLOADED);
  assert(controller.filament[4].material == FEEDER_MATERIAL_PLA);
  assert(controller.filament[4].color == FEEDER_COLOR_BLACK);
  /* Verify the live color and the saved byte the next boot will restore. */
  assert(controller.sensor[4].low == FEEDER_SENSOR_DEFAULT_LOW);
  assert(controller.sensor[4].midpoint == FEEDER_SENSOR_DEFAULT_MID);
  assert(controller.sensor[4].high == FEEDER_SENSOR_DEFAULT_HIGH);
  /* Reset writes the current version and clears every byte past its CRC. */
  assert(settings_sector[TEST_VERSION_OFFSET] == TEST_SETTINGS_VERSION);
  for (size_t i = TEST_SETTINGS_CRC + 1u; i < sizeof(settings_sector); ++i) {
    assert(settings_sector[i] == 0u);
  }
  assert(!controller.sensor[4].reversed);
  assert(controller.backlight == FEEDER_BACKLIGHT_WHITE);
  assert(controller.brightness == FEEDER_BRIGHTNESS_DEFAULT);
  assert(settings_sector[TEST_BACKLIGHT_OFFSET] == FEEDER_BACKLIGHT_WHITE);
  assert(settings_sector[TEST_BRIGHTNESS_OFFSET] == FEEDER_BRIGHTNESS_DEFAULT);
  assert(controller.status_seconds == STATUS_MESSAGE_DEFAULT_SECONDS);
  assert(settings_sector[TEST_STATUS_DURATION_OFFSET] == STATUS_MESSAGE_DEFAULT_SECONDS);
  assert(controller.stepper[4].current == FEEDER_CURRENT_DEFAULT);
  assert(!controller.stepper[4].drive_reversed);
  assert(controller.stepper[4].jog == FEEDER_JOG_MIN);
  assert(controller.stepper[4].idle_seconds == FEEDER_IDLE_DEFAULT_SECONDS);
  assert(settings_sector[TEST_IDLE_TIMEOUT_OFFSET + 4u] == FEEDER_IDLE_DEFAULT_SECONDS);
  assert(settings_sector[TEST_MOTOR_FIVE_OFFSET] == FEEDER_CURRENT_DEFAULT);
  assert(settings_sector[TEST_MOTOR_FIVE_OFFSET + TEST_MOTOR_JOG_FIELD] == FEEDER_JOG_MIN);

  /* Switch to a FAT32 fixture with two FAT copies and one unrelated file.
   * Reserve cluster two for the root and prepare valid FSInfo signatures.
   */
  create_fixture = true;
  fat16_partition = false;
  memcpy(create_root, "OLD     TXT", 11);
  memcpy(create_fat[0] + 8, "\xFF\xFF\xFF\x0F", 4);
  memcpy(create_fat[1] + 8, "\xFF\xFF\xFF\x0F", 4);
  memcpy(create_fsinfo, "RRaA", 4);
  memcpy(create_fsinfo + 484, "rrAa", 4);
  create_fsinfo[510] = 0x55u;
  create_fsinfo[511] = 0xAAu;
  feeder_settings_initialize_card(&controller, now_ms);
  /* Advance the service loop with simulated completions and a finite pass
   * budget.
   */
  for (unsigned i = 0u; i < 40u && feeder_settings_loading(); ++i) {
    if (write_state == SD_WRITE_BUSY) {
      write_state = SD_WRITE_DONE;
    }
    feeder_settings_service(&controller, now_ms);
  }
  assert(strcmp(status_message_text(now_ms), "SD initialised") == 0);
  /* Verify the order used to publish a new file, including the FSInfo hints,
   * data, two FAT copies and final directory entry.
   */
  const uint32_t expected_order[] = {1, 1569, 800, 32, 1568};
  assert(create_writes == 5u);
  assert(memcmp(create_write_order, expected_order, sizeof(expected_order)) == 0);
  assert(create_fsinfo[488] == 0xFFu && create_fsinfo[492] == 0xFFu);
  assert(memcmp(create_root, "OLD     TXT", 11) == 0);
  assert(memcmp(create_root + 32, "FEEDER  CFG", 11) == 0);
  assert(create_root[32 + 26] == 3u && create_root[32 + 29] == 2u);
  assert(memcmp(create_fat[0], create_fat[1], 512) == 0);
  assert(create_fat[0][12] == 0xFFu && create_fat[0][15] == 0x0Fu);
  assert(settings_sector[16] == FEEDER_FILAMENT_UNLOADED);
  /* A newly created settings file also persists the white reset default. */
  assert(controller.sensor[4].low == FEEDER_SENSOR_DEFAULT_LOW);
  assert(controller.sensor[4].midpoint == FEEDER_SENSOR_DEFAULT_MID);
  assert(controller.sensor[4].high == FEEDER_SENSOR_DEFAULT_HIGH);
  assert(!controller.sensor[4].reversed);
  assert(controller.backlight == FEEDER_BACKLIGHT_WHITE);
  assert(controller.brightness == FEEDER_BRIGHTNESS_DEFAULT);
  assert(settings_sector[TEST_BACKLIGHT_OFFSET] == FEEDER_BACKLIGHT_WHITE);
  assert(settings_sector[TEST_BRIGHTNESS_OFFSET] == FEEDER_BRIGHTNESS_DEFAULT);

  /* Save again through the new directory entry to verify it can be found as
   * an ordinary file.
   */
  controller.filament[4].color = FEEDER_COLOR_YELLOW;
  feeder_settings_changed(&controller, now_ms);
  feeder_settings_service(&controller, now_ms);
  assert(create_writes == 6u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller, now_ms);
  assert(strcmp(status_message_text(now_ms), "SD saved") == 0);
  assert(settings_sector[18] == FEEDER_COLOR_YELLOW);
}

static void test_settings_image(void) {
  feeder_controller_t source = {0};
  feeder_controller_t destination = {0};
  uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES];

  /* Round-trip a high jog value and signed calibration on the last channel
   * to cover split bytes, signed encoding and the image's trailing fields. */
  enum { LAST_CHANNEL = FEEDER_CHANNEL_COUNT - 1u };
  feeder_settings_defaults(&source);
  source.brightness = FEEDER_BRIGHTNESS_MAX;
  source.stepper[LAST_CHANNEL].jog = FEEDER_JOG_MAX;
  source.stepper[LAST_CHANNEL].drive_reversed = true;
  source.sensor[LAST_CHANNEL].low = FEEDER_ADC_MIN_COUNTS;
  source.sensor[LAST_CHANNEL].reversed = true;
  feeder_settings_export(&source, image);
  destination.channels[LAST_CHANNEL] = FEEDER_FEED;
  assert(feeder_settings_import(&destination, image));
  assert(destination.channels[LAST_CHANNEL] == FEEDER_FEED);
  assert(destination.brightness == FEEDER_BRIGHTNESS_MAX);
  assert(destination.stepper[LAST_CHANNEL].jog == FEEDER_JOG_MAX);
  assert(destination.stepper[LAST_CHANNEL].drive_reversed);
  assert(!destination.stepper[0].drive_reversed);
  assert(destination.sensor[LAST_CHANNEL].low == FEEDER_ADC_MIN_COUNTS);
  assert(destination.sensor[LAST_CHANNEL].reversed);

  /* A corrupt image must leave the committed configuration untouched. */
  image[FEEDER_SETTINGS_IMAGE_BYTES - 1u] ^= 1u;
  destination.brightness = FEEDER_BRIGHTNESS_MIN;
  assert(!feeder_settings_import(&destination, image));
  assert(destination.brightness == FEEDER_BRIGHTNESS_MIN);
  assert(destination.stepper[LAST_CHANNEL].jog == FEEDER_JOG_MAX);
  assert(destination.stepper[LAST_CHANNEL].drive_reversed);
  assert(!destination.stepper[0].drive_reversed);
}

int main(void) {
  test_settings_image();
  test_home();
  test_status_message();
  /* Start on feeder five, then confirm Setup is the final selection and
   * Home contributes neither text nor text navigation arrows.
   */
  feeder_controller_t menu_controller = {0};
  feeder_settings_defaults(&menu_controller);
  feeder_ui_t panel_ui = {.controller = &menu_controller, .channel = FEEDER_CHANNEL_COUNT - 1u};
  char setup_line[FEEDER_HOME_COLUMNS + 1u];
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(setup_line[0] == '\0');
  assert(feeder_ui_arrow(&panel_ui, 1u) == DISPLAY_ARROW_NONE);
  feeder_ui_move(&panel_ui, true);
  assert(panel_ui.channel == FEEDER_CHANNEL_COUNT);
  feeder_ui_move(&panel_ui, true);
  assert(panel_ui.channel == FEEDER_CHANNEL_COUNT);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_line(&panel_ui, 0u, setup_line);
  assert(strcmp(setup_line, "Setup") == 0);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Back") == 0);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Initialise SD card") == 0);

  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Back") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  /* The first reset prompt defaults to cancel. Re-enter and turn toward
   * confirmation to request an SD reset.
   */
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_INITIALIZE_SD);
  /* Confirmed resets return Home so the completion message can be seen. */
  assert(panel_ui.screen == FEEDER_UI_HOME);
  /* Reopen Setup, preview red and verify it stays uncommitted until saved. */
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  feeder_ui_move(&panel_ui, true);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 3u, setup_line));
  assert(strcmp(setup_line, "Backlight color") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Red") == 0);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_RED);
  assert(menu_controller.backlight == FEEDER_BACKLIGHT_WHITE);
  /* Turn backward through White to Back and check that cancellation restores the
   * stored color.
   */
  feeder_ui_move(&panel_ui, false);
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Back") == 0);
  /* Turning backward on Back must preserve cancellation. */
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_WHITE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_WHITE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  /* Saving updates the controller. Reopening the editor should start on the
   * newly saved color.
   */
  assert(menu_controller.backlight == FEEDER_BACKLIGHT_RED);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_RED);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  /* Preview and save brightness without changing the committed color.
   * Reopening starts at the saved percentage. Back discards subsequent
   * changes and restores the committed intensity.
   */
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Backlight brightness") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "25%") == 0);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_brightness(&panel_ui) == FEEDER_BRIGHTNESS_DEFAULT + FEEDER_BRIGHTNESS_STEP);
  assert(menu_controller.brightness == FEEDER_BRIGHTNESS_DEFAULT);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.brightness == FEEDER_BRIGHTNESS_DEFAULT + FEEDER_BRIGHTNESS_STEP);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_RED);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "30%") == 0);
  /* Preview the maximum, then check that another turn holds it. Walk
   * back down to verify cancellation restores the saved brightness.
   */
  for (uint8_t level = menu_controller.brightness; level <= FEEDER_BRIGHTNESS_MAX; level += FEEDER_BRIGHTNESS_STEP) {
    feeder_ui_move(&panel_ui, true);
  }
  assert(feeder_ui_brightness(&panel_ui) == FEEDER_BRIGHTNESS_MAX);
  for (uint8_t level = FEEDER_BRIGHTNESS_MAX; level >= FEEDER_BRIGHTNESS_MIN; level -= FEEDER_BRIGHTNESS_STEP) {
    feeder_ui_move(&panel_ui, false);
  }
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Back") == 0);
  assert(feeder_ui_brightness(&panel_ui) == menu_controller.brightness);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);

  /* With default settings, the editor opens at one second. One turn
   * previews two seconds, and a click commits it through the settings save action.
   */
  static const char default_duration_label[] = "1 s";
  static const char next_duration_label[] = "2 s";
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 5u, setup_line));
  assert(strcmp(setup_line, "Status duration") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, default_duration_label) == 0);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, next_duration_label) == 0);
  assert(menu_controller.status_seconds == STATUS_MESSAGE_DEFAULT_SECONDS);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.status_seconds == STATUS_MESSAGE_DEFAULT_SECONDS + 1u);

  /* The last Setup choice scrolls into view. Pressing it toggles the
   * preview in place without returning a settings-save action.
   */
  feeder_ui_move(&panel_ui, true);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 5u, setup_line));
  assert(strcmp(setup_line, "Emulate icons: Off") == 0);
  assert(feeder_ui_arrow(&panel_ui, 5u) == DISPLAY_ARROW_NONE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.emulate_icons);
  assert(feeder_ui_line(&panel_ui, 5u, setup_line));
  assert(strcmp(setup_line, "Emulate icons: On") == 0);
  for (unsigned row = 1u; row < 5u; ++row) {
    feeder_ui_move(&panel_ui, false);
  }
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Back") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_HOME);
  assert(panel_ui.emulate_icons);
  /* Reopening Setup allows the same option to switch back to live icons. */
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  for (unsigned detent = 0u; detent < 5u; ++detent) {
    feeder_ui_move(&panel_ui, true);
  }
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(!panel_ui.emulate_icons);
  for (unsigned detent = 0u; detent < 5u; ++detent) {
    feeder_ui_move(&panel_ui, false);
  }
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_HOME);
  feeder_settings_defaults(&menu_controller);
  for (uint8_t channel = 0; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    panel_ui.channel = channel;
    assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
    /* Stepper is seven detents below Back in every feeder menu. */
    for (unsigned detent = 0u; detent < 7u; ++detent) {
      feeder_ui_move(&panel_ui, true);
    }
    assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
    assert(strcmp(setup_line, "Stepper") == 0);
    assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
    assert(panel_ui.screen == FEEDER_UI_STEPPER);
    assert(feeder_ui_line(&panel_ui, 1u, setup_line));
    assert(strcmp(setup_line, "Back") == 0);

    /* Returning to the feeder preserves both the channel and the Stepper
     * highlight. Stay inside the last feeder to exercise its controls.
     */
    if (channel + 1u < FEEDER_CHANNEL_COUNT) {
      assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
      assert(panel_ui.channel == channel);
      assert(panel_ui.screen == FEEDER_UI_MENU);
      assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
      /* Walk back to the top of the feeder menu to return Home. */
      for (unsigned detent = 0u; detent < 7u; ++detent) {
        feeder_ui_move(&panel_ui, false);
      }
      assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
      assert(panel_ui.screen == FEEDER_UI_HOME);
    }
  }

  /* Simulate the adapter's current-programming state and cancel it without
   * delivering an enable. Unqualified hardware has a visible status.
   */
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(strcmp(setup_line, "Driver unverified") == 0);
  panel_ui.stepper_supported = true;
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_ENABLE);
  panel_ui.stepper_configuring = true;
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(strcmp(setup_line, "Setting current") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  panel_ui.stepper_configuring = false;
  panel_ui.stepper_uart_failed = true;
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(strcmp(setup_line, "Driver UART error") == 0);

  /* A current click while jogging enters the editor and requests release.
   * Current previews stay out of the controller until the save click.
   */
  feeder_ui_move(&panel_ui, true);
  panel_ui.stepper_enabled = true;
  panel_ui.stepper_running = true;
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  assert(panel_ui.stepper_editing);
  panel_ui.stepper_enabled = false;
  panel_ui.stepper_running = false;
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 3u, setup_line));
  /* The preview should show one encoder increment above the configured
   * default. Derive the expected label so default changes preserve this check.
   */
  static const char current_label_format[] = "Max current %u/%u";
  char expected_current_line[sizeof setup_line];
  snprintf(expected_current_line, sizeof expected_current_line, current_label_format, FEEDER_CURRENT_DEFAULT + 1u,
           (unsigned)FEEDER_CURRENT_DIVISOR);
  assert(strcmp(setup_line, expected_current_line) == 0);
  assert(menu_controller.stepper[4].current == FEEDER_CURRENT_DEFAULT);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].current == FEEDER_CURRENT_DEFAULT + 1u);
  assert(menu_controller.stepper[0].current == FEEDER_CURRENT_DEFAULT);

  /* A current click during the UART exchange cancels the pending enable
   * as it opens the editor. Closing without a change needs no SD write.
   */
  panel_ui.stepper_configuring = true;
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  assert(panel_ui.stepper_editing);
  panel_ui.stepper_configuring = false;
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(!panel_ui.stepper_editing);

  /* The editor must reach full scale and clamp there when the knob keeps
   * turning. Committing it must retain the selected feeder's exact value.
   */
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  for (uint8_t scale = FEEDER_CURRENT_DEFAULT + 1u; scale <= FEEDER_CURRENT_MAX; ++scale) {
    feeder_ui_move(&panel_ui, true);
  }
  assert(feeder_ui_line(&panel_ui, 3u, setup_line));
  assert(strcmp(setup_line, "Max current 32/32") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].current == FEEDER_CURRENT_MAX);

  /* Zero is a selectable current. Check that it renders as 0/32 and
   * stays selected when the knob keeps turning toward lower values.
   */
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  for (uint8_t scale = FEEDER_CURRENT_MIN; scale <= FEEDER_CURRENT_MAX; ++scale) {
    feeder_ui_move(&panel_ui, false);
  }
  assert(feeder_ui_line(&panel_ui, 3u, setup_line));
  assert(strcmp(setup_line, "Max current 0/32") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].current == FEEDER_CURRENT_MIN);

  /* Check that knob turns stop at the two jog limits, then verify each
   * jog row's electrical direction and the stop action.
   */
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Jog steps 100") == 0);
  /* Check both sides of the transition so a detent cannot skip 1000. */
  for (uint16_t jog = FEEDER_JOG_MIN; jog < FEEDER_JOG_COARSE_UNIT; ++jog) {
    feeder_ui_move(&panel_ui, true);
  }
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Jog steps 1000") == 0);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Jog steps 2000") == 0);
  feeder_ui_move(&panel_ui, false);
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Jog steps 900") == 0);
  for (uint16_t jog = FEEDER_JOG_MIN; jog <= FEEDER_JOG_MAX; ++jog) {
    feeder_ui_move(&panel_ui, true);
  }
  assert(feeder_ui_line(&panel_ui, 4u, setup_line));
  assert(strcmp(setup_line, "Jog steps 30000") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].jog == FEEDER_JOG_MAX);
  assert(menu_controller.stepper[0].jog == FEEDER_JOG_MIN);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_JOG_LOW);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_JOG_HIGH);
  /* Turning while a jog runs updates only its feeder and leaves Stop selected. */
  panel_ui.stepper_running = true;
  feeder_ui_move(&panel_ui, true);
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(strcmp(setup_line, "Feed rate (pps) 300") == 0);
  assert(menu_controller.stepper[0].feed_rate == FEEDER_FEED_RATE_DEFAULT);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Stop + disable") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  /* Scroll to the timeout. Opening the editor at rest releases the hold
   * so the next Enable uses the saved value. A detent adds one second.
   */
  panel_ui.stepper_running = false;
  panel_ui.stepper_enabled = true;
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, "Idle timeout (s) 20") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  panel_ui.stepper_enabled = false;
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, "Idle timeout (s) 21") == 0);
  assert(menu_controller.stepper[4].idle_seconds == FEEDER_IDLE_DEFAULT_SECONDS);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].idle_seconds == FEEDER_IDLE_DEFAULT_SECONDS + 1u);
  assert(menu_controller.stepper[0].idle_seconds == FEEDER_IDLE_DEFAULT_SECONDS);
  /* Feed rate remains accessible without the powered stall diagnostics. */
  panel_ui.stepper_supported = false;
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, "Feed rate (pps) 300") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, false);
  assert(menu_controller.stepper[4].feed_rate == FEEDER_FEED_RATE_DEFAULT + 1u);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].feed_rate == FEEDER_FEED_RATE_DEFAULT);
  /* Drive mapping is visible even without powered diagnostics. Release an
   * enabled driver first, then confirm the setting belongs to this feeder. */
  static const char normal_dir_label[] = "Feed DIR: High";
  static const char reversed_dir_label[] = "Feed DIR: Low";
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, normal_dir_label) == 0);
  panel_ui.stepper_enabled = true;
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  assert(!menu_controller.stepper[4].drive_reversed);
  panel_ui.stepper_enabled = false;
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(menu_controller.stepper[4].drive_reversed);
  assert(!menu_controller.stepper[0].drive_reversed);
  assert(feeder_ui_line(&panel_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, reversed_dir_label) == 0);
  feeder_ui_move(&panel_ui, false);
  /* Seven backward detents return from Feed rate to Back. */
  for (unsigned detent = 0u; detent < 7u; ++detent) {
    feeder_ui_move(&panel_ui, false);
  }
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_STEPPER_DISABLE);
  assert(panel_ui.screen == FEEDER_UI_MENU && panel_ui.channel == 4u);

  /* A supported socket opens Stall Detect and requests automatic enable.
   * Verify the waiting state, raw zero, and stop request from the live screen.
   */
  feeder_ui_t stall_ui = {
      .controller = &menu_controller,
      .screen = FEEDER_UI_STEPPER,
      .stepper_supported = true,
  };
  /* Step past the new drive polarity row to the retract diagnostic,
   * which opens without writing settings. */
  enum { STALL_RETRACT_DETENTS = 9u }; /* Distance from Back to Stall Detect Retract. */
  for (unsigned detent = 0u; detent < STALL_RETRACT_DETENTS; ++detent) {
    feeder_ui_move(&stall_ui, true);
  }
  assert(feeder_ui_line(&stall_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
  assert(strcmp(setup_line, "Stall Detect Retract") == 0);
  assert(feeder_ui_press(&stall_ui) == FEEDER_UI_STALL_START);
  assert(stall_ui.screen == FEEDER_UI_STALL_TEST);
  stall_ui.stepper_running = true;
  assert(!feeder_ui_line(&stall_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Waiting for load") == 0);
  /* Zero is a valid load measurement. A later higher value preserves it as the minimum. */
  feeder_ui_stall_sample(&stall_ui, 0u);
  feeder_ui_stall_sample(&stall_ui, 248u);
  assert(!feeder_ui_line(&stall_ui, 1u, setup_line));
  assert(strcmp(setup_line, "SG load 248") == 0);
  assert(!feeder_ui_line(&stall_ui, 2u, setup_line));
  assert(strcmp(setup_line, "SG min 0") == 0);

  /* Verify live speed adjustment invalidates measurements from the old
   * speed and clamps at both endpoints without changing the exit action.
   */
  assert(!feeder_ui_line(&stall_ui, 3u, setup_line));
  assert(strcmp(setup_line, "Speed 800 steps/s") == 0);
  feeder_ui_move(&stall_ui, true);
  assert(!stall_ui.stall_sample_valid);
  assert(!feeder_ui_line(&stall_ui, 3u, setup_line));
  assert(strcmp(setup_line, "Speed 900 steps/s") == 0);
  for (uint16_t speed = stall_ui.stall_speed; speed < STEPPER_STALL_MAX_PPS; speed += STEPPER_STALL_INCREMENT_PPS) {
    feeder_ui_move(&stall_ui, true);
  }
  feeder_ui_move(&stall_ui, true);
  assert(stall_ui.stall_speed == STEPPER_STALL_MAX_PPS);
  for (uint16_t speed = STEPPER_STALL_MAX_PPS; speed > STEPPER_STALL_MIN_PPS; speed -= STEPPER_STALL_INCREMENT_PPS) {
    feeder_ui_move(&stall_ui, false);
  }
  feeder_ui_move(&stall_ui, false);
  assert(stall_ui.stall_speed == STEPPER_STALL_MIN_PPS);

  /* A new speed starts a new minimum. Very low load values update the
   * readout while leaving the diagnostic active until the operator exits. */
  feeder_ui_stall_sample(&stall_ui, 6u);
  feeder_ui_stall_sample(&stall_ui, 4u);
  assert(stall_ui.stepper_running);
  assert(!feeder_ui_line(&stall_ui, 1u, setup_line));
  assert(strcmp(setup_line, "SG load 4") == 0);
  assert(stall_ui.stall_minimum == 4u);
  assert(feeder_ui_press(&stall_ui) == FEEDER_UI_STEPPER_DISABLE);
  assert(stall_ui.screen == FEEDER_UI_STEPPER);

  /* Re-entry drops the previous minimum. Exiting while UART setup is
   * pending requests the same stop so it cannot enable a departed screen.
   */
  assert(feeder_ui_press(&stall_ui) == FEEDER_UI_STALL_START);
  assert(!stall_ui.stall_sample_valid);
  assert(stall_ui.stall_speed == STEPPER_STALL_DEFAULT_PPS);
  stall_ui.stepper_configuring = true;
  assert(feeder_ui_press(&stall_ui) == FEEDER_UI_STEPPER_DISABLE);
  /* Each UART-mapped socket exposes the powered test and retains the
   * selected channel in its request. All five use the same menu order.
   */
  for (uint8_t channel = 0u; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    feeder_ui_t socket_ui = {
        .controller = &menu_controller,
        .screen = FEEDER_UI_STEPPER,
        .channel = channel,
        .stepper_supported = true,
    };
    /* Each socket places the retract diagnostic after the drive setting. */
    for (unsigned detent = 0u; detent < STALL_RETRACT_DETENTS; ++detent) {
      feeder_ui_move(&socket_ui, true);
    }
    assert(feeder_ui_line(&socket_ui, DISPLAY_MENU_ROW_COUNT - 1u, setup_line));
    assert(strcmp(setup_line, "Stall Detect Retract") == 0);
    assert(feeder_ui_press(&socket_ui) == FEEDER_UI_STALL_START);
    assert(socket_ui.channel == channel);
    assert(feeder_ui_press(&socket_ui) == FEEDER_UI_STEPPER_DISABLE);

    /* The next and final menu item starts the feed diagnostic. Extra
     * detents leave it selected because there are no threshold editors. */
    assert(socket_ui.stall_direction == FEEDER_STALL_RETRACT);
    feeder_ui_move(&socket_ui, true);
    feeder_ui_move(&socket_ui, true);
    assert(feeder_ui_press(&socket_ui) == FEEDER_UI_STALL_START);
    assert(socket_ui.channel == channel && socket_ui.stall_direction == FEEDER_STALL_FEED);
    assert(!feeder_ui_line(&socket_ui, 0u, setup_line));
    assert(strcmp(setup_line, "Stall Detect Feed") == 0);
    assert(feeder_ui_press(&socket_ui) == FEEDER_UI_STEPPER_DISABLE);
  }

  test_panel();
  feeder_controller_t controller = {0};
  unsigned calls = 0;
  /* Register one extension allowed in every state and one allowed only when
   * idle.
   */
  const feeder_menu_action_t actions[] = {
      {"Status", FEEDER_MENU_ALL_STATES, count_action, &calls},
      {"Settings", FEEDER_MENU_STATE(FEEDER_IDLE), count_action, &calls},
  };
  feeder_menu_t menu = {&controller, actions, 2, 0, 0};

  /* Check menu size, invalid indices and invalid controller transitions
   * before exercising operations.
   */
  assert(feeder_menu_count(&menu) == 4);
  assert(strcmp(feeder_menu_label(&menu, 0), "Load filament") == 0);
  assert(feeder_menu_label(&menu, 4) == NULL);
  assert(!feeder_menu_select_channel(&menu, FEEDER_CHANNEL_COUNT));
  assert(!feeder_start(&controller, 0, FEEDER_IDLE));
  assert(!feeder_start(&controller, 0, FEEDER_STATE_COUNT));
  assert(!feeder_finish(&controller, 0));

  /* Test load and unload on all five channels. Each must block menu actions
   * and operations on other channels until the owning channel finishes.
   */
  for (uint8_t channel = 0; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    assert(feeder_menu_select_channel(&menu, channel));
    for (uint16_t entry = 0; entry < 2; ++entry) {
      menu.selection = entry;
      assert(feeder_menu_enabled(&menu, entry));
      assert(feeder_menu_activate(&menu));
      assert(controller.channels[channel] == (entry == 0 ? FEEDER_LOAD_FILAMENT : FEEDER_UNLOAD_FILAMENT));
      assert(feeder_locked(&controller));
      assert(!feeder_menu_move(&menu, true));
      assert(!feeder_menu_select_channel(&menu, 0));
      for (uint16_t option = 0; option < feeder_menu_count(&menu); ++option) {
        menu.selection = option;
        assert(!feeder_menu_enabled(&menu, option));
        assert(!feeder_menu_activate(&menu));
      }
      uint8_t other = (channel + 1u) % FEEDER_CHANNEL_COUNT;
      assert(!feeder_start(&controller, other, FEEDER_FEED));
      assert(!feeder_finish(&controller, other));
      assert(feeder_finish(&controller, channel));
      assert(!feeder_locked(&controller));
    }
    assert(feeder_menu_activate(&menu));
  }
  assert(calls == FEEDER_CHANNEL_COUNT);

  /* Feed and retract on distinct channels can coexist. Load stays blocked,
   * while an extension allowed in any state can still run.
   */
  assert(feeder_start(&controller, 0, FEEDER_FEED));
  assert(feeder_start(&controller, 1, FEEDER_RETRACT));
  assert(!feeder_start(&controller, 0, FEEDER_RETRACT));
  assert(!feeder_menu_enabled(&menu, 0));
  assert(feeder_menu_select_channel(&menu, 0));
  assert(!feeder_menu_activate(&menu));
  assert(feeder_menu_move(&menu, false));
  assert(feeder_menu_activate(&menu));
  assert(calls == FEEDER_CHANNEL_COUNT + 1);
  assert(feeder_finish(&controller, 0));
  assert(feeder_finish(&controller, 1));
  /* Verify navigation wraps across both ends after the operations finish.
   */
  menu.selection = 3;
  assert(feeder_menu_move(&menu, true));
  assert(menu.selection == 0);
  assert(feeder_menu_move(&menu, false));
  assert(menu.selection == 3);
}
