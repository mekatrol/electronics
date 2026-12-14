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

sd_card_state_t sd_card_state(void) { return card_state; }
sd_write_state_t sd_card_write_state(void) { return write_state; }

bool sd_card_read_block(uint32_t block, uint8_t *destination) {
  memset(destination, 0, 512);
  switch (block) {
    case 0: {
      const uint8_t boot[] = {
          [12] = 2, [13] = 1, [14] = 32, [16] = 1,
          [32] = 0x40, [33] = 0x0D, [34] = 1,
          [37] = 3, [44] = 2, [510] = 0x55, [511] = 0xAA,
      };
      memcpy(destination, boot, sizeof(boot));
      return true;
    }
    case 32:
      memset(destination + 12, 0xFF, 4);
      return true;
    case 800:
      memcpy(destination, "FEEDER  CFG", 11);
      destination[26] = 3;
      destination[29] = 2;
      return true;
    case 801:
      memcpy(destination, settings_sector, 512);
      return true;
  }
  return false;
}

bool sd_card_start_write(uint32_t block, const uint8_t *source) {
  assert(block == 801u);
  memcpy(settings_sector, source, sizeof(settings_sector));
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

  feeder_ui_move(&ui, false);
  assert(ui.channel == 4);
  feeder_ui_move(&ui, true);
  assert(ui.channel == 0);
  feeder_ui_move(&ui, false);
  assert(!feeder_ui_press(&ui));
  char line[FEEDER_HOME_COLUMNS + 1u];
  feeder_ui_line(&ui, 0, line);
  assert(strcmp(line, "Feeder 5") == 0);
  feeder_ui_move(&ui, false);
  feeder_ui_line(&ui, 5, line);
  assert(strcmp(line, ">Back") == 0);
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

  feeder_settings_changed();
  feeder_settings_service(&controller);
  assert(writes == 1u);
  assert(settings_sector[16] == FEEDER_FILAMENT_LOADED);
  assert(settings_sector[17] == FEEDER_MATERIAL_PLA);
  assert(settings_sector[18] == FEEDER_COLOR_YELLOW);
  feeder_settings_service(&controller);
  assert(writes == 1u);
  write_state = SD_WRITE_DONE;
  feeder_settings_service(&controller);
  assert(strcmp(feeder_settings_status(), "SD saved") == 0);
}

int main(void) {
  test_home();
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
