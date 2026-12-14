#include <stdbool.h>
#include <stdint.h>

#include "fat_volume.h"
#include "sd_card.h"

static uint8_t sector[512];

static uint16_t read_u16(uint8_t const *source)
{
  return (uint16_t)source[0] | ((uint16_t)source[1] << 8u);
}

static uint32_t read_u32(uint8_t const *source)
{
  return (uint32_t)source[0] | ((uint32_t)source[1] << 8u) |
         ((uint32_t)source[2] << 16u) | ((uint32_t)source[3] << 24u);
}

bool fat_volume_mount(fat_volume_t *volume)
{
  uint32_t partition_start = 0u;
  uint16_t reserved;
  volume->mounted = false;
  if (!sd_card_read_block(0u, sector) || read_u16(&sector[510]) != 0xAA55u)
  {
    return false;
  }
  if ((sector[450] == 0x0Bu) || (sector[450] == 0x0Cu))
  {
    partition_start = read_u32(&sector[454]);
    if (!sd_card_read_block(partition_start, sector))
    {
      return false;
    }
  }
  if (read_u16(&sector[510]) != 0xAA55u) {
    return false;
  }
  volume->bytes_per_sector = read_u16(&sector[11]);
  volume->sectors_per_cluster = sector[13];
  reserved = read_u16(&sector[14]);
  volume->fat_count = sector[16];
  volume->sectors_per_fat = read_u32(&sector[36]);
  volume->root_cluster = read_u32(&sector[44]);
  uint32_t total = read_u32(&sector[32]);
  if (reserved == 0u || read_u16(&sector[17]) != 0u ||
      read_u16(&sector[22]) != 0u ||
      (volume->sectors_per_cluster & (volume->sectors_per_cluster - 1u)) != 0u ||
      (volume->bytes_per_sector != 512u) ||
      (volume->sectors_per_cluster == 0u) ||
      (volume->fat_count == 0u) ||
      (volume->sectors_per_fat == 0u) ||
      (volume->root_cluster < 2u))
  {
    return false;
  }
  uint64_t overhead = reserved +
                      (uint64_t)volume->fat_count * volume->sectors_per_fat;
  if (overhead >= total || total > UINT32_MAX - partition_start) {
    return false;
  }
  volume->cluster_count = (total - (uint32_t)overhead) /
                          volume->sectors_per_cluster;
  if (volume->cluster_count < 65525u ||
      volume->cluster_count > 0x0FFFFFEEu ||
      volume->root_cluster - 2u >= volume->cluster_count ||
      volume->sectors_per_fat <= (volume->cluster_count + 1u) / 128u) {
    return false;
  }
  uint16_t flags = read_u16(&sector[40]);
  uint8_t active_fat = (flags & 0x80u) ? flags & 0x0Fu : 0u;
  if (active_fat >= volume->fat_count) {
    return false;
  }
  volume->partition_start_block = partition_start;
  volume->fat_start_block = partition_start + reserved;
  volume->data_start_block =
      volume->fat_start_block +
      ((uint32_t)volume->fat_count * volume->sectors_per_fat);
  volume->fat_start_block += (uint32_t)active_fat * volume->sectors_per_fat;
  volume->mounted = true;
  return true;
}

bool fat_volume_read_root_sector(const fat_volume_t *volume,
                                 uint8_t *destination)
{
  uint32_t block;
  if (!volume->mounted)
  {
    return false;
  }
  block = volume->data_start_block +
          ((volume->root_cluster - 2u) * volume->sectors_per_cluster);
  return sd_card_read_block(block, destination);
}

bool fat_volume_find_settings_block(const fat_volume_t *volume, uint32_t *block)
{
  static const char filename[] = "FEEDER  CFG";
  if (!fat_volume_read_root_sector(volume, sector)) {
    return false;
  }

  for (uint16_t offset = 0; offset < sizeof(sector); offset += 32u) {
    const uint8_t *entry = &sector[offset];
    if (entry[0] == 0u) {
      return false;
    }
    uint8_t index = 0u;
    while (index < sizeof(filename) - 1u && entry[index] == filename[index]) {
      ++index;
    }
    if (index != sizeof(filename) - 1u) {
      continue;
    }
    if ((entry[11] & 0x19u) != 0u || read_u32(entry + 28u) != 512u) {
      return false;
    }
    uint32_t cluster = ((uint32_t)read_u16(entry + 20u) << 16u) |
                       read_u16(entry + 26u);
    if (cluster < 2u || cluster - 2u >= volume->cluster_count ||
        cluster == volume->root_cluster ||
        !sd_card_read_block(volume->fat_start_block + cluster / 128u, sector)) {
      return false;
    }
    uint32_t next = read_u32(&sector[(cluster % 128u) * 4u]) & 0x0FFFFFFFu;
    if (next < 0x0FFFFFF8u) {
      return false;
    }
    *block = volume->data_start_block +
             (cluster - 2u) * volume->sectors_per_cluster;
    return true;
  }
  return false;
}
