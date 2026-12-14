#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "encoder.h"
#include "feeder_ui.h"
#include "feeder_settings.h"
#include "sd_card.h"
#include "feeder_menu.h"
#include "feeder_home.h"

static void count_action(void *context) {
  ++*(unsigned *)context;
}

static void test_home(void) {
  feeder_controller_t controller = {0};
  char line[FEEDER_HOME_COLUMNS + 1u];

  for (uint8_t page = 1; page <= FEEDER_CHANNEL_COUNT; ++page) {
    feeder_home_line(&controller, page, line);
    assert(strlen(line) == FEEDER_HOME_COLUMNS);
    assert(line[0] == '0' + page);
    assert(strncmp(line + 2, "? Idle", 6) == 0);
  }

  feeder_filament_t filament = {
      FEEDER_FILAMENT_LOADED, FEEDER_MATERIAL_PETG, FEEDER_COLOR_ORANGE,
  };
  assert(!feeder_report_filament(&controller, FEEDER_CHANNEL_COUNT, filament));
  assert(feeder_report_filament(&controller, 4, filament));
  assert(feeder_start(&controller, 4, FEEDER_UNLOAD_FILAMENT));
  feeder_home_line(&controller, 5, line);
  assert(strcmp(line, "5 Y Unld  PETG Orange") == 0);
  assert(feeder_finish(&controller, 4));
  feeder_home_line(&controller, 5, line);
  assert(strcmp(line, "5 Y Idle  PETG Orange") == 0);

  filament.presence = FEEDER_FILAMENT_UNLOADED;
  assert(feeder_report_filament(&controller, 4, filament));
  feeder_home_line(&controller, 5, line);
  assert(strcmp(line, "5 - Idle  -    -     ") == 0);
}

