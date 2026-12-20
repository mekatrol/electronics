/* Store panel preferences, filament metadata and stepper limits in one
 * sector of FEEDER.CFG along with Hall sensor calibration. The FAT layer supplies the file location and the SD
 * layer moves sectors. A version byte and CRC let this module recognize its own
 * records and detect corruption.
 */

#include <stddef.h>

#include "fat_volume.h"
#include "feeder_settings.h"
#include "sd_card.h"
#include "status_message.h"

/* Panel messages describe the outcome of each settings operation. */
static const char message_sd_starting[] = "SD starting";
static const char message_sd_init_failed[] = "SD init failed";
static const char message_sd_boot_read_failed[] = "SD boot read failed";
static const char message_use_fat16_or_fat32[] = "Use FAT16 or FAT32";
static const char message_invalid_fat_volume[] = "Invalid FAT volume";
static const char message_feeder_cfg_missing[] = "FEEDER.CFG missing";
static const char message_check_feeder_cfg[] = "Check FEEDER.CFG";
static const char message_sd_read_failed[] = "SD read failed";
static const char message_sd_save_pending[] = "SD save pending";
static const char message_sd_init_pending[] = "SD init pending";
/* Distinguish a successful boot restore from a Setup reset. */
static const char message_config_loaded[] = "Config loaded";
static const char message_sd_initialised[] = "SD initialised";
static const char message_sd_reset_failed[] = "SD reset failed";
static const char message_sd_saved[] = "SD saved";
static const char message_sd_save_failed[] = "SD save failed";
static const char message_sd_initialising[] = "SD initialising";
static const char message_sd_root_full[] = "SD root full";
static const char message_sd_card_full[] = "SD card full";
static const char message_sd_create_failed[] = "SD create failed";
static const char message_using_defaults[] = "Using defaults";
static const char message_creating_feeder_cfg[] = "Creating FEEDER.CFG";
static const char message_sd_saving[] = "SD saving";

/* The settings file occupies one 512-byte logical sector. */
enum {
  SETTINGS_SECTOR_BYTES = 512u,
};

/* Keep the intended sector and readback separate so a completed write can be
 * verified.
 */
static uint8_t record[SETTINGS_SECTOR_BYTES];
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
static bool startup_reported; /* True once the initial SD progress was posted. */
static const feeder_filament_t defaults = {
    FEEDER_FILAMENT_UNLOADED,
    FEEDER_MATERIAL_PLA,
    FEEDER_COLOR_BLACK,
};
/* Share the backlight default between runtime startup and SD reset encoding
 * so a reboot restores the color shown after reset.
 */
static const feeder_backlight_t backlight_default = FEEDER_BACKLIGHT_WHITE;
/* Use the same safe startup values for reset and pre-stepper records. */
static const feeder_stepper_settings_t stepper_defaults = {
    FEEDER_CURRENT_DEFAULT,
    FEEDER_JOG_MIN,
    FEEDER_IDLE_DEFAULT_SECONDS,
    FEEDER_FEED_RATE_DEFAULT,
};
/* Keep legacy and reset calibration consistent with the original fixture. */
static const feeder_sensor_settings_t sensor_defaults = {
    .low = FEEDER_SENSOR_DEFAULT_LOW,
    .midpoint = FEEDER_SENSOR_DEFAULT_MID,
    .high = FEEDER_SENSOR_DEFAULT_HIGH,
    .reversed = false,
};
static const uint8_t signature[] = {'M', 'M', 'U'};
/* The disk format uses explicit byte offsets so its layout does not depend
 * on the compiler's padding or enum sizes.
 */
