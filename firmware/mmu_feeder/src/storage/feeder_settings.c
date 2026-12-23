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
/* Use the same safe startup values for startup and SD initialization. */
static const feeder_stepper_settings_t stepper_defaults = {
    .current = FEEDER_CURRENT_DEFAULT,
    .jog = FEEDER_JOG_MIN,
    .idle_seconds = FEEDER_IDLE_DEFAULT_SECONDS,
    .feed_rate = FEEDER_FEED_RATE_DEFAULT,
    .drive_reversed = false,
};
/* Keep startup and reset calibration consistent with the original fixture. */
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
  SETTINGS_LEGACY_DIRECTION_VERSION = 13u, /* Motor bytes store current only. */
  SETTINGS_VERSION = 14u, /* Each current byte also stores drive polarity. */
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
  /* Panel backlight enum follows the final filament record. */
  BACKLIGHT_OFFSET = FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * FEEDER_CHANNEL_COUNT,
  /* Motor records start after the backlight byte. */
  STEPPER_OFFSET = BACKLIGHT_OFFSET + 1u,
  STEPPER_CURRENT_FIELD = 0u, /* Current in 1/32 units and the drive polarity flag. */
  STEPPER_DRIVE_REVERSED_BIT = 1u << 7u, /* High bit flips the electrical DIR levels. */
  STEPPER_CURRENT_MASK = STEPPER_DRIVE_REVERSED_BIT - 1u, /* Low bits store 0–32 current units. */
  STEPPER_JOG_FIELD = 1u,     /* Low byte of jog length in groups of 100 STEP pulses. */
  STEPPER_RECORD_BYTES = 2u,  /* Byte stride between motor records. */
  /* Hold timeout in whole seconds per feeder. */
  IDLE_TIMEOUT_OFFSET = STEPPER_OFFSET + STEPPER_RECORD_BYTES * FEEDER_CHANNEL_COUNT,
  /* Panel brightness in percent. */
  BRIGHTNESS_OFFSET = IDLE_TIMEOUT_OFFSET + FEEDER_CHANNEL_COUNT,
  STATUS_DURATION_OFFSET = BRIGHTNESS_OFFSET + 1u, /* Dialog duration in seconds. */
  JOG_HIGH_OFFSET = STATUS_DURATION_OFFSET + 1u, /* Upper jog length byte per feeder. */
  FEED_RATE_OFFSET = JOG_HIGH_OFFSET + FEEDER_CHANNEL_COUNT, /* One shared rate per feeder in 100 pulses/s units. */
  SENSOR_OFFSET = FEED_RATE_OFFSET + FEEDER_CHANNEL_COUNT, /* Start of the Hall ADC records. */
  SENSOR_LOW_FIELD = 0u, /* Two bytes for the lowest ADC count. */
  SENSOR_MID_FIELD = 2u, /* Two bytes for the deflection setpoint. */
  SENSOR_HIGH_FIELD = 4u, /* Two bytes for the highest ADC count. */
  SENSOR_REVERSED_FIELD = 6u, /* Zero for rising counts toward feed, one for falling. */
  SENSOR_RECORD_BYTES = 7u, /* Stride between adjacent feeder calibrations. */
  SENSOR_HIGH_BYTE = 1u, /* High-byte index in each little-endian ADC field. */
  SENSOR_BYTE_BITS = 8u, /* Shift between the two ADC field bytes. */
  SENSOR_MAX_CODE = FEEDER_ADC_MAX_COUNTS - FEEDER_ADC_MIN_COUNTS, /* Maximum biased code. */
  CHECKSUM_OFFSET = SENSOR_OFFSET + SENSOR_RECORD_BYTES * FEEDER_CHANNEL_COUNT, /* CRC follows the last Hall record. */
  JOG_BYTE_BITS = 8u, /* Shift between low and high bytes of the jog length. */
  /* Process eight bits for each byte mixed into the checksum. */
  SETTINGS_CRC_BITS = 8u,
  /* The outgoing bit determines whether to apply the polynomial. */
  SETTINGS_CRC_HIGH_BIT = 1u << 7u,
  /* Low terms of the CRC-8 polynomial x^8 + x^2 + x + 1. */
  SETTINGS_CRC_POLYNOMIAL = 0x07u,
};

_Static_assert(CHECKSUM_OFFSET + 1u == FEEDER_SETTINGS_IMAGE_BYTES,
               "Settings image size must include the final CRC byte");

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
  }
  controller->backlight = backlight_default;
  controller->brightness = FEEDER_BRIGHTNESS_DEFAULT;
  controller->status_seconds = STATUS_MESSAGE_DEFAULT_SECONDS;
}

