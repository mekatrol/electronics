/* FAT (File Allocation Table) filesystems store data in sectors and allocate
 * groups of sectors called clusters. The allocation table says whether each
 * cluster is free, terminal or followed by another cluster. This module
 * locates or creates one settings file in the root directory.
 */

#include <stdbool.h>
#include <stdint.h>

#include "fat_volume.h"
#include "sd_card.h"

enum {
  /* Logical sector size supported by this volume reader. */
  FAT_SECTOR_BYTES = 512u,
  /* Cluster numbers zero and one are reserved in both FAT variants. */
  FAT_FIRST_DATA_CLUSTER = 2u,
  /* Volumes with fewer data clusters use FAT12. */
  FAT16_MIN_CLUSTERS = 4085u,
  /* Volumes at or above this threshold use FAT32. */
  FAT32_MIN_CLUSTERS = 65525u,
  /* Upper cluster count accepted by this FAT32 reader. */
  FAT32_MAX_CLUSTERS = 0x0FFFFFEEu,
  /* A FAT16 allocation-table entry occupies two bytes. */
  FAT16_ENTRY_BYTES = 2u,
  /* A FAT32 allocation-table entry occupies four bytes. */
  FAT32_ENTRY_BYTES = 4u,
  /* Only the low 28 bits of a FAT32 entry encode the cluster value. */
  FAT32_CLUSTER_MASK = 0x0FFFFFFFu,
  /* First FAT16 entry value that signals the end of a cluster chain. */
  FAT16_CHAIN_END = 0xFFF8u,
  /* First FAT32 entry value that signals the end of a cluster chain. */
  FAT32_CHAIN_END = 0x0FFFFFF8u,
  /* Size of each short-name directory slot, including metadata. */
  FAT_DIRECTORY_ENTRY_BYTES = 32u,
  /* Number of complete directory slots in one supported logical sector. */
  FAT_DIRECTORY_ENTRIES_PER_SECTOR = FAT_SECTOR_BYTES / FAT_DIRECTORY_ENTRY_BYTES,
  /* First name byte marking this slot and all following slots unused. */
  FAT_DIRECTORY_UNUSED = 0u,
  /* First name byte marking a deleted slot that can be reused. */
  FAT_DIRECTORY_DELETED = 0xE5u,
  /* Byte offset of the directory slot’s attributes. */
  FAT_DIRECTORY_ATTRIBUTES = 11u,
  /* The file cannot be modified. */
  FAT_ATTRIBUTE_READ_ONLY = 1u << 0u,
  /* The entry describes a volume label. */
  FAT_ATTRIBUTE_VOLUME_LABEL = 1u << 3u,
  /* The entry describes a directory. */
  FAT_ATTRIBUTE_DIRECTORY = 1u << 4u,
  /* Mark the created settings file as modified for backup. */
  FAT_ATTRIBUTE_ARCHIVE = 1u << 5u,
  /* Creation date field in a short-name directory slot. */
  FAT_DIRECTORY_CREATE_DATE = 16u,
  /* Last access date field in a short-name directory slot. */
  FAT_DIRECTORY_ACCESS_DATE = 18u,
  /* High word of the starting cluster, used by FAT32. */
  FAT_DIRECTORY_CLUSTER_HIGH = 20u,
  /* Last modification date field in a short-name directory slot. */
  FAT_DIRECTORY_WRITE_DATE = 24u,
  /* Low word of the starting cluster. */
  FAT_DIRECTORY_CLUSTER_LOW = 26u,
  /* Four-byte little-endian file length, excluding allocation padding. */
  FAT_DIRECTORY_FILE_SIZE = 28u,
  /* Packed FAT date for 1980-01-01, used without a real-time clock. */
  FAT_FIRST_VALID_DATE = 0x21u,
  /* Byte offset of the trailing signature in boot sectors and MBRs. */
  BOOT_SIGNATURE_OFFSET = FAT_SECTOR_BYTES - 2u,
  /* Expected little-endian boot signature, stored as bytes 55 AA. */
  BOOT_SIGNATURE = 0xAA55u,
  /* First opcode of a boot sector using a short jump. */
  BOOT_SHORT_JUMP = 0xEBu,
  /* First opcode of a boot sector using a near jump. */
  BOOT_NEAR_JUMP = 0xE9u,
  /* Start of the four-entry master boot record partition table. */
  MBR_PARTITION_TABLE = 446u,
  /* Byte stride between consecutive partition entries. */
  MBR_PARTITION_BYTES = 16u,
  /* Partition type byte within a partition entry. */
  MBR_PARTITION_TYPE = 4u,
  /* Little-endian starting logical block address within an entry. */
  MBR_PARTITION_START = 8u,
  /* Little-endian partition size in logical sectors within an entry. */
  MBR_PARTITION_LENGTH = 12u,
  /* Partition type for the older small FAT16 layout. */
  MBR_FAT16_SMALL = 0x04u,
  /* Partition type for FAT16. */
  MBR_FAT16 = 0x06u,
  /* FAT16 partition type using logical block addressing (LBA). */
  MBR_FAT16_LBA = 0x0Eu,
  /* Partition type for FAT32. */
  MBR_FAT32 = 0x0Bu,
  /* FAT32 partition type using logical block addressing. */
  MBR_FAT32_LBA = 0x0Cu,
  /* Bytes per logical sector in the BIOS Parameter Block (BPB). */
  BPB_SECTOR_BYTES = 11u,
  /* Logical sectors per allocation cluster. */
  BPB_CLUSTER_SECTORS = 13u,
  /* Reserved sectors before the first allocation table. */
  BPB_RESERVED_SECTORS = 14u,
  /* Number of allocation table copies. */
  BPB_TABLE_COUNT = 16u,
  /* Capacity of the fixed FAT16 root directory. */
  BPB_ROOT_ENTRIES = 17u,
  /* Total sector count when it fits in the 16-bit field. */
  BPB_TOTAL_SECTORS_16 = 19u,
  /* Sectors per FAT16 table. */
  BPB_TABLE_SECTORS_16 = 22u,
  /* Total sector count when the 16-bit field is zero. */
  BPB_TOTAL_SECTORS_32 = 32u,
  /* Sectors per FAT32 table. */
  BPB_TABLE_SECTORS_32 = 36u,
  /* FAT32 flags controlling mirroring and active-table selection. */
  BPB_FAT32_FLAGS = 40u,
  /* Starting cluster of the FAT32 root directory. */
  BPB_ROOT_CLUSTER = 44u,
  /* Sector number of the optional FAT32 allocation hints. */
  BPB_FSINFO_SECTOR = 48u,
  /* When set, update only the FAT32 table selected in the low bits. */
  FAT32_MIRRORING_DISABLED = 1u << 7u,
  /* Select the active table number from the FAT32 flags. */
  FAT32_ACTIVE_TABLE_MASK = 0x0Fu,
  /* Signature at the start of the FAT32 allocation hints sector. */
  FSINFO_LEAD_SIGNATURE = 0x41615252u,
  /* Offset of the signature preceding the allocation hints. */
  FSINFO_STRUCTURE_OFFSET = 484u,
  /* Expected signature before the allocation hint fields. */
  FSINFO_STRUCTURE_SIGNATURE = 0x61417272u,
  /* Offset of the cached number of free clusters. */
  FSINFO_FREE_COUNT_OFFSET = 488u,
  /* Offset of the suggested next free cluster. */
  FSINFO_NEXT_FREE_OFFSET = 492u,
  /* Offset of the final FAT32 allocation hints signature. */
  FSINFO_TRAIL_OFFSET = 508u,
  /* Expected signature at the end of the hints sector. */
  FSINFO_TRAIL_SIGNATURE = 0xAA550000u,
};

