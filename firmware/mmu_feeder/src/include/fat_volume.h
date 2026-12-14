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
  /* Absolute SD block of the first allocation table this driver uses. With
   * FAT32 mirroring disabled, this is the selected active table.
   */
  uint32_t fat_start_block;
  /* Absolute SD block where the data area starts, corresponding to cluster
   * two.
   */
  uint32_t data_start_block;
  /* Number of logical sectors occupied by one allocation table copy. */
  uint32_t fat_sectors;
  /* Absolute block of the optional FAT32 FSInfo allocation-hint sector.
   * Zero means no usable hints sector.
   */
  uint32_t fsinfo_block;
  /* Absolute block of the first root directory sector. */
  uint32_t root_start_block;
  /* First cluster in the FAT32 root directory chain. Zero for the fixed
   * FAT16 root.
   */
  uint32_t root_cluster;
  /* Number of data clusters in the volume. Used to validate cluster
   * numbers and limit chain traversal.
   */
  uint32_t cluster_count;
  /* Length of the fixed FAT16 root in sectors, or the number of sectors in
   * one FAT32 root cluster.
   */
  uint16_t root_sectors;
  /* Number of consecutive logical sectors per allocation cluster. */
  uint8_t sectors_per_cluster;
  /* Number of allocation table copies to update. One when FAT32 mirroring
   * is disabled.
   */
  uint8_t fat_copies;
  /* True for the FAT16 layout and false for the FAT32 layout. */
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
  /* Current FAT32 directory cluster. Zero starts a new search at the root
   * and is also used for the fixed FAT16 root.
   */
  uint32_t cluster;
  /* Number of FAT32 chain hops attempted. Bounded by the data-cluster
   * count to reject cyclic chains.
   */
  uint32_t clusters_visited;
  /* Absolute SD block containing the first reusable directory slot. Zero
   * means no slot has been found.
   */
  uint32_t free_block;
  /* Zero-based sector index within the FAT16 root area or the current
   * FAT32 root cluster.
   */
  uint16_t sector;
  /* Byte offset of the reusable directory slot within free_block. Used
   * once free_block identifies a slot.
   */
  uint16_t free_offset;
  /* Original first byte of the reusable slot. Zero marks an unused slot
   * and 0xE5 marks a deleted entry. Creation rechecks this byte before
   * writing.
   */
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