/* FAT32 superfloppy with FEEDER.CFG in the first root directory sector. */
static uint8_t settings_sector[512] = {
    'M', 'M', 'U', 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 5, 241,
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

static uint8_t *create_fixture_sector(uint32_t block) {
  switch (block) {
    case 1: return create_fsinfo;
    case 32: return create_fat[0];
    case 800: return create_fat[1];
    case 1568: return create_root;
    case 1569: return settings_sector;
    default: return NULL;
  }
}

void sd_card_initialize(void) { card_state = SD_CARD_READY; }

sd_card_state_t sd_card_state(void) { return card_state; }
sd_write_state_t sd_card_write_state(void) { return write_state; }

bool sd_card_read_block(uint32_t block, uint8_t *destination) {
  memset(destination, 0, 512);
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
      if (fat16_partition) {
        destination[466] = 0x0Eu; /* Second MBR entry. */
        destination[470] = 1u;
        destination[474] = 0x88u;
        destination[475] = 0x13u; /* 5000 sectors. */
        destination[510] = 0x55u;
        destination[511] = 0xAAu;
        return true;
      }
      const uint8_t boot[] = {
          [0] = 0xEB, [12] = 2, [13] = 1, [14] = 32, [16] = 1,
          [32] = 0x40, [33] = 0x0D, [34] = 1,
          [37] = 3, [44] = 2, [510] = 0x55, [511] = 0xAA,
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
      const uint8_t boot[] = {
          [0] = 0xEB, [12] = 2, [13] = 1, [14] = 1, [16] = 1,
          [17] = 16, [19] = 0x88, [20] = 0x13, [22] = 20,
          [510] = 0x55, [511] = 0xAA,
      };
      memcpy(destination, boot, sizeof(boot));
      return fat16_partition;
    }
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
  if (!settings_missing) {
    memcpy(destination, "FEEDER  CFG", 11);
    destination[11] = settings_attributes;
    destination[26] = 3;
    destination[29] = 2;
  }
  return true;
}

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
  const uint8_t clockwise[] = {1, 0, 2, 3};
  const uint8_t counterclockwise[] = {2, 0, 1, 3};
  for (uint8_t i = 0; i < 4; ++i) {
    assert(encoder_sample(&encoder, clockwise[i], false, &click) ==
           (i == 3 ? -1 : 0));
    assert(!click);
  }
  for (uint8_t i = 0; i < 4; ++i) {
    assert(encoder_sample(&encoder, counterclockwise[i], false, &click) ==
           (i == 3 ? 1 : 0));
  }
  for (uint8_t i = 1; i <= 25; ++i) {
    assert(encoder_sample(&encoder, 3, true, &click) == 0);
    assert(click == (i == 20));
  }

  feeder_controller_t controller = {0};
  feeder_ui_t ui = {.controller = &controller};
  feeder_settings_defaults(&controller);
  feeder_settings_service(&controller);
  assert(feeder_settings_loading());
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    assert(controller.filament[i].presence == FEEDER_FILAMENT_UNLOADED);
    assert(controller.filament[i].material == FEEDER_MATERIAL_PLA);
    assert(controller.filament[i].color == FEEDER_COLOR_BLACK);
  }

  card_state = SD_CARD_READY;
  feeder_settings_service(&controller);
  assert(!feeder_settings_loading());
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  assert(controller.filament[4].material == FEEDER_MATERIAL_PETG);
  assert(controller.filament[4].color == FEEDER_COLOR_ORANGE);
  assert(controller.backlight == FEEDER_BACKLIGHT_WHITE);

  feeder_ui_move(&ui, false);
  assert(ui.channel == FEEDER_CHANNEL_COUNT);
  feeder_ui_move(&ui, true);
  assert(ui.channel == 0);
  feeder_ui_move(&ui, false);
  feeder_ui_move(&ui, false);
  assert(!feeder_ui_press(&ui));
  char line[FEEDER_HOME_COLUMNS + 1u];
  feeder_ui_line(&ui, 0, line);
  assert(strcmp(line, "Feeder 5") == 0);
  feeder_ui_move(&ui, false);
  assert(feeder_ui_line(&ui, 6, line));
  assert(strcmp(line, "Back") == 0);
  feeder_ui_move(&ui, false);
  assert(feeder_ui_line(&ui, 5, line));
  assert(strcmp(line, "Sensor") == 0);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(ui.screen == FEEDER_UI_SENSOR && ui.channel == 4u);
  feeder_ui_line(&ui, 1, line);
  assert(strcmp(line, "Sensor") == 0);
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_line(&ui, 5, line));
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui));
  assert(controller.filament[4].presence == FEEDER_FILAMENT_UNLOADED);
  assert(controller.filament[4].color == FEEDER_COLOR_ORANGE);

  assert(!feeder_ui_press(&ui));
  assert(feeder_ui_press(&ui));
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  feeder_ui_move(&ui, true);
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, false);
  assert(feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  assert(!feeder_ui_press(&ui));
  feeder_ui_move(&ui, true);
  assert(feeder_ui_press(&ui));

  controller.backlight = FEEDER_BACKLIGHT_CYAN;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 1u);
  assert(settings_sector[3] == 2u);
  assert(settings_sector[19] == FEEDER_BACKLIGHT_CYAN);
  assert(settings_sector[16] == FEEDER_FILAMENT_LOADED);
  assert(settings_sector[17] == FEEDER_MATERIAL_PLA);
  assert(settings_sector[18] == FEEDER_COLOR_YELLOW);
  feeder_settings_service(&controller);
  assert(writes == 1u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);

  controller.filament[4].color = FEEDER_COLOR_ORANGE;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 2u);
  settings_sector[18] = FEEDER_COLOR_YELLOW;
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD save failed") == 0);

  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 3u);
  controller.filament[4].color = FEEDER_COLOR_BLACK;
  feeder_settings_changed();
  write_state = SD_WRITE_ERROR;
  feeder_settings_service(&controller);
  assert(writes == 3u);
  assert(strcmp(feeder_settings_status(), "SD save pending") == 0);
  feeder_settings_service(&controller);
  assert(writes == 4u);
  assert(settings_sector[18] == FEEDER_COLOR_BLACK);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);

  later_root_sector = true;
  settings_missing = true;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD save pending") == 0);
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "FEEDER.CFG missing") == 0);
  assert(writes == 4u);

  settings_missing = false;
  settings_attributes = 1u;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "Check FEEDER.CFG") == 0);
  assert(writes == 4u);

  settings_attributes = 0u;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  feeder_settings_service(&controller);
  assert(writes == 5u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);

  fat16_partition = true;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 6u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);

  boot_read_failed = true;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 6u);
  assert(strcmp(feeder_settings_status(), "SD boot read failed") == 0);

  boot_read_failed = false;
  memset(settings_sector, 0x55, sizeof(settings_sector));
  feeder_settings_initialize_card();
  feeder_settings_service(&controller);
  assert(feeder_settings_loading());
  feeder_settings_service(&controller);
  assert(writes == 7u);
  assert(controller.filament[4].presence == FEEDER_FILAMENT_LOADED);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD initialised") == 0);
  assert(!feeder_settings_loading());
  assert(controller.filament[4].presence == FEEDER_FILAMENT_UNLOADED);
  assert(controller.filament[4].material == FEEDER_MATERIAL_PLA);
  assert(controller.filament[4].color == FEEDER_COLOR_BLACK);
  assert(controller.backlight == FEEDER_BACKLIGHT_WHITE);
  assert(settings_sector[19] == FEEDER_BACKLIGHT_WHITE);

  create_fixture = true;
  fat16_partition = false;
  memcpy(create_root, "OLD     TXT", 11);
  memcpy(create_fat[0] + 8, "\xFF\xFF\xFF\x0F", 4);
  memcpy(create_fat[1] + 8, "\xFF\xFF\xFF\x0F", 4);
  memcpy(create_fsinfo, "RRaA", 4);
  memcpy(create_fsinfo + 484, "rrAa", 4);
  create_fsinfo[510] = 0x55u;
  create_fsinfo[511] = 0xAAu;
  feeder_settings_initialize_card();
  for (unsigned i = 0u; i < 40u && feeder_settings_loading(); ++i) {
    if (write_state == SD_WRITE_BUSY) {
      write_state = SD_WRITE_DONE;
    }
    feeder_settings_service(&controller);
  }
  assert(strcmp(feeder_settings_status(), "SD initialised") == 0);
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

  controller.filament[4].color = FEEDER_COLOR_YELLOW;
  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(create_writes == 6u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);
  assert(settings_sector[18] == FEEDER_COLOR_YELLOW);
}