/* Reuse one 512-byte scratch sector. The settings service owns this module's
 * operations and advances them serially.
 */
static uint8_t sector[FAT_SECTOR_BYTES];
static const char settings_name[] = "FEEDER  CFG";

/* Clusters zero and one are reserved. The first allocated data cluster,
 * number two, begins at the data region's first sector.
 */
static uint32_t cluster_block(const fat_volume_t *volume, uint32_t cluster)
{
  return volume->data_start_block +
         (cluster - FAT_FIRST_DATA_CLUSTER) * volume->sectors_per_cluster;
}

/* Decode little-endian fields explicitly because on-card fields can begin at
 * unaligned byte offsets.
 */
static uint16_t read_u16(uint8_t const *source)
{
  return (uint16_t)source[0] | ((uint16_t)source[1] << 8u);
}

/* Combine the four bytes with the least significant byte first.
 */
static uint32_t read_u32(uint8_t const *source)
{
  return (uint32_t)source[0] | ((uint32_t)source[1] << 8u) |
         ((uint32_t)source[2] << 16u) | ((uint32_t)source[3] << 24u);
}

/* Recognize partition type bytes for FAT16 and FAT32, including their
 * logical block-addressing variants.
 */
static bool fat_partition(uint8_t type)
{
  return type == MBR_FAT16_SMALL || type == MBR_FAT16 || type == MBR_FAT16_LBA ||
         type == MBR_FAT32 || type == MBR_FAT32_LBA;
}

