/* Cached samples from the external ADS1015 analog-to-digital converter. Call
 * service repeatedly, then query by zero-based feeder index. The query
 * writes counts only when it returns ADS1015_READY. Counts are signed raw
 * readings.
 */

#ifndef ADS1015_H
#define ADS1015_H

#include <stdint.h>

/* Waiting means no initial measurement yet. Error means the last attempt
 * failed. Ready means the caller can use the cached count.
 */
typedef enum {
  ADS1015_WAITING,
  ADS1015_READY,
  ADS1015_ERROR,
} ads1015_status_t;

void ads1015_service(void);
ads1015_status_t ads1015_feeder_sample(uint8_t feeder_index, int16_t *counts);

#endif
