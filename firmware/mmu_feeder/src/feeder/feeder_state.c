#include "feeder_state.h"

static bool is_exclusive(feeder_state_t state) {
  return state == FEEDER_LOAD_FILAMENT || state == FEEDER_UNLOAD_FILAMENT;
}

bool feeder_locked(const feeder_controller_t *controller) {
  for (uint8_t channel = 0; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    if (is_exclusive(controller->channels[channel])) {
      return true;
    }
  }
  return false;
}

bool feeder_can_start(const feeder_controller_t *controller, uint8_t channel,
                      feeder_state_t operation) {
  if (channel >= FEEDER_CHANNEL_COUNT || (unsigned)operation <= FEEDER_IDLE ||
      (unsigned)operation >= FEEDER_STATE_COUNT ||
      controller->channels[channel] != FEEDER_IDLE ||
      feeder_locked(controller)) {
    return false;
  }

  if (is_exclusive(operation)) {
    for (uint8_t index = 0; index < FEEDER_CHANNEL_COUNT; ++index) {
      if (controller->channels[index] != FEEDER_IDLE) {
        return false;
      }
    }
  }
  return true;
}

bool feeder_start(feeder_controller_t *controller, uint8_t channel,
                  feeder_state_t operation) {
  if (!feeder_can_start(controller, channel, operation)) {
    return false;
  }
  controller->channels[channel] = operation;
  return true;
}

bool feeder_finish(feeder_controller_t *controller, uint8_t channel) {
  if (channel >= FEEDER_CHANNEL_COUNT ||
      controller->channels[channel] == FEEDER_IDLE) {
    return false;
  }
  controller->channels[channel] = FEEDER_IDLE;
  return true;
}

bool feeder_report_filament(feeder_controller_t *controller, uint8_t channel,
                            feeder_filament_t filament) {
  if (channel >= FEEDER_CHANNEL_COUNT ||
      (unsigned)filament.presence >= FEEDER_FILAMENT_PRESENCE_COUNT ||
      (unsigned)filament.material >= FEEDER_MATERIAL_COUNT ||
      (unsigned)filament.color >= FEEDER_COLOR_COUNT) {
    return false;
  }
  if (filament.presence == FEEDER_FILAMENT_UNLOADED) {
    filament.material = FEEDER_MATERIAL_UNKNOWN;
    filament.color = FEEDER_COLOR_UNKNOWN;
  }
  controller->filament[channel] = filament;
  return true;
}