enum {
  /* Original format with the checksum immediately after the filament records.
   */
  SETTINGS_VERSION_LEGACY = 1u,
  /* Version two added the backlight byte. Version three adds motor settings. */
  SETTINGS_VERSION_BACKLIGHT = 2u,
  SETTINGS_VERSION_STEPPER = 3u, /* Current and jog settings per feeder. */
  SETTINGS_VERSION_IDLE_TIMEOUT = 4u, /* Adds one idle timeout byte per feeder. */
  SETTINGS_VERSION_BRIGHTNESS = 5u, /* Adds the panel brightness percentage. */
  SETTINGS_VERSION_STATUS = 6u, /* Adds the status dialog duration in whole seconds. */
  SETTINGS_VERSION_FEED_RATE = 7u, /* Adds extended jog lengths and starting feed rates. */
  SETTINGS_VERSION_SENSOR = 8u, /* Adds three ADC points and polarity per feeder. */
  SETTINGS_VERSION_WIZARD = 9u, /* Retired wizard stored separate trip/clearance bytes. */
  SETTINGS_VERSION = 10u, /* Appends manual Stall Detect thresholds per feeder and direction. */
  /* The version occupies one byte immediately after the file signature. */
  VERSION_OFFSET = sizeof(signature),
  /* The first channel record starts immediately after the version byte. */
  FILAMENT_OFFSET = VERSION_OFFSET + 1u,
  /* First byte of a channel record, storing reported filament presence. */
  FILAMENT_PRESENCE_FIELD = 0u,
  /* Second byte of a channel record, storing the filament material enum. */
  FILAMENT_MATERIAL_FIELD = 1u,
  /* Third byte of a channel record, storing the filament color enum. */
  FILAMENT_COLOR_FIELD = 2u,
  /* Byte stride between adjacent channel records. */
  FILAMENT_RECORD_BYTES = 3u,
  /* Version two stores the backlight enum after the final channel record. */
  BACKLIGHT_OFFSET = FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * FEEDER_CHANNEL_COUNT,
  /* The old version-two checksum byte now starts the motor records. */
  STEPPER_OFFSET = BACKLIGHT_OFFSET + 1u,
  STEPPER_CURRENT_FIELD = 0u, /* Current in 1/32 units. */
  STEPPER_JOG_FIELD = 1u,     /* Low byte of jog length in groups of 100 STEP pulses. */
  STEPPER_RECORD_BYTES = 2u,  /* Byte stride between motor records. */
  /* The old checksum position starts the per-feeder timeout array in v4. */
  IDLE_TIMEOUT_OFFSET = STEPPER_OFFSET + STEPPER_RECORD_BYTES * FEEDER_CHANNEL_COUNT,
  /* Version five reuses the old checksum position for brightness. */
  BRIGHTNESS_OFFSET = IDLE_TIMEOUT_OFFSET + FEEDER_CHANNEL_COUNT,
  STATUS_DURATION_OFFSET = BRIGHTNESS_OFFSET + 1u, /* Reuses the v5 checksum byte. */
  JOG_HIGH_OFFSET = STATUS_DURATION_OFFSET + 1u, /* Reuses the v6 checksum byte. */
  FEED_RATE_OFFSET = JOG_HIGH_OFFSET + FEEDER_CHANNEL_COUNT, /* Rates in 100 pulses/s. */
  SENSOR_OFFSET = FEED_RATE_OFFSET + FEEDER_CHANNEL_COUNT, /* Reuses the v7 checksum offset. */
  SENSOR_LOW_FIELD = 0u, /* Two bytes for the lowest ADC count. */
  SENSOR_MID_FIELD = 2u, /* Two bytes for the deflection setpoint. */
  SENSOR_HIGH_FIELD = 4u, /* Two bytes for the highest ADC count. */
  SENSOR_REVERSED_FIELD = 6u, /* Zero for rising counts toward feed, one for falling. */
  SENSOR_RECORD_BYTES = 7u, /* Stride between adjacent feeder calibrations. */
  SENSOR_HIGH_BYTE = 1u, /* High-byte index in each little-endian ADC field. */
  SENSOR_BYTE_BITS = 8u, /* Shift between the two ADC field bytes. */
  SENSOR_MAX_CODE = FEEDER_ADC_MAX_COUNTS - FEEDER_ADC_MIN_COUNTS, /* Maximum biased code. */
  STALL_OFFSET = SENSOR_OFFSET + SENSOR_RECORD_BYTES * FEEDER_CHANNEL_COUNT, /* Former v8 checksum offset. */
  STALL_SETTING_BYTES = 2u, /* Little-endian encoded threshold. 257 settings need more than one byte. */
  STALL_HIGH_BYTE = 1u, /* Upper byte holds bit eight of the threshold setting. */
  STALL_BYTE_BITS = 8u, /* Shift between the two bytes of a setting. */
  STALL_RECORD_BYTES = STALL_SETTING_BYTES * FEEDER_STALL_DIRECTIONS, /* Stride between feeders. */
  WIZARD_RECORD_BYTES = 4u, /* Retired v9 stored two one-byte values per direction and feeder. */
  WIZARD_CHECKSUM_OFFSET = STALL_OFFSET + WIZARD_RECORD_BYTES * FEEDER_CHANNEL_COUNT, /* v9 checksum position. */
  CHECKSUM_OFFSET = STALL_OFFSET + STALL_RECORD_BYTES * FEEDER_CHANNEL_COUNT, /* Covers all preferences. */
  LEGACY_JOG_MAX = 20u, /* Versions 3 through 6 permit up to 2000 pulses. */
  JOG_BYTE_BITS = 8u, /* Shift between low and high bytes of the jog length. */
  /* Process eight bits for each byte mixed into the checksum. */
  SETTINGS_CRC_BITS = 8u,
  /* The outgoing bit determines whether to apply the polynomial. */
  SETTINGS_CRC_HIGH_BIT = 1u << 7u,
  /* Low terms of the CRC-8 polynomial x^8 + x^2 + x + 1. */
  SETTINGS_CRC_POLYNOMIAL = 0x07u,
};

