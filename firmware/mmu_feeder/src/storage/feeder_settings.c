#include "fat_volume.h"
#include "feeder_settings.h"
#include "sd_card.h"

static uint8_t record[512];
static bool loaded;
static bool dirty;
static bool saving;
static const char *status = "SD starting";
static const uint8_t signature[] = {'M', 'M', 'U', 1u};
#define CHECKSUM_OFFSET (sizeof(signature) + 3u * FEEDER_CHANNEL_COUNT)

void feeder_settings_defaults(feeder_controller_t *controller) {
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    controller->filament[i].presence = FEEDER_FILAMENT_UNLOADED;
    controller->filament[i].material = FEEDER_MATERIAL_PLA;
    controller->filament[i].color = FEEDER_COLOR_BLACK;
  }
}

static uint8_t checksum(void) {
  uint8_t crc = 0u;
  for (uint8_t i = 0; i < CHECKSUM_OFFSET; ++i) {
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
  return true;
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
  if (!has_signature() || record[CHECKSUM_OFFSET] != checksum()) {
    return false;
  }
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + sizeof(signature) + 3u * i;
    if ((fields[0] != FEEDER_FILAMENT_LOADED &&
         fields[0] != FEEDER_FILAMENT_UNLOADED) ||
        fields[1] == 0u || fields[1] >= FEEDER_MATERIAL_COUNT ||
        fields[2] == 0u || fields[2] >= FEEDER_COLOR_COUNT) {
      return false;
    }
  }
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + sizeof(signature) + 3u * i;
    controller->filament[i].presence = (feeder_filament_presence_t)fields[0];
    controller->filament[i].material = (feeder_material_t)fields[1];
    controller->filament[i].color = (feeder_color_t)fields[2];
  }
  return true;
}

static bool read_settings(uint32_t *block) {
  fat_volume_t volume;
  return fat_volume_mount(&volume) &&
         fat_volume_find_settings_block(&volume, block) &&
         sd_card_read_block(*block, record);
}

void feeder_settings_changed(void) {
  dirty = true;
  status = "SD save pending";
}

bool feeder_settings_loading(void) { return !loaded; }

const char *feeder_settings_status(void) { return status; }

void feeder_settings_service(feeder_controller_t *controller) {
  uint32_t block;
  if (saving) {
    sd_write_state_t write = sd_card_write_state();
    if (write == SD_WRITE_BUSY) {
      return;
    }
    saving = false;
    if (write != SD_WRITE_DONE) {
      dirty = false;
      status = "SD save failed";
      return;
    }
    status = dirty ? "SD save pending" : "SD saved";
  }

  if (!loaded) {
    if (sd_card_state() == SD_CARD_INITIALIZING) {
      return;
    }
    loaded = true;
    if (read_settings(&block)) {
      status = restore(controller) ? "SD settings loaded" : "Using defaults";
    } else {
      status = "SD settings missing";
    }
    return;
  }
  if (!dirty) {
    return;
  }
  dirty = false;

  /* Re-resolve the file before writing so a stale sector is never reused. */
  if (!read_settings(&block) || (!has_signature() && !blank_record())) {
    status = "SD save unavailable";
    return;
  }
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    record[i] = signature[i];
  }
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    uint8_t *fields = record + sizeof(signature) + 3u * i;
    fields[0] = (uint8_t)controller->filament[i].presence;
    fields[1] = (uint8_t)controller->filament[i].material;
    fields[2] = (uint8_t)controller->filament[i].color;
  }
  record[CHECKSUM_OFFSET] = checksum();
  saving = sd_card_start_write(block, record);
  status = saving ? "SD saving" : "SD save failed";
}
