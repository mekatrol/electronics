#include <assert.h>
#include <stddef.h>
#include <string.h>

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

int main(void) {
  test_home();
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