/* Populate each channel with startup filament and stepper defaults and
 * select the default panel backlight.
 */
void feeder_settings_defaults(feeder_controller_t *controller) {
  /* Apply the same defaults independently to each channel.
   */
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    controller->filament[i] = defaults;
    controller->stepper[i] = stepper_defaults;
    controller->sensor[i] = sensor_defaults;
    /* Match the original session threshold in both directions on reset. */
    for (uint8_t dir = 0u; dir < FEEDER_STALL_DIRECTIONS; ++dir) {
      controller->stall_threshold[i][dir] = FEEDER_STALL_DEFAULT;
    }
  }
  controller->backlight = backlight_default;
  controller->brightness = FEEDER_BRIGHTNESS_DEFAULT;
  controller->status_seconds = STATUS_MESSAGE_DEFAULT_SECONDS;
}

/* An eight-bit cyclic redundancy check (CRC) uses polynomial 0x07 to detect
 * changes to the preceding bytes. Mix each byte into the accumulator and
 * process its eight bits.
 */
static uint8_t checksum(uint8_t length) {
  uint8_t crc = 0u;
  for (uint8_t i = 0; i < length; ++i) {
    crc ^= record[i];
    for (uint8_t bit = 0; bit < SETTINGS_CRC_BITS; ++bit) {
      crc = (uint8_t)((crc << 1u) ^ ((crc & SETTINGS_CRC_HIGH_BIT) ? SETTINGS_CRC_POLYNOMIAL : 0u));
    }
  }
  return crc;
}

/* Require the three identifying bytes and a recognized layout version.
 */
static bool has_signature(void) {
  /* Check each identifying byte before interpreting the version.
   */
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    if (record[i] != signature[i]) {
      return false;
    }
  }
  return record[VERSION_OFFSET] == SETTINGS_VERSION_LEGACY || record[VERSION_OFFSET] == SETTINGS_VERSION_BACKLIGHT ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_STEPPER ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_IDLE_TIMEOUT ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_BRIGHTNESS ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_STATUS ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_FEED_RATE ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_SENSOR ||
         record[VERSION_OFFSET] == SETTINGS_VERSION_WIZARD || record[VERSION_OFFSET] == SETTINGS_VERSION;
}

/* Allow an all-zero placeholder to be written for the first time. A nonzero
 * file with an unknown signature needs explicit initialization.
 */
