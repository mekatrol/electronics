#include <stddef.h>

#include "fat_volume.h"
#include "feeder_settings.h"
#include "sd_card.h"

static uint8_t record[512];
static uint8_t readback[sizeof(record)];
static uint32_t saving_block;
static fat_volume_t volume;
static fat_directory_search_t directory_search;
static bool initialize_requested;
static bool initializing;
static bool creating;
static bool settings_missing;
static bool searching;
static bool loaded;
static bool dirty;
static bool saving;
static const char *status = "SD starting";
static const feeder_filament_t defaults = {
    FEEDER_FILAMENT_UNLOADED, FEEDER_MATERIAL_PLA, FEEDER_COLOR_BLACK,
};
static const uint8_t signature[] = {'M', 'M', 'U'};
enum {
  SETTINGS_VERSION_LEGACY = 1,
  SETTINGS_VERSION = 2,
  VERSION_OFFSET = sizeof(signature),
  FILAMENT_OFFSET = VERSION_OFFSET + 1u,
  BACKLIGHT_OFFSET = FILAMENT_OFFSET + 3u * FEEDER_CHANNEL_COUNT,
  CHECKSUM_OFFSET = BACKLIGHT_OFFSET + 1u,
};

void feeder_settings_defaults(feeder_controller_t *controller) {
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    controller->filament[i] = defaults;
  }
  controller->backlight = FEEDER_BACKLIGHT_WHITE;
}

static uint8_t checksum(uint8_t length) {
  uint8_t crc = 0u;
  for (uint8_t i = 0; i < length; ++i) {
    crc ^= record[i];
    for (uint8_t bit = 0; bit < 8u; ++bit) {
      crc = (uint8_t)((crc << 1u) ^ ((crc & 0x80u) ? 0x07u : 0u));
    }
  }
  return crc;
}

static bool has_signature(void) {
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    if (record[i] != signature[i]) {
      return false;
    }
  }
  return record[VERSION_OFFSET] == SETTINGS_VERSION_LEGACY ||
         record[VERSION_OFFSET] == SETTINGS_VERSION;
}

static bool blank_record(void) {
  for (uint16_t i = 0; i < sizeof(record); ++i) {
    if (record[i] != 0u) {
      return false;
    }
  }
  return true;
}

static bool restore(feeder_controller_t *controller) {
  bool const legacy = record[VERSION_OFFSET] == SETTINGS_VERSION_LEGACY;
  uint8_t const checksum_offset = legacy ? BACKLIGHT_OFFSET : CHECKSUM_OFFSET;
  uint8_t const backlight = legacy ? FEEDER_BACKLIGHT_WHITE : record[BACKLIGHT_OFFSET];
  if (!has_signature() || record[checksum_offset] != checksum(checksum_offset) ||
      backlight >= FEEDER_BACKLIGHT_COUNT) {
    return false;
  }
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + FILAMENT_OFFSET + 3u * i;
    if ((fields[0] != FEEDER_FILAMENT_LOADED &&
         fields[0] != FEEDER_FILAMENT_UNLOADED) ||
        fields[1] == 0u || fields[1] >= FEEDER_MATERIAL_COUNT ||
        fields[2] == 0u || fields[2] >= FEEDER_COLOR_COUNT) {
      return false;
    }
  }
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + FILAMENT_OFFSET + 3u * i;
    controller->filament[i].presence = (feeder_filament_presence_t)fields[0];
    controller->filament[i].material = (feeder_material_t)fields[1];
    controller->filament[i].color = (feeder_color_t)fields[2];
  }
  controller->backlight = (feeder_backlight_t)backlight;
  return true;
}

static bool verify_saved_record(void) {
  if (!sd_card_read_block(saving_block, readback)) {
    return false;
  }
  for (uint16_t i = 0; i < sizeof(record); ++i) {
    if (readback[i] != record[i]) {
      return false;
    }
  }
  return true;
}

/* Return false while there are more directory sectors to search. */
static bool read_settings(uint32_t *block, const char **error) {
  *error = NULL;
  settings_missing = false;
  if (!searching) {
    if (sd_card_state() != SD_CARD_READY) {
      *error = "SD init failed";
      return true;
    }
    switch (fat_volume_mount(&volume)) {
      case FAT_MOUNT_READ_ERROR:
        *error = "SD boot read failed";
        return true;
      case FAT_MOUNT_UNSUPPORTED:
        *error = "Use FAT16 or FAT32";
        return true;
      case FAT_MOUNT_INVALID:
        *error = "Invalid FAT volume";
        return true;
      case FAT_MOUNT_OK:
        break;
    }
    directory_search.cluster = 0u;
    directory_search.clusters_visited = 0u;
    directory_search.sector = 0u;
    directory_search.free_block = 0u;
  }
  fat_settings_result_t result =
      fat_volume_find_settings_block(&volume, &directory_search, block);
  searching = result == FAT_SETTINGS_SEARCHING;
  switch (result) {
    case FAT_SETTINGS_SEARCHING:
      return false;
    case FAT_SETTINGS_MISSING:
      settings_missing = true;
      *error = "FEEDER.CFG missing";
      break;
    case FAT_SETTINGS_INVALID:
      *error = "Check FEEDER.CFG";
      break;
    case FAT_SETTINGS_FOUND:
      if (!initializing && !sd_card_read_block(*block, record)) {
        *error = "SD read failed";
      }
      break;
    case FAT_SETTINGS_READ_ERROR:
      *error = "SD read failed";
      break;
  }
  return true;
}