/* An eight-bit cyclic redundancy check (CRC) uses polynomial 0x07 to detect
 * changes to the preceding bytes. Mix each byte into the accumulator and
 * process its eight bits.
 */
static uint8_t checksum(const uint8_t *record, uint8_t length) {
  uint8_t crc = 0u;
  for (uint8_t i = 0; i < length; ++i) {
    crc ^= record[i];
    for (uint8_t bit = 0; bit < SETTINGS_CRC_BITS; ++bit) {
      crc = (uint8_t)((crc << 1u) ^ ((crc & SETTINGS_CRC_HIGH_BIT) ? SETTINGS_CRC_POLYNOMIAL : 0u));
    }
  }
  return crc;
}

/* Require the three identifying bytes and a supported settings version.
 */
static bool has_signature(const uint8_t *record) {
  /* Check each identifying byte before interpreting the version.
   */
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    if (record[i] != signature[i]) {
      return false;
    }
  }
  /* The legacy record has the same size and CRC position, so it can be
   * loaded directly and upgraded when settings are next saved. */
  return record[VERSION_OFFSET] == SETTINGS_VERSION ||
         record[VERSION_OFFSET] == SETTINGS_LEGACY_DIRECTION_VERSION;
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

bool feeder_settings_import(feeder_controller_t *controller,
                            const uint8_t record[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* Accept supported records and validate their global preferences
   * before copying any fields into the controller. */
  uint8_t const backlight = record[BACKLIGHT_OFFSET];
  uint8_t const brightness = record[BRIGHTNESS_OFFSET];
  uint8_t const status_seconds = record[STATUS_DURATION_OFFSET];
  if (!has_signature(record) || record[CHECKSUM_OFFSET] != checksum(record, CHECKSUM_OFFSET) ||
      status_seconds < STATUS_MESSAGE_MIN_SECONDS || status_seconds > STATUS_MESSAGE_MAX_SECONDS ||
      backlight >= FEEDER_BACKLIGHT_COUNT || brightness < FEEDER_BRIGHTNESS_MIN ||
      brightness > FEEDER_BRIGHTNESS_MAX || brightness % FEEDER_BRIGHTNESS_STEP != 0u) {
    return false;
  }
  /* Stage motor preferences alongside filament validation so a corrupt
   * record cannot partially update the live controller.
   */
  feeder_stepper_settings_t motors[FEEDER_CHANNEL_COUNT];
  feeder_sensor_settings_t sensors[FEEDER_CHANNEL_COUNT];
  bool const has_drive_direction = record[VERSION_OFFSET] == SETTINGS_VERSION;
  /* Validate all on-card values before changing any runtime settings.
   */
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const uint8_t *fields = record + FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * i;
    const uint8_t *motor = record + STEPPER_OFFSET + STEPPER_RECORD_BYTES * i;
    /* Decode the full motor record. Zero current keeps the driver disabled. */
    /* Legacy current bytes are validated in full. For current records,
     * split out the high bit before validating the current limit. */
    uint8_t const drive = motor[STEPPER_CURRENT_FIELD];
    motors[i].current = has_drive_direction ? drive & STEPPER_CURRENT_MASK : drive;
    motors[i].drive_reversed = has_drive_direction && (drive & STEPPER_DRIVE_REVERSED_BIT) != 0u;
    motors[i].jog = motor[STEPPER_JOG_FIELD] | ((uint16_t)record[JOG_HIGH_OFFSET + i] << JOG_BYTE_BITS);
    motors[i].feed_rate = record[FEED_RATE_OFFSET + i];
    motors[i].idle_seconds = record[IDLE_TIMEOUT_OFFSET + i];
    if (motors[i].current > FEEDER_CURRENT_MAX ||
        motors[i].jog < FEEDER_JOG_MIN || motors[i].jog > FEEDER_JOG_MAX ||
        motors[i].feed_rate < FEEDER_FEED_RATE_MIN || motors[i].feed_rate > FEEDER_FEED_RATE_MAX ||
        motors[i].idle_seconds < FEEDER_IDLE_MIN_SECONDS || motors[i].idle_seconds > FEEDER_IDLE_MAX_SECONDS) {
      return false;
    }
    /* Validate each Hall point's encoding independently. The servo checks
     * point ordering before enabling motion. */
    const uint8_t *sensor = record + SENSOR_OFFSET + SENSOR_RECORD_BYTES * i;
    if (!decode_sensor_point(sensor + SENSOR_LOW_FIELD, &sensors[i].low) ||
        !decode_sensor_point(sensor + SENSOR_MID_FIELD, &sensors[i].midpoint) ||
        !decode_sensor_point(sensor + SENSOR_HIGH_FIELD, &sensors[i].high) ||
        sensor[SENSOR_REVERSED_FIELD] > true) {
      return false;
    }
    sensors[i].reversed = sensor[SENSOR_REVERSED_FIELD];

    /* Reject unknown spool metadata before committing any channel. */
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
    controller->filament[i].presence = (feeder_filament_presence_t)fields[FILAMENT_PRESENCE_FIELD];
    controller->filament[i].material = (feeder_material_t)fields[FILAMENT_MATERIAL_FIELD];
    controller->filament[i].color = (feeder_color_t)fields[FILAMENT_COLOR_FIELD];
  }
  controller->backlight = (feeder_backlight_t)backlight;
  controller->brightness = brightness;
  controller->status_seconds = status_seconds;
  return true;
}