fat_mount_result_t fat_volume_mount(fat_volume_t *volume)
{
  /* Sector zero can be either the filesystem boot sector or a master boot
   * record (MBR) describing partitions. Start with the direct-volume layout.
   */
  uint32_t partition_start = 0u;
  uint32_t partition_size = UINT32_MAX;
  if (!sd_card_read_block(0u, sector)) {
    return FAT_MOUNT_READ_ERROR;
  }
  if (read_u16(&sector[BOOT_SIGNATURE_OFFSET]) != BOOT_SIGNATURE) {
    return FAT_MOUNT_INVALID;
  }

  /* A FAT boot sector has a jump instruction and a 512-byte BPB sector size.
   * Prefer it to interpreting boot code as an MBR partition table. */
  if ((sector[0] != BOOT_SHORT_JUMP && sector[0] != BOOT_NEAR_JUMP) ||
      read_u16(&sector[BPB_SECTOR_BYTES]) != FAT_SECTOR_BYTES) {
    /* Examine the four 16-byte MBR partition entries and select the first
     * recognized FAT partition.
     */
    for (uint16_t offset = MBR_PARTITION_TABLE; offset < BOOT_SIGNATURE_OFFSET;
         offset += MBR_PARTITION_BYTES) {
      if (fat_partition(sector[offset + MBR_PARTITION_TYPE])) {
        partition_start = read_u32(&sector[offset + MBR_PARTITION_START]);
        partition_size = read_u32(&sector[offset + MBR_PARTITION_LENGTH]);
        break;
      }
    }
    if (partition_start == 0u) {
      return FAT_MOUNT_UNSUPPORTED;
    }
    if (partition_size == 0u || partition_size > UINT32_MAX - partition_start) {
      return FAT_MOUNT_INVALID;
    }
    if (!sd_card_read_block(partition_start, sector)) {
      return FAT_MOUNT_READ_ERROR;
    }
  }
  /* Check both layouts against the required ending signature and the
   * 512-byte sector size supported by the card driver.
   */
  if (read_u16(&sector[BOOT_SIGNATURE_OFFSET]) != BOOT_SIGNATURE ||
      read_u16(&sector[BPB_SECTOR_BYTES]) != FAT_SECTOR_BYTES) {
    return FAT_MOUNT_INVALID;
  }

  /* Read the BIOS Parameter Block, the boot-sector fields that describe the
   * filesystem layout. A FAT16 root has fixed 32-byte directory slots,
   * sixteen per sector.
   */
  uint8_t cluster_sectors = sector[BPB_CLUSTER_SECTORS];
  uint16_t reserved = read_u16(&sector[BPB_RESERVED_SECTORS]);
  uint8_t fat_count = sector[BPB_TABLE_COUNT];
  uint16_t root_entries = read_u16(&sector[BPB_ROOT_ENTRIES]);
  uint32_t fat_sectors = read_u16(&sector[BPB_TABLE_SECTORS_16]);
  bool fat16 = fat_sectors != 0u;
  uint16_t root_sectors = ((uint32_t)root_entries + FAT_DIRECTORY_ENTRIES_PER_SECTOR - 1u) /
                          FAT_DIRECTORY_ENTRIES_PER_SECTOR;
  uint32_t total = read_u16(&sector[BPB_TOTAL_SECTORS_16]);
  if (total == 0u) {
    total = read_u32(&sector[BPB_TOTAL_SECTORS_32]);
  }
  if (!fat16) {
    fat_sectors = read_u32(&sector[BPB_TABLE_SECTORS_32]);
  }
  /* Account for reserved sectors, FAT copies and the fixed root directory
   * before calculating data space. Widen the calculation so malformed sizes
   * cannot wrap into small valid-looking values.
   */
  uint64_t overhead = reserved + (uint64_t)fat_count * fat_sectors + root_sectors;
  if (cluster_sectors == 0u ||
      (cluster_sectors & (cluster_sectors - 1u)) != 0u ||
      reserved == 0u || fat_count == 0u || fat_sectors == 0u ||
      overhead >= total || total > partition_size) {
    return FAT_MOUNT_INVALID;
  }

  /* Check cluster count, table size and root bounds for the selected FAT
   * layout. FAT32 can name a single active FAT when mirroring is disabled.
   */
  uint32_t clusters = (total - (uint32_t)overhead) / cluster_sectors;
  uint32_t root_cluster = 0u;
  uint8_t active_fat = 0u;
  if (fat16) {
    if (clusters < FAT16_MIN_CLUSTERS || clusters >= FAT32_MIN_CLUSTERS) {
      return FAT_MOUNT_UNSUPPORTED;
    }
    if (root_entries == 0u || root_entries % FAT_DIRECTORY_ENTRIES_PER_SECTOR != 0u ||
        fat_sectors <= (clusters + 1u) / (FAT_SECTOR_BYTES / FAT16_ENTRY_BYTES)) {
      return FAT_MOUNT_INVALID;
    }
  } else {
    root_cluster = read_u32(&sector[BPB_ROOT_CLUSTER]);
    uint16_t flags = read_u16(&sector[BPB_FAT32_FLAGS]);
    active_fat = (flags & FAT32_MIRRORING_DISABLED) ? flags & FAT32_ACTIVE_TABLE_MASK : 0u;
    if (clusters < FAT32_MIN_CLUSTERS || clusters > FAT32_MAX_CLUSTERS || root_entries != 0u ||
        root_cluster < FAT_FIRST_DATA_CLUSTER ||
        root_cluster - FAT_FIRST_DATA_CLUSTER >= clusters ||
        fat_sectors <= (clusters + 1u) / (FAT_SECTOR_BYTES / FAT32_ENTRY_BYTES) ||
        active_fat >= fat_count) {
      return FAT_MOUNT_INVALID;
    }
  }

  /* Save validated sector locations for later operations. FAT32 can include
   * an optional FSInfo sector with allocation hints.
   */
  uint16_t fsinfo = fat16 ? 0u : read_u16(&sector[BPB_FSINFO_SECTOR]);
  volume->fsinfo_block = fsinfo != 0u && fsinfo < reserved ?
      partition_start + fsinfo : 0u;
  volume->fat_copies = !fat16 && (read_u16(&sector[BPB_FAT32_FLAGS]) & FAT32_MIRRORING_DISABLED) ?
      1u : fat_count;
  volume->fat_sectors = fat_sectors;
  volume->fat16 = fat16;
  volume->fat_start_block = partition_start + reserved + active_fat * fat_sectors;
  volume->data_start_block = partition_start + (uint32_t)overhead;
  volume->root_start_block = fat16 ? volume->data_start_block - root_sectors :
      volume->data_start_block + (root_cluster - FAT_FIRST_DATA_CLUSTER) * cluster_sectors;
  volume->root_sectors = fat16 ? root_sectors : cluster_sectors;
  volume->root_cluster = root_cluster;
  volume->cluster_count = clusters;
  volume->sectors_per_cluster = cluster_sectors;
  return FAT_MOUNT_OK;
}