static bool blank_record(void) {
  for (uint16_t i = 0; i < sizeof(record); ++i) {
    if (record[i] != 0u) {
      return false;
    }
  }
  return true;
}

static bool decode_sensor_point(const uint8_t *field, int16_t *counts) {
  /* Decode a little-endian unsigned code biased by the ADC minimum.
   * Reject codes beyond the 12-bit range before converting back to counts. */
  uint16_t const code = field[0] | ((uint16_t)field[SENSOR_HIGH_BYTE] << SENSOR_BYTE_BITS);
  if (code > SENSOR_MAX_CODE) {
    return false;
  }
  *counts = (int32_t)code + FEEDER_ADC_MIN_COUNTS;
  return true;
}

static void encode_sensor_point(uint8_t *field, int16_t counts) {
  /* Bias signed counts into 0–4095 so card bytes are independent of the
   * MCU's signed integer representation. Write least significant byte first. */
  uint16_t const code = counts - FEEDER_ADC_MIN_COUNTS;
  field[0] = (uint8_t)code;
  field[SENSOR_HIGH_BYTE] = code >> SENSOR_BYTE_BITS;
}

static bool restore(feeder_controller_t *controller) {
  /* Each version has its own checksum position. Supply defaults for
   * backlight or motor settings that the saved version predates.
   */
  bool const legacy = record[VERSION_OFFSET] == SETTINGS_VERSION_LEGACY;
  bool const has_stall = record[VERSION_OFFSET] == SETTINGS_VERSION;
  bool const has_wizard = record[VERSION_OFFSET] == SETTINGS_VERSION_WIZARD;
  bool const has_sensor = has_stall || has_wizard || record[VERSION_OFFSET] == SETTINGS_VERSION_SENSOR;
  bool const has_feed_rate = has_sensor || record[VERSION_OFFSET] == SETTINGS_VERSION_FEED_RATE;
  bool const has_status_duration = has_feed_rate || record[VERSION_OFFSET] == SETTINGS_VERSION_STATUS;
  bool const has_brightness = has_status_duration || record[VERSION_OFFSET] == SETTINGS_VERSION_BRIGHTNESS;
  bool const has_idle_timeout = has_brightness || record[VERSION_OFFSET] == SETTINGS_VERSION_IDLE_TIMEOUT;
  bool const has_stepper = has_idle_timeout || record[VERSION_OFFSET] == SETTINGS_VERSION_STEPPER;
  uint8_t const checksum_offset = has_stall ? CHECKSUM_OFFSET
                                  : has_wizard ? WIZARD_CHECKSUM_OFFSET
                                  : has_sensor ? STALL_OFFSET
                                  : has_feed_rate ? SENSOR_OFFSET
                                  : has_status_duration ? JOG_HIGH_OFFSET
                                  : has_brightness ? STATUS_DURATION_OFFSET
                                  : has_idle_timeout ? BRIGHTNESS_OFFSET
                                  : has_stepper    ? IDLE_TIMEOUT_OFFSET
                                  : legacy         ? BACKLIGHT_OFFSET
                                                   : STEPPER_OFFSET;
  uint8_t const backlight = legacy ? FEEDER_BACKLIGHT_WHITE : record[BACKLIGHT_OFFSET];
  /* Old records keep the original LED level. Reject invalid settings before
   * copying any decoded fields into the live controller.
   */
  uint8_t const brightness = has_brightness ? record[BRIGHTNESS_OFFSET] : FEEDER_BRIGHTNESS_DEFAULT;
  /* Versions before six keep the original five-second display time. */
  uint8_t const status_seconds = has_status_duration ? record[STATUS_DURATION_OFFSET]
                                                    : STATUS_MESSAGE_DEFAULT_SECONDS;
  if (status_seconds < STATUS_MESSAGE_MIN_SECONDS || status_seconds > STATUS_MESSAGE_MAX_SECONDS ||
      !has_signature() || record[checksum_offset] != checksum(checksum_offset) ||
      backlight >= FEEDER_BACKLIGHT_COUNT || brightness < FEEDER_BRIGHTNESS_MIN ||
      brightness > FEEDER_BRIGHTNESS_MAX || brightness % FEEDER_BRIGHTNESS_STEP != 0u) {
    return false;
  }
  /* Stage motor preferences alongside filament validation so a corrupt
   * record cannot partially update the live controller.
   */
  feeder_stepper_settings_t motors[FEEDER_CHANNEL_COUNT];
  feeder_sensor_settings_t sensors[FEEDER_CHANNEL_COUNT];
  uint16_t thresholds[FEEDER_CHANNEL_COUNT][FEEDER_STALL_DIRECTIONS];
  /* Validate all on-card values before changing any runtime settings.
   */
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * i;
    const uint8_t *motor = record + STEPPER_OFFSET + STEPPER_RECORD_BYTES * i;
    motors[i] = stepper_defaults;
    if (has_stepper) {
      motors[i].current = motor[STEPPER_CURRENT_FIELD];
      motors[i].jog = motor[STEPPER_JOG_FIELD];
      /* The low jog byte stayed in place so older lengths restore exactly. */
      if (has_feed_rate) {
        motors[i].jog |= (uint16_t)record[JOG_HIGH_OFFSET + i] << JOG_BYTE_BITS;
        motors[i].feed_rate = record[FEED_RATE_OFFSET + i];
        if (motors[i].feed_rate < FEEDER_FEED_RATE_MIN || motors[i].feed_rate > FEEDER_FEED_RATE_MAX) {
          return false;
        }
      }
      /* Zero is a valid saved current and keeps the driver disabled. */
      if (motors[i].current > FEEDER_CURRENT_MAX || motors[i].jog < FEEDER_JOG_MIN || motors[i].jog > (has_feed_rate ? FEEDER_JOG_MAX : LEGACY_JOG_MAX)) {
        return false;
      }
    }
    /* Older formats keep the default. Reject out-of-range timeouts before
     * applying any settings from the record.
     */
    if (has_idle_timeout) {
      motors[i].idle_seconds = record[IDLE_TIMEOUT_OFFSET + i];
      if (motors[i].idle_seconds < FEEDER_IDLE_MIN_SECONDS || motors[i].idle_seconds > FEEDER_IDLE_MAX_SECONDS) {
        return false;
      }
    }
    /* Validate each field independently. Out-of-order points can be saved
     * during calibration and are checked when starting powered feedback. */
    sensors[i] = sensor_defaults;
    if (has_sensor) {
      const uint8_t *sensor = record + SENSOR_OFFSET + SENSOR_RECORD_BYTES * i;
      if (!decode_sensor_point(sensor + SENSOR_LOW_FIELD, &sensors[i].low) ||
          !decode_sensor_point(sensor + SENSOR_MID_FIELD, &sensors[i].midpoint) ||
          !decode_sensor_point(sensor + SENSOR_HIGH_FIELD, &sensors[i].high) ||
          sensor[SENSOR_REVERSED_FIELD] > true) {
        return false;
      }
      sensors[i].reversed = sensor[SENSOR_REVERSED_FIELD];
    }
    /* Legacy files, including v9, keep their other preferences and start
     * with the diagnostic default. The retired wizard used a separate
     * clearance value and its results do not set the manual thresholds.
     */
    for (uint8_t dir = 0u; dir < FEEDER_STALL_DIRECTIONS; ++dir) {
      thresholds[i][dir] = FEEDER_STALL_DEFAULT;
      if (has_stall) {
        const uint8_t *setting = record + STALL_OFFSET + STALL_RECORD_BYTES * i +
                                 STALL_SETTING_BYTES * dir;
        thresholds[i][dir] = *setting | ((uint16_t)setting[STALL_HIGH_BYTE] << STALL_BYTE_BITS);
        if (thresholds[i][dir] > FEEDER_STALL_MAX) {
          return false;
        }
      }
    }
    if ((fields[FILAMENT_PRESENCE_FIELD] != FEEDER_FILAMENT_LOADED &&
         fields[FILAMENT_PRESENCE_FIELD] != FEEDER_FILAMENT_UNLOADED) ||
        fields[FILAMENT_MATERIAL_FIELD] == FEEDER_MATERIAL_UNKNOWN ||
        fields[FILAMENT_MATERIAL_FIELD] >= FEEDER_MATERIAL_COUNT ||
        fields[FILAMENT_COLOR_FIELD] == FEEDER_COLOR_UNKNOWN || fields[FILAMENT_COLOR_FIELD] >= FEEDER_COLOR_COUNT) {
      return false;
    }
  }
  /* Commit the decoded fields only after every channel and the backlight
   * have passed validation.
   */
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * i;
    controller->stepper[i] = motors[i];
    controller->sensor[i] = sensors[i];
    /* Publish directional settings only after the whole record validates. */
    for (uint8_t dir = 0u; dir < FEEDER_STALL_DIRECTIONS; ++dir) {
      controller->stall_threshold[i][dir] = thresholds[i][dir];
    }
    controller->filament[i].presence = (feeder_filament_presence_t)fields[FILAMENT_PRESENCE_FIELD];
    controller->filament[i].material = (feeder_material_t)fields[FILAMENT_MATERIAL_FIELD];
    controller->filament[i].color = (feeder_color_t)fields[FILAMENT_COLOR_FIELD];
  }
  controller->backlight = (feeder_backlight_t)backlight;
  controller->brightness = brightness;
  controller->status_seconds = status_seconds;
  return true;
}

