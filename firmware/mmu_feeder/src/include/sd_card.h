/* Block access for the onboard SD card in SPI mode. Block numbers count
 * 512-byte units. Initialize and service until ready before reading or
 * submitting a write. Service also polls programming after the write payload
 * has been sent.
 */

#ifndef SD_CARD_H
#define SD_CARD_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  SD_CARD_UNINITIALIZED,
  SD_CARD_INITIALIZING,
  SD_CARD_READY,
  SD_CARD_ERROR
} sd_card_state_t;

typedef enum {
  SD_WRITE_IDLE,
  SD_WRITE_BUSY,
  SD_WRITE_DONE,
  SD_WRITE_ERROR
} sd_write_state_t;

void sd_card_initialize(void);
void sd_card_service(void);
sd_card_state_t sd_card_state(void);
/* Read into a caller-owned 512-byte destination. The card must be ready and
 * idle.
 */
bool sd_card_read_block(uint32_t block, uint8_t *destination);

/* Send the source bytes and start programming. A true return means accepted
 * for programming. Query completion after servicing the card.
 */
bool sd_card_start_write(uint32_t block, const uint8_t *source);
sd_write_state_t sd_card_write_state(void);

#endif
