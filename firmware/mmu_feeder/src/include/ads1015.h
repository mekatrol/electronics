#ifndef ADS1015_H
#define ADS1015_H

#include <stdint.h>

typedef enum {
  ADS1015_WAITING,
  ADS1015_READY,
  ADS1015_ERROR,
} ads1015_status_t;

void ads1015_service(void);
ads1015_status_t ads1015_feeder_sample(uint8_t feeder_index, int16_t *counts);

#endif