/* Compare the complete sector after the card reports programming finished,
 * including bytes beyond the structured settings fields.
 */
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
  /* Mount once per directory search and translate filesystem failures to
   * short panel messages.
   */
  if (!searching) {
    if (sd_card_state() != SD_CARD_READY) {
      *error = message_sd_init_failed;
      return true;
    }
    switch (fat_volume_mount(&volume)) {
    case FAT_MOUNT_READ_ERROR:
      *error = message_sd_boot_read_failed;
      return true;
    case FAT_MOUNT_UNSUPPORTED:
      *error = message_use_fat16_or_fat32;
      return true;
    case FAT_MOUNT_INVALID:
      *error = message_invalid_fat_volume;
      return true;
    case FAT_MOUNT_OK:
      break;
    }
    /* Reset the saved cursor and free-slot information for the new search.
     */
    directory_search.cluster = 0u;
    directory_search.clusters_visited = 0u;
    directory_search.sector = 0u;
    directory_search.free_block = 0u;
  }
  /* Advance the root search and read the settings block if the operation
   * needs existing contents.
   */
  fat_settings_result_t result = fat_volume_find_settings_block(&volume, &directory_search, block);
  searching = result == FAT_SETTINGS_SEARCHING;
  switch (result) {
  case FAT_SETTINGS_SEARCHING:
    return false;
  case FAT_SETTINGS_MISSING:
    settings_missing = true;
    *error = message_feeder_cfg_missing;
    break;
  case FAT_SETTINGS_INVALID:
    *error = message_check_feeder_cfg;
    break;
  case FAT_SETTINGS_FOUND:
    if (!initializing && !sd_card_read_block(*block, record)) {
      *error = message_sd_read_failed;
    }
    break;
  case FAT_SETTINGS_READ_ERROR:
    *error = message_sd_read_failed;
    break;
  }
  return true;
}