int main(void) {
  test_home();
  feeder_controller_t menu_controller = {0};
  feeder_ui_t panel_ui = {.controller = &menu_controller, .channel = 4u};
  char setup_line[FEEDER_HOME_COLUMNS + 1u];
  assert(!feeder_ui_line(&panel_ui, 0u, setup_line));
  assert(strspn(setup_line, " ") == FEEDER_HOME_COLUMNS);
  assert(feeder_ui_line(&panel_ui, 5u, setup_line));
  assert(setup_line[1] == ' ');
  feeder_ui_move(&panel_ui, true);
  assert(!feeder_ui_line(&panel_ui, 5u, setup_line));
  assert(feeder_ui_line(&panel_ui, 6u, setup_line));
  const char setup_prefix[] = "[ Setup ]";
  assert(strncmp(setup_line, setup_prefix, sizeof(setup_prefix) - 1u) == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_line(&panel_ui, 0u, setup_line);
  assert(strcmp(setup_line, "Setup") == 0);
  assert(feeder_ui_line(&panel_ui, 1u, setup_line));
  assert(strcmp(setup_line, "Initialise SD card") == 0);

  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_INITIALIZE_SD);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Backlight color") == 0);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Red") == 0);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_RED);
  assert(menu_controller.backlight == FEEDER_BACKLIGHT_WHITE);
  feeder_ui_move(&panel_ui, false);
  feeder_ui_move(&panel_ui, false);
  assert(feeder_ui_line(&panel_ui, 2u, setup_line));
  assert(strcmp(setup_line, "Cancel") == 0);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_WHITE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_WHITE);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  assert(panel_ui.screen == FEEDER_UI_SETUP);
  assert(menu_controller.backlight == FEEDER_BACKLIGHT_RED);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(feeder_ui_backlight(&panel_ui) == FEEDER_BACKLIGHT_RED);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_SAVE);
  feeder_ui_move(&panel_ui, true);
  assert(feeder_ui_press(&panel_ui) == FEEDER_UI_NO_CHANGE);
  assert(panel_ui.screen == FEEDER_UI_HOME);
  assert(panel_ui.channel == FEEDER_CHANNEL_COUNT);
  test_panel();
  feeder_controller_t controller = {0};
  unsigned calls = 0;
  const feeder_menu_action_t actions[] = {
      {"Status", FEEDER_MENU_ALL_STATES, count_action, &calls},
      {"Settings", FEEDER_MENU_STATE(FEEDER_IDLE), count_action, &calls},
  };
  feeder_menu_t menu = {&controller, actions, 2, 0, 0};

  assert(feeder_menu_count(&menu) == 4);
  assert(strcmp(feeder_menu_label(&menu, 0), "Load filament") == 0);
  assert(feeder_menu_label(&menu, 4) == NULL);
  assert(!feeder_menu_select_channel(&menu, FEEDER_CHANNEL_COUNT));
  assert(!feeder_start(&controller, 0, FEEDER_IDLE));
  assert(!feeder_start(&controller, 0, FEEDER_STATE_COUNT));
  assert(!feeder_finish(&controller, 0));

  for (uint8_t channel = 0; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    assert(feeder_menu_select_channel(&menu, channel));
    for (uint16_t entry = 0; entry < 2; ++entry) {
      menu.selection = entry;
      assert(feeder_menu_enabled(&menu, entry));
      assert(feeder_menu_activate(&menu));
      assert(controller.channels[channel] ==
             (entry == 0 ? FEEDER_LOAD_FILAMENT : FEEDER_UNLOAD_FILAMENT));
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
  menu.selection = 3;
  assert(feeder_menu_move(&menu, true));
  assert(menu.selection == 0);
  assert(feeder_menu_move(&menu, false));
  assert(menu.selection == 3);
}
