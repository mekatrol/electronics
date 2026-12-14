#ifndef FEEDER_STATE_H
#define FEEDER_STATE_H

#include <stdbool.h>
#include <stdint.h>
#include "feeder_filament.h"

#define FEEDER_CHANNEL_COUNT 5u

typedef enum {
  FEEDER_IDLE = 0,
  FEEDER_LOAD_FILAMENT,
  FEEDER_UNLOAD_FILAMENT,
  FEEDER_RETRACT,
  FEEDER_FEED,
  FEEDER_STATE_COUNT
} feeder_state_t;

typedef struct {
  feeder_state_t channels[FEEDER_CHANNEL_COUNT];
  feeder_filament_t filament[FEEDER_CHANNEL_COUNT];
} feeder_controller_t;

/* Initialize with {0}. Call from one service context, outside interrupts. */
bool feeder_locked(const feeder_controller_t *controller);
bool feeder_can_start(const feeder_controller_t *controller, uint8_t channel,
                      feeder_state_t operation);
bool feeder_start(feeder_controller_t *controller, uint8_t channel,
                  feeder_state_t operation);

/* Call once the active operation has ended and its outputs are safe. */
bool feeder_finish(feeder_controller_t *controller, uint8_t channel);

/* Report confirmed presence and any known spool metadata. */
bool feeder_report_filament(feeder_controller_t *controller, uint8_t channel,
                            feeder_filament_t filament);

#endif
