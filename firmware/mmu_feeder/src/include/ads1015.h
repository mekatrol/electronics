/* Cached samples from the external ADS1015 analog-to-digital converter. Call
 * service repeatedly, then query by zero-based feeder index. The query
 * writes counts only when it returns ADS1015_READY. Counts are signed raw
 * readings.
 */

#ifndef ADS1015_H
#define ADS1015_H

#include <stdint.h>

/* Snapshot of the latest conversion and subsequent acquisition health.
 * Foreground readers and the ADC service share the cooperative scheduler.
 */
typedef struct {
  uint32_t sequence; /* Per-channel successful conversion counter, modulo 2^32. */
  uint32_t acquired_ms; /* Wrapping firmware tick when the result was read. */
  uint32_t age_ms; /* Milliseconds since acquisition, or UINT32_MAX before the first result. */
  int16_t counts; /* Last signed ADC result in raw counts, even after a read error. */
} ads1015_sample_t;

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

/* Return acquisition health and copy the latest result with age at now_ms.
 * An out-of-range zero-based feeder index returns ERROR with no result.
 */
ads1015_status_t ads1015_snapshot(uint8_t feeder_index, uint32_t now_ms,
                                  ads1015_sample_t *sample);

#endif