/* Record the need to save. The foreground service does the card I/O later.
 */
void feeder_settings_changed(const feeder_controller_t *controller, uint32_t now_ms) {
  dirty = true;
  status_message_show(message_sd_save_pending, now_ms,
                      controller->status_seconds);
}

/* Queue an explicit reset request so it can wait for existing writes.
 */
void feeder_settings_initialize_card(const feeder_controller_t *controller, uint32_t now_ms) {
  initialize_requested = true;
  status_message_show(message_sd_init_pending, now_ms,
                      controller->status_seconds);
}

/* Tell the panel to suspend clicks until initial loading or requested
 * initialization completes.
 */
bool feeder_settings_loading(void) { return !loaded || initialize_requested || initializing; }

void feeder_settings_service(feeder_controller_t *controller, uint32_t now_ms) {
  /* Report startup once while the SD transport brings the card online. */
  if (!startup_reported) {
    startup_reported = true;
    status_message_show(message_sd_starting, now_ms, controller->status_seconds);
  }

  uint32_t block;
  /* Finish and verify the in-flight write before reusing its buffers.
   * Preserve a newer pending edit or reset in the displayed status.
   */
  if (saving) {
    sd_write_state_t write = sd_card_write_state();
    if (write == SD_WRITE_BUSY) {
      return;
    }
    saving = false;
    bool verified = write == SD_WRITE_DONE && verify_saved_record();
    /* Clear the whole record for a reset. A normal save updates the
     * recognized fields over the sector read from the existing file.
     */
    if (initializing) {
      initializing = false;
      if (verified) {
        feeder_settings_defaults(controller);
      }
      status_message_show(verified ? message_sd_initialised : message_sd_reset_failed, now_ms,
                          controller->status_seconds);
    } else if (initialize_requested) {
      status_message_show(message_sd_init_pending, now_ms,
                          controller->status_seconds);
    } else if (dirty) {
      status_message_show(message_sd_save_pending, now_ms,
                          controller->status_seconds);
    } else {
      status_message_show(verified ? message_sd_saved : message_sd_save_failed, now_ms,
                          controller->status_seconds);
    }
    return;
  }

  /* Begin the requested reset by reinitializing the card and discarding
   * stale search state and queued edits.
   */
  if (initialize_requested) {
    initialize_requested = false;
    initializing = true;
    dirty = false;
    searching = false;
    sd_card_initialize();
    status_message_show(message_sd_initialising, now_ms,
                        controller->status_seconds);
    return;
  }
  /* Advance file creation and show the specific capacity or write result
   * when it completes.
   */
  if (creating) {
    fat_create_result_t result = fat_volume_service_create(&volume, &directory_search, record);
    if (result == FAT_CREATE_WORKING) {
      return;
    }
    creating = false;
    initializing = false;
    switch (result) {
    case FAT_CREATE_DONE:
      dirty = false;
      feeder_settings_defaults(controller);
      status_message_show(message_sd_initialised, now_ms,
                          controller->status_seconds);
      break;
    case FAT_CREATE_NO_SLOT:
      status_message_show(message_sd_root_full, now_ms,
                          controller->status_seconds);
      break;
    case FAT_CREATE_NO_SPACE:
      status_message_show(message_sd_card_full, now_ms,
                          controller->status_seconds);
      break;
    default:
      status_message_show(message_sd_create_failed, now_ms,
                          controller->status_seconds);
      break;
    }
    return;
  }
  /* Wait for card initialization before opening the file.
   * Ordinary service can return immediately when no edit is pending.
   */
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
  /* The first completed search is for startup restore. If it fails, keep the
   * existing defaults.
   */
  if (!loaded) {
    loaded = true;
    /* Start the success message only once the saved settings are restored.
     * Keep lookup errors and invalid records visible for diagnosis.
     */
    if (error) {
      status_message_show(error, now_ms,
                          controller->status_seconds);
    } else if (restore(controller)) {
      status_message_show(message_config_loaded, now_ms,
                          controller->status_seconds);
    } else {
      status_message_show(message_using_defaults, now_ms,
                          controller->status_seconds);
    }
    return;
  }
  /* A missing file can proceed only during explicit initialization. Other
   * lookup failures stop the operation.
   */
  if (error && !(initializing && settings_missing)) {
    dirty = false;
    initializing = false;
    status_message_show(error, now_ms,
                        controller->status_seconds);
    return;
  }
  /* Guard an unfamiliar nonblank record against an ordinary preference save.
   */
  if (!initializing && !has_signature() && !blank_record()) {
    dirty = false;
    status_message_show(message_check_feeder_cfg, now_ms,
                        controller->status_seconds);
    return;
  }
  if (initializing) {
    for (uint16_t i = 0u; i < sizeof(record); ++i) {
      record[i] = 0u;
    }
  }
  /* Encode the current signature, version and fields, using default values
   * for a reset.
   */
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    record[i] = signature[i];
  }
  record[VERSION_OFFSET] = SETTINGS_VERSION;
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const feeder_filament_t *filament = initializing ? &defaults : &controller->filament[i];
    uint8_t *fields = record + FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * i;
    fields[FILAMENT_PRESENCE_FIELD] = (uint8_t)filament->presence;
    fields[FILAMENT_MATERIAL_FIELD] = (uint8_t)filament->material;
    fields[FILAMENT_COLOR_FIELD] = (uint8_t)filament->color;

    /* Encode each motor separately so editing one feeder preserves the
     * preferences of its neighbors.
     */
    const feeder_stepper_settings_t *motor = initializing ? &stepper_defaults : &controller->stepper[i];
    uint8_t *motor_fields = record + STEPPER_OFFSET + STEPPER_RECORD_BYTES * i;
    motor_fields[STEPPER_CURRENT_FIELD] = motor->current;
    motor_fields[STEPPER_JOG_FIELD] = (uint8_t)motor->jog;
    record[JOG_HIGH_OFFSET + i] = motor->jog >> JOG_BYTE_BITS;
    record[FEED_RATE_OFFSET + i] = motor->feed_rate;
    record[IDLE_TIMEOUT_OFFSET + i] = motor->idle_seconds;

    /* Encode the calibration for this feeder, including independent points
     * that have been saved before the other positions are adjusted. */
    const feeder_sensor_settings_t *sensor = initializing ? &sensor_defaults : &controller->sensor[i];
    uint8_t *sensor_fields = record + SENSOR_OFFSET + SENSOR_RECORD_BYTES * i;
    encode_sensor_point(sensor_fields + SENSOR_LOW_FIELD, sensor->low);
    encode_sensor_point(sensor_fields + SENSOR_MID_FIELD, sensor->midpoint);
    encode_sensor_point(sensor_fields + SENSOR_HIGH_FIELD, sensor->high);
    sensor_fields[SENSOR_REVERSED_FIELD] = sensor->reversed;

    /* Write each encoded setting in little-endian order. Retain the Off
     * sentinel as well as raw zero. Reset writes the same defaults as boot.
     */
    for (uint8_t dir = 0u; dir < FEEDER_STALL_DIRECTIONS; ++dir) {
      uint16_t const value = initializing ? FEEDER_STALL_DEFAULT : controller->stall_threshold[i][dir];
      uint8_t *setting = record + STALL_OFFSET + STALL_RECORD_BYTES * i + STALL_SETTING_BYTES * dir;
      *setting = (uint8_t)value;
      setting[STALL_HIGH_BYTE] = value >> STALL_BYTE_BITS;
    }
  }
  /* Store the enum as one byte so reset and the next boot agree on color. */
  record[BACKLIGHT_OFFSET] = (uint8_t)(initializing ? backlight_default : controller->backlight);
  record[BRIGHTNESS_OFFSET] = initializing ? FEEDER_BRIGHTNESS_DEFAULT : controller->brightness;
  /* Store the status dialog duration before computing the checksum over the record. */
  record[STATUS_DURATION_OFFSET] = initializing ? STATUS_MESSAGE_DEFAULT_SECONDS : controller->status_seconds;
  record[CHECKSUM_OFFSET] = checksum(CHECKSUM_OFFSET);
  /* Ask the FAT layer to allocate and publish the file only when the
   * explicit reset is creating a new record.
   */
  if (initializing && settings_missing) {
    fat_volume_begin_create();
    creating = true;
    saving = false;
    status_message_show(message_creating_feeder_cfg, now_ms,
                        controller->status_seconds);
    return;
  }
  if (!initializing) {
    dirty = false;
  }
  /* Remember which sector to verify and hand the prepared bytes to the SD
   * driver.
   */
  saving_block = block;
  saving = sd_card_start_write(saving_block, record);
  status_message_show(saving ? message_sd_saving : message_sd_save_failed, now_ms,
                      controller->status_seconds);
  if (!saving) {
    initializing = false;
  } else if (initializing) {
    dirty = false;
  }
}