/* A FAT32 entry has 28 usable bits. Ignore the upper nibble when
 * interpreting the allocation value.
 */
static uint32_t fat_value(const fat_volume_t *volume, const uint8_t *entry)
{
  return volume->fat16 ? read_u16(entry) : read_u32(entry) & FAT32_CLUSTER_MASK;
}

/* At or above this format-specific marker, a directory or file chain ends.
 */
static uint32_t fat_end(const fat_volume_t *volume)
{
  return volume->fat16 ? FAT16_CHAIN_END : FAT32_CHAIN_END;
}

/* Each cluster number indexes one entry, which is two bytes on FAT16 and
 * four on FAT32.
 */
static uint32_t fat_entry_offset(const fat_volume_t *volume, uint32_t cluster)
{
  return cluster * (volume->fat16 ? FAT16_ENTRY_BYTES : FAT32_ENTRY_BYTES);
}

static bool read_fat_entry(const fat_volume_t *volume, uint32_t cluster,
                           uint32_t *value)
{
  /* Divide the entry's byte offset into a sector index and a position within
   * that sector.
   */
  uint32_t offset = fat_entry_offset(volume, cluster);
  if (!sd_card_read_block(volume->fat_start_block + offset / FAT_SECTOR_BYTES, sector)) {
    return false;
  }
  *value = fat_value(volume, sector + offset % FAT_SECTOR_BYTES);
  return true;
}