/* Share the on-card encoding with USB configuration snapshots. */
void feeder_settings_export(const feeder_controller_t *controller,
                            uint8_t record[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* Start with the signature and format version before encoding fields. */
  for (uint8_t i = 0; i < sizeof(signature); ++i) {
    record[i] = signature[i];
  }
  record[VERSION_OFFSET] = SETTINGS_VERSION;
  for (uint8_t i = 0; i < FEEDER_CHANNEL_COUNT; ++i) {
    const feeder_filament_t *filament = &controller->filament[i];
    uint8_t *fields = record + FILAMENT_OFFSET + FILAMENT_RECORD_BYTES * i;
    fields[FILAMENT_PRESENCE_FIELD] = (uint8_t)filament->presence;
    fields[FILAMENT_MATERIAL_FIELD] = (uint8_t)filament->material;
    fields[FILAMENT_COLOR_FIELD] = (uint8_t)filament->color;

    /* Encode each motor separately so editing one feeder preserves the
     * preferences of its neighbors.
     */
    const feeder_stepper_settings_t *motor = &controller->stepper[i];
    uint8_t *motor_fields = record + STEPPER_OFFSET + STEPPER_RECORD_BYTES * i;
    /* Pack drive polarity with current to preserve the USB image size and
     * keep Hall polarity in its independent calibration field. */
    motor_fields[STEPPER_CURRENT_FIELD] = motor->current |
        (motor->drive_reversed ? STEPPER_DRIVE_REVERSED_BIT : 0u);
    motor_fields[STEPPER_JOG_FIELD] = (uint8_t)motor->jog;
    record[JOG_HIGH_OFFSET + i] = motor->jog >> JOG_BYTE_BITS;
    record[FEED_RATE_OFFSET + i] = motor->feed_rate;
    record[IDLE_TIMEOUT_OFFSET + i] = motor->idle_seconds;

    /* Encode the calibration for this feeder, including independent points
     * that have been saved before the other positions are adjusted. */
    const feeder_sensor_settings_t *sensor = &controller->sensor[i];
    uint8_t *sensor_fields = record + SENSOR_OFFSET + SENSOR_RECORD_BYTES * i;
    encode_sensor_point(sensor_fields + SENSOR_LOW_FIELD, sensor->low);
    encode_sensor_point(sensor_fields + SENSOR_MID_FIELD, sensor->midpoint);
    encode_sensor_point(sensor_fields + SENSOR_HIGH_FIELD, sensor->high);
    sensor_fields[SENSOR_REVERSED_FIELD] = sensor->reversed;

  }
  /* Store the enum as one byte so reset and the next boot agree on color. */
  record[BACKLIGHT_OFFSET] = (uint8_t)controller->backlight;
  record[BRIGHTNESS_OFFSET] = controller->brightness;
  /* Store the status dialog duration before computing the checksum over the record. */
  record[STATUS_DURATION_OFFSET] = controller->status_seconds;
  record[CHECKSUM_OFFSET] = checksum(record, CHECKSUM_OFFSET);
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
    } else if (feeder_settings_import(controller, record)) {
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
  if (!initializing && !has_signature(record) && !blank_record()) {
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
  /* Stage defaults for SD initialization without changing live preferences
   * until the card confirms the write. */
  if (initializing) {
    feeder_controller_t reset_settings;
    feeder_settings_defaults(&reset_settings);
    feeder_settings_export(&reset_settings, record);
  } else {
    feeder_settings_export(controller, record);
  }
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
