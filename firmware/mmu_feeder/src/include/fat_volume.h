/* Minimal FAT16/FAT32 access for a one-sector FEEDER.CFG. Mount describes
 * the card layout. A caller-owned search cursor lets repeated calls inspect
 * one part of the directory at a time, and records a free slot for optional
 * creation.
 */

#ifndef FAT_VOLUME_H
#define FAT_VOLUME_H

#include <stdbool.h>
#include <stdint.h>

/* Validated sector positions and allocation geometry after mounting the
 * card.
 */
typedef struct {
  uint32_t fat_start_block;
  uint32_t data_start_block;
  uint32_t fat_sectors;
  uint32_t fsinfo_block;
  uint32_t root_start_block;
  uint32_t root_cluster;
  uint32_t cluster_count;
  uint16_t root_sectors;
  uint8_t sectors_per_cluster;
  uint8_t fat_copies;
  bool fat16;
} fat_volume_t;

typedef enum {
  FAT_MOUNT_OK,
  FAT_MOUNT_READ_ERROR,
  FAT_MOUNT_UNSUPPORTED,
  FAT_MOUNT_INVALID
} fat_mount_result_t;

fat_mount_result_t fat_volume_mount(fat_volume_t *volume);
typedef enum {
  FAT_SETTINGS_SEARCHING,
  FAT_SETTINGS_FOUND,
  FAT_SETTINGS_MISSING,
  FAT_SETTINGS_INVALID,
  FAT_SETTINGS_READ_ERROR
} fat_settings_result_t;

/* Zero-initialize this cursor before a search. A successful miss can
 * identify a free root slot for creation.
 */
typedef struct {
  uint32_t cluster;
  uint32_t clusters_visited;
  uint32_t free_block;
  uint16_t sector;
  uint16_t free_offset;
  uint8_t free_marker;
} fat_directory_search_t;

fat_settings_result_t fat_volume_find_settings_block(
    const fat_volume_t *volume, fat_directory_search_t *search, uint32_t *block);

typedef enum {
  FAT_CREATE_WORKING,
  FAT_CREATE_DONE,
  FAT_CREATE_NO_SLOT,
  FAT_CREATE_NO_SPACE,
  FAT_CREATE_ERROR
} fat_create_result_t;

/* Begin once after a completed search reports FAT_SETTINGS_MISSING. */
void fat_volume_begin_create(void);
/* Call repeatedly with a stable 512-byte record until the result is no
 * longer FAT_CREATE_WORKING.
 */
fat_create_result_t fat_volume_service_create(const fat_volume_t *volume,
    const fat_directory_search_t *search, const uint8_t *record);

#endif