fat_settings_result_t fat_volume_find_settings_block(
    const fat_volume_t *volume, fat_directory_search_t *search, uint32_t *block)
{
  /* Start at the root and keep a cursor across calls so each step reads at
   * most one directory sector or follows one chain link.
   */
  if (search->cluster == 0u) {
    search->cluster = volume->root_cluster;
  }
  /* FAT16 uses a fixed root area. FAT32 may continue into another cluster,
   * so validate the link and cap traversal to detect corrupt or cyclic
   * chains.
   */
  if (search->sector >= volume->root_sectors) {
    if (volume->fat16) {
      return FAT_SETTINGS_MISSING;
    }
    uint32_t next;
    if (!read_fat_entry(volume, search->cluster, &next)) {
      return FAT_SETTINGS_READ_ERROR;
    }
    if (next >= fat_end(volume)) {
      return FAT_SETTINGS_MISSING;
    }
    if (next < FAT_FIRST_DATA_CLUSTER || next - FAT_FIRST_DATA_CLUSTER >= volume->cluster_count ||
        ++search->clusters_visited >= volume->cluster_count) {
      return FAT_SETTINGS_INVALID;
    }
    search->cluster = next;
    search->sector = 0u;
    return FAT_SETTINGS_SEARCHING;
  }

  uint32_t directory_block = (volume->fat16 ? volume->root_start_block :
      cluster_block(volume, search->cluster)) + search->sector;
  if (!sd_card_read_block(directory_block, sector)) {
    return FAT_SETTINGS_READ_ERROR;
  }

  /* A directory entry occupies 32 bytes. Remember the first deleted or
   * unused slot for possible creation. A zero first byte also ends the list.
   */
  for (uint16_t offset = 0; offset < sizeof(sector); offset += FAT_DIRECTORY_ENTRY_BYTES) {
    const uint8_t *entry = &sector[offset];
    if ((entry[0] == FAT_DIRECTORY_UNUSED || entry[0] == FAT_DIRECTORY_DELETED) &&
        search->free_block == 0u) {
      search->free_block = directory_block;
      search->free_offset = offset;
      search->free_marker = entry[0];
    }
    if (entry[0] == FAT_DIRECTORY_UNUSED) {
      return FAT_SETTINGS_MISSING;
    }
    /* Match the space-padded 8.3 filename, stored as eight name bytes and
     * three extension bytes without a dot.
     */
    uint8_t index = 0u;
    while (index < sizeof(settings_name) - 1u &&
           entry[index] == (uint8_t)settings_name[index]) {
      ++index;
    }
    if (index != sizeof(settings_name) - 1u) {
      continue;
    }
    /* Require a regular one-sector file. Reject volume labels and
     * directories so later writes cannot target those structures.
     */
    if ((entry[FAT_DIRECTORY_ATTRIBUTES] &
         (FAT_ATTRIBUTE_READ_ONLY | FAT_ATTRIBUTE_VOLUME_LABEL |
          FAT_ATTRIBUTE_DIRECTORY)) != 0u ||
        read_u32(entry + FAT_DIRECTORY_FILE_SIZE) != FAT_SECTOR_BYTES) {
      return FAT_SETTINGS_INVALID;
    }
    /* Combine the low cluster number with the extra high bits present in
     * FAT32. Refuse directory clusters as file data.
     */
    uint32_t cluster = read_u16(entry + FAT_DIRECTORY_CLUSTER_LOW);
    if (!volume->fat16) {
      cluster |= (uint32_t)read_u16(entry + FAT_DIRECTORY_CLUSTER_HIGH) << 16u;
    }
    if (cluster < FAT_FIRST_DATA_CLUSTER ||
        cluster - FAT_FIRST_DATA_CLUSTER >= volume->cluster_count ||
        cluster == volume->root_cluster || cluster == search->cluster) {
      return FAT_SETTINGS_INVALID;
    }
    uint32_t next;
    if (!read_fat_entry(volume, cluster, &next)) {
      return FAT_SETTINGS_READ_ERROR;
    }
    /* Require a terminal FAT entry so the settings file cannot alias a
     * longer allocated chain.
     */
    if (next < fat_end(volume)) {
      return FAT_SETTINGS_INVALID;
    }
    *block = cluster_block(volume, cluster);
    return FAT_SETTINGS_FOUND;
  }
  ++search->sector;
  return FAT_SETTINGS_SEARCHING;
}

