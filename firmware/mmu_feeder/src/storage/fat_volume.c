/* FAT (File Allocation Table) filesystems store data in sectors and allocate
 * groups of sectors called clusters. The allocation table says whether each
 * cluster is free, terminal or followed by another cluster. This module
 * locates or creates one settings file in the root directory.
 */

#include <stdbool.h>
#include <stdint.h>

#include "fat_volume.h"
#include "sd_card.h"

/* Reuse one 512-byte scratch sector. The settings service owns this module's
 * operations and advances them serially.
 */
static uint8_t sector[512];
static const char settings_name[] = "FEEDER  CFG";

/* Clusters zero and one are reserved. The first allocated data cluster,
 * number two, begins at the data region's first sector.
 */
static uint32_t cluster_block(const fat_volume_t *volume, uint32_t cluster)
{
  return volume->data_start_block + (cluster - 2u) * volume->sectors_per_cluster;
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
  return type == 0x04u || type == 0x06u || type == 0x0Eu ||
         type == 0x0Bu || type == 0x0Cu;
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
  if (read_u16(&sector[510]) != 0xAA55u) {
    return FAT_MOUNT_INVALID;
  }

  /* A FAT boot sector has a jump instruction and a 512-byte BPB sector size.
   * Prefer it to interpreting boot code as an MBR partition table. */
  if ((sector[0] != 0xEBu && sector[0] != 0xE9u) ||
      read_u16(&sector[11]) != 512u) {
    /* Examine the four 16-byte MBR partition entries and select the first
     * recognized FAT partition.
     */
    for (uint16_t offset = 446u; offset < 510u; offset += 16u) {
      if (fat_partition(sector[offset + 4u])) {
        partition_start = read_u32(&sector[offset + 8u]);
        partition_size = read_u32(&sector[offset + 12u]);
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
  if (read_u16(&sector[510]) != 0xAA55u || read_u16(&sector[11]) != 512u) {
    return FAT_MOUNT_INVALID;
  }

  /* Read the BIOS Parameter Block, the boot-sector fields that describe the
   * filesystem layout. A FAT16 root has fixed 32-byte directory slots,
   * sixteen per sector.
   */
  uint8_t cluster_sectors = sector[13];
  uint16_t reserved = read_u16(&sector[14]);
  uint8_t fat_count = sector[16];
  uint16_t root_entries = read_u16(&sector[17]);
  uint32_t fat_sectors = read_u16(&sector[22]);
  bool fat16 = fat_sectors != 0u;
  uint16_t root_sectors = ((uint32_t)root_entries + 15u) / 16u;
  uint32_t total = read_u16(&sector[19]);
  if (total == 0u) {
    total = read_u32(&sector[32]);
  }
  if (!fat16) {
    fat_sectors = read_u32(&sector[36]);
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
    if (clusters < 4085u || clusters >= 65525u) {
      return FAT_MOUNT_UNSUPPORTED;
    }
    if (root_entries == 0u || root_entries % 16u != 0u ||
        fat_sectors <= (clusters + 1u) / 256u) {
      return FAT_MOUNT_INVALID;
    }
  } else {
    root_cluster = read_u32(&sector[44]);
    uint16_t flags = read_u16(&sector[40]);
    active_fat = (flags & 0x80u) ? flags & 0x0Fu : 0u;
    if (clusters < 65525u || clusters > 0x0FFFFFEEu || root_entries != 0u ||
        root_cluster < 2u || root_cluster - 2u >= clusters ||
        fat_sectors <= (clusters + 1u) / 128u || active_fat >= fat_count) {
      return FAT_MOUNT_INVALID;
    }
  }

  /* Save validated sector locations for later operations. FAT32 can include
   * an optional FSInfo sector with allocation hints.
   */
  uint16_t fsinfo = fat16 ? 0u : read_u16(&sector[48]);
  volume->fsinfo_block = fsinfo != 0u && fsinfo < reserved ?
      partition_start + fsinfo : 0u;
  volume->fat_copies = !fat16 && (read_u16(&sector[40]) & 0x80u) ?
      1u : fat_count;
  volume->fat_sectors = fat_sectors;
  volume->fat16 = fat16;
  volume->fat_start_block = partition_start + reserved + active_fat * fat_sectors;
  volume->data_start_block = partition_start + (uint32_t)overhead;
  volume->root_start_block = fat16 ? volume->data_start_block - root_sectors :
      volume->data_start_block + (root_cluster - 2u) * cluster_sectors;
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
  return volume->fat16 ? read_u16(entry) : read_u32(entry) & 0x0FFFFFFFu;
}

/* At or above this format-specific marker, a directory or file chain ends.
 */
static uint32_t fat_end(const fat_volume_t *volume)
{
  return volume->fat16 ? 0xFFF8u : 0x0FFFFFF8u;
}

/* Each cluster number indexes one entry, which is two bytes on FAT16 and
 * four on FAT32.
 */
static uint32_t fat_entry_offset(const fat_volume_t *volume, uint32_t cluster)
{
  return cluster * (volume->fat16 ? 2u : 4u);
}

static bool read_fat_entry(const fat_volume_t *volume, uint32_t cluster,
                           uint32_t *value)
{
  /* Divide the entry's byte offset into a sector index and a position within
   * that sector.
   */
  uint32_t offset = fat_entry_offset(volume, cluster);
  if (!sd_card_read_block(volume->fat_start_block + offset / 512u, sector)) {
    return false;
  }
  *value = fat_value(volume, sector + offset % 512u);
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
    if (next < 2u || next - 2u >= volume->cluster_count ||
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
  for (uint16_t offset = 0; offset < sizeof(sector); offset += 32u) {
    const uint8_t *entry = &sector[offset];
    if ((entry[0] == 0u || entry[0] == 0xE5u) && search->free_block == 0u) {
      search->free_block = directory_block;
      search->free_offset = offset;
      search->free_marker = entry[0];
    }
    if (entry[0] == 0u) {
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
    if ((entry[11] & 0x19u) != 0u || read_u32(entry + 28u) != 512u) {
      return FAT_SETTINGS_INVALID;
    }
    /* Combine the low cluster number with the extra high bits present in
     * FAT32. Refuse directory clusters as file data.
     */
    uint32_t cluster = read_u16(entry + 26u);
    if (!volume->fat16) {
      cluster |= (uint32_t)read_u16(entry + 20u) << 16u;
    }
    if (cluster < 2u || cluster - 2u >= volume->cluster_count ||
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
static uint8_t written_sector[512];

/* Start looking for free data at the first legal cluster number and clear
 * the write-verification state.
 */
void fat_volume_begin_create(void)
{
  create_step = CREATE_FIND_CLUSTER;
  create_cluster = 2u;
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
  uint32_t block = volume->fat_start_block + offset / 512u;
  uint8_t *entry = sector + offset % 512u;
  switch (create_step) {
    case CREATE_FIND_CLUSTER: {
      if (create_cluster - 2u >= volume->cluster_count ||
          create_cluster >= fat_end(volume) - 8u) {
        return FAT_CREATE_NO_SPACE;
      }
      if (!sd_card_read_block(block, sector)) {
        return FAT_CREATE_ERROR;
      }
      /* Scan at most one FAT sector per scheduler pass. */
      for (uint16_t i = offset % 512u; i < 512u;
           i += volume->fat16 ? 2u : 4u, ++create_cluster) {
        if (create_cluster - 2u >= volume->cluster_count ||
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
      if (read_u32(sector) == 0x41615252u &&
          read_u32(sector + 484u) == 0x61417272u &&
          read_u32(sector + 508u) == 0xAA550000u) {
        write_u32(sector + 488u, UINT32_MAX);
        write_u32(sector + 492u, UINT32_MAX);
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
      for (uint8_t i = 0u; i < 32u; ++i) {
        entry[i] = i < sizeof(settings_name) - 1u ? (uint8_t)settings_name[i] : 0u;
      }
      entry[11] = 0x20u;
      entry[16] = 0x21u; /* 1980-01-01, the first valid FAT date. */
      entry[18] = 0x21u;
      entry[24] = 0x21u;
      entry[20] = (uint8_t)(create_cluster >> 16u);
      entry[21] = (uint8_t)(create_cluster >> 24u);
      entry[26] = (uint8_t)create_cluster;
      entry[27] = (uint8_t)(create_cluster >> 8u);
      entry[29] = 2u; /* 512-byte file size. */
      /* If replacing the end marker, move it to the following slot when that
       * slot is in the same sector.
       */
      if (search->free_marker == 0u && search->free_offset < 480u) {
        entry[32] = 0u;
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