void feeder_settings_changed(void) {
  dirty = true;
  status = "SD save pending";
}

void feeder_settings_initialize_card(void) {
  initialize_requested = true;
  status = "SD init pending";
}

bool feeder_settings_loading(void) {
  return !loaded || initialize_requested || initializing;
}

const char *feeder_settings_status(void) { return status; }

void feeder_settings_service(feeder_controller_t *controller) {
  uint32_t block;
  if (saving) {
    sd_write_state_t write = sd_card_write_state();
    if (write == SD_WRITE_BUSY) {
      return;
    }
    saving = false;
    bool verified = write == SD_WRITE_DONE && verify_saved_record();
    if (initializing) {
      initializing = false;
      if (verified) {
        feeder_settings_defaults(controller);
      }
      status = verified ? "SD initialised" : "SD reset failed";
    } else if (initialize_requested) {
      status = "SD init pending";
    } else if (dirty) {
      status = "SD save pending";
    } else {
      status = verified ? "SD saved" : "SD save failed";
    }
    return;
  }

  if (initialize_requested) {
    initialize_requested = false;
    initializing = true;
    dirty = false;
    searching = false;
    sd_card_initialize();
    status = "SD initialising";
    return;
  }
  if (creating) {
    fat_create_result_t result =
        fat_volume_service_create(&volume, &directory_search, record);
    if (result == FAT_CREATE_WORKING) {
      return;
    }
    creating = false;
    initializing = false;
    switch (result) {
      case FAT_CREATE_DONE:
        dirty = false;
        feeder_settings_defaults(controller);
        status = "SD initialised";
        break;
      case FAT_CREATE_NO_SLOT:
        status = "SD root full";
        break;
      case FAT_CREATE_NO_SPACE:
        status = "SD card full";
        break;
      default:
        status = "SD create failed";
        break;
    }
    return;
  }
  if (!loaded || initializing) {
    sd_card_state_t card = sd_card_state();
    if (card == SD_CARD_INITIALIZING || card == SD_CARD_UNINITIALIZED) {
      return;
    }
  } else if (!dirty) {
    return;
  }

  /* Resolve the directory entry again before each save. */
  const char *error;
  if (!read_settings(&block, &error)) {
    return;
  }
  if (!loaded) {
    loaded = true;
    status = error ? error :
        (restore(controller) ? "SD settings loaded" : "Using defaults");
    return;
  }
  if (error && !(initializing && settings_missing)) {
    dirty = false;
    initializing = false;
    status = error;
    return;
  }
  if (!initializing && !has_signature() && !blank_record()) {
    dirty = false;
    status = "Check FEEDER.CFG";
    return;
  }
  if (initializing) {
    for (uint16_t i = 0u; i < sizeof(record); ++i) {
      record[i] = 0u;
    }
  }
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    record[i] = signature[i];
  }
  record[VERSION_OFFSET] = SETTINGS_VERSION;
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const feeder_filament_t *filament = initializing ? &defaults :
        &controller->filament[i];
    uint8_t *fields = record + FILAMENT_OFFSET + 3u * i;
    fields[0] = (uint8_t)filament->presence;
    fields[1] = (uint8_t)filament->material;
    fields[2] = (uint8_t)filament->color;
  }
  record[BACKLIGHT_OFFSET] = initializing ? FEEDER_BACKLIGHT_WHITE :
      (uint8_t)controller->backlight;
  record[CHECKSUM_OFFSET] = checksum(CHECKSUM_OFFSET);
  if (initializing && settings_missing) {
    fat_volume_begin_create();
    creating = true;
    saving = false;
    status = "Creating FEEDER.CFG";
    return;
  }
  if (!initializing) {
    dirty = false;
  }
  saving_block = block;
  saving = sd_card_start_write(saving_block, record);
  status = saving ? "SD saving" : "SD save failed";
  if (!saving) {
    initializing = false;
  } else if (initializing) {
    dirty = false;
  }
}