/* Creation proceeds over multiple service calls. Keep the data, allocation
 * table and directory writes in order so the directory is published last.
 */
typedef enum {
  CREATE_FIND_CLUSTER,
  CREATE_CHECK_FAT,
  CREATE_FSINFO,
  CREATE_DATA,
  CREATE_FAT,
  CREATE_DIRECTORY,
  CREATE_FINISH
} create_step_t;

static create_step_t create_step;
static uint32_t create_cluster;
static uint32_t write_block;
static uint8_t fat_copy;
static bool write_pending;
static uint8_t written_sector[FAT_SECTOR_BYTES];

/* Start looking for free data at the first legal cluster number and clear
 * the write-verification state.
 */
void fat_volume_begin_create(void)
{
  create_step = CREATE_FIND_CLUSTER;
  create_cluster = FAT_FIRST_DATA_CLUSTER;
  write_pending = false;
}

/* Write on-card integers byte by byte in little-endian order.
 */
static void write_u32(uint8_t *bytes, uint32_t value)
{
  for (uint8_t i = 0u; i < 4u; ++i) {
    bytes[i] = (uint8_t)(value >> (8u * i));
  }
}

/* Take a copy before submitting the sector so later verification has a
 * stable expected value even when scratch storage is reused.
 */
static bool start_verified_write(uint32_t block, const uint8_t *source)
{
  for (uint16_t i = 0u; i < sizeof(written_sector); ++i) {
    written_sector[i] = source[i];
  }
  write_block = block;
  write_pending = sd_card_start_write(block, source);
  return write_pending;
}

fat_create_result_t fat_volume_service_create(const fat_volume_t *volume,
    const fat_directory_search_t *search, const uint8_t *record)
{
  /* Creation requires an existing empty root slot. This firmware does not
   * grow the root directory.
   */
  if (search->free_block == 0u) {
    return FAT_CREATE_NO_SLOT;
  }
  /* Wait for the card's programming result, then read the same sector and
   * compare all bytes before advancing creation.
   */
  if (write_pending) {
    sd_write_state_t state = sd_card_write_state();
    if (state == SD_WRITE_BUSY) {
      return FAT_CREATE_WORKING;
    }
    write_pending = false;
    if (state != SD_WRITE_DONE || !sd_card_read_block(write_block, sector)) {
      return FAT_CREATE_ERROR;
    }
    for (uint16_t i = 0u; i < sizeof(sector); ++i) {
      if (sector[i] != written_sector[i]) {
        return FAT_CREATE_ERROR;
      }
    }
    return FAT_CREATE_WORKING;
  }

  uint32_t offset = fat_entry_offset(volume, create_cluster);
  uint32_t block = volume->fat_start_block + offset / FAT_SECTOR_BYTES;
  uint8_t *entry = sector + offset % FAT_SECTOR_BYTES;
  switch (create_step) {
    case CREATE_FIND_CLUSTER: {
      if (create_cluster - FAT_FIRST_DATA_CLUSTER >= volume->cluster_count ||
          create_cluster >= fat_end(volume) - 8u) {
        return FAT_CREATE_NO_SPACE;
      }
      if (!sd_card_read_block(block, sector)) {
        return FAT_CREATE_ERROR;
      }
      /* Scan at most one FAT sector per scheduler pass. */
      for (uint16_t i = offset % FAT_SECTOR_BYTES; i < FAT_SECTOR_BYTES;
           i += volume->fat16 ? FAT16_ENTRY_BYTES : FAT32_ENTRY_BYTES, ++create_cluster) {
        if (create_cluster - FAT_FIRST_DATA_CLUSTER >= volume->cluster_count ||
            create_cluster >= fat_end(volume) - 8u) {
          return FAT_CREATE_NO_SPACE;
        }
        if (create_cluster != volume->root_cluster &&
            fat_value(volume, &sector[i]) == 0u) {
          fat_copy = volume->fat_copies - 1u;
          create_step = CREATE_CHECK_FAT;
          break;
        }
      }
      break;
    }
    /* Confirm the chosen cluster is free in every applicable copy before
     * writing any allocation metadata.
     */
    case CREATE_CHECK_FAT:
      if (!sd_card_read_block(block + fat_copy * volume->fat_sectors, sector) ||
          fat_value(volume, entry) != 0u) {
        return FAT_CREATE_ERROR;
      }
      if (fat_copy == 0u) {
        create_step = CREATE_FSINFO;
      } else {
        --fat_copy;
      }
      break;
    /* If the optional FAT32 hints sector has all expected signatures, mark
     * its free count and next-free hint unknown so another filesystem can
     * recalculate them.
     */
    case CREATE_FSINFO:
      create_step = CREATE_DATA;
      if (volume->fsinfo_block == 0u) {
        break;
      }
      if (!sd_card_read_block(volume->fsinfo_block, sector)) {
        return FAT_CREATE_ERROR;
      }
      if (read_u32(sector) == FSINFO_LEAD_SIGNATURE &&
          read_u32(sector + FSINFO_STRUCTURE_OFFSET) == FSINFO_STRUCTURE_SIGNATURE &&
          read_u32(sector + FSINFO_TRAIL_OFFSET) == FSINFO_TRAIL_SIGNATURE) {
        write_u32(sector + FSINFO_FREE_COUNT_OFFSET, UINT32_MAX);
        write_u32(sector + FSINFO_NEXT_FREE_OFFSET, UINT32_MAX);
        if (!start_verified_write(volume->fsinfo_block, sector)) {
          return FAT_CREATE_ERROR;
        }
      }
      break;
    case CREATE_DATA:
      /* Publish the directory entry only after data and all FAT copies. */
      if (!start_verified_write(cluster_block(volume, create_cluster), record)) {
        return FAT_CREATE_ERROR;
      }
      fat_copy = volume->fat_copies - 1u;
      create_step = CREATE_FAT;
      break;
    /* Mark the allocated cluster terminal in each applicable FAT copy.
     * Preserve the upper reserved nibble in FAT32.
     */
    case CREATE_FAT:
      block += fat_copy * volume->fat_sectors;
      if (!sd_card_read_block(block, sector) || fat_value(volume, entry) != 0u) {
        return FAT_CREATE_ERROR;
      }
      entry[0] = 0xFFu;
      entry[1] = 0xFFu;
      if (!volume->fat16) {
        entry[2] = 0xFFu;
        entry[3] |= 0x0Fu;
      }
      if (!start_verified_write(block, sector)) {
        return FAT_CREATE_ERROR;
      }
      if (fat_copy == 0u) {
        create_step = CREATE_DIRECTORY;
      } else {
        --fat_copy;
      }
      break;
    /* Read the directory sector again and check the saved free-slot marker
     * before changing it.
     */
    case CREATE_DIRECTORY:
      if (!sd_card_read_block(search->free_block, sector)) {
        return FAT_CREATE_ERROR;
      }
      entry = sector + search->free_offset;
      if (entry[0] != search->free_marker) {
        return FAT_CREATE_ERROR;
      }
      /* Construct the short directory entry with archive attribute, a valid
       * placeholder date, starting cluster and size.
       */
      for (uint8_t i = 0u; i < FAT_DIRECTORY_ENTRY_BYTES; ++i) {
        entry[i] = i < sizeof(settings_name) - 1u ? (uint8_t)settings_name[i] : 0u;
      }
      entry[FAT_DIRECTORY_ATTRIBUTES] = FAT_ATTRIBUTE_ARCHIVE;
      entry[FAT_DIRECTORY_CREATE_DATE] = FAT_FIRST_VALID_DATE;
      entry[FAT_DIRECTORY_ACCESS_DATE] = FAT_FIRST_VALID_DATE;
      entry[FAT_DIRECTORY_WRITE_DATE] = FAT_FIRST_VALID_DATE;
      entry[FAT_DIRECTORY_CLUSTER_HIGH] = (uint8_t)(create_cluster >> 16u);
      entry[FAT_DIRECTORY_CLUSTER_HIGH + 1u] = (uint8_t)(create_cluster >> 24u);
      entry[FAT_DIRECTORY_CLUSTER_LOW] = (uint8_t)create_cluster;
      entry[FAT_DIRECTORY_CLUSTER_LOW + 1u] = (uint8_t)(create_cluster >> 8u);
      write_u32(entry + FAT_DIRECTORY_FILE_SIZE, FAT_SECTOR_BYTES);
      /* If replacing the end marker, move it to the following slot when that
       * slot is in the same sector.
       */
      if (search->free_marker == FAT_DIRECTORY_UNUSED &&
          search->free_offset < FAT_SECTOR_BYTES - FAT_DIRECTORY_ENTRY_BYTES) {
        entry[FAT_DIRECTORY_ENTRY_BYTES] = FAT_DIRECTORY_UNUSED;
      }
      if (!start_verified_write(search->free_block, sector)) {
        return FAT_CREATE_ERROR;
      }
      create_step = CREATE_FINISH;
      break;
    /* This phase is reached after the directory sector passes the shared
     * readback check.
     */
    case CREATE_FINISH:
      return FAT_CREATE_DONE;
  }
  return FAT_CREATE_WORKING;
}
