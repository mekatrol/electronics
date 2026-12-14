/* This module updates the logical state of five feeder channels. It checks
 * operation conflicts and records reported filament metadata. A state change
 * here is a bookkeeping transition during bring-up.
 */

#include "feeder_state.h"

/* Load and unload claim exclusive access across the controller.
 */
static bool is_exclusive(feeder_state_t state) {
  return state == FEEDER_LOAD_FILAMENT || state == FEEDER_UNLOAD_FILAMENT;
}

bool feeder_locked(const feeder_controller_t *controller) {
  /* Scan all channels because an exclusive operation blocks new jobs
   * regardless of which channel owns it.
   */
  for (uint8_t channel = 0; channel < FEEDER_CHANNEL_COUNT; ++channel) {
    if (is_exclusive(controller->channels[channel])) {
      return true;
    }
  }
  return false;
}

bool feeder_can_start(const feeder_controller_t *controller, uint8_t channel,
                      feeder_state_t operation) {
  /* Reject invalid channels and operation values
   * before accessing the array. An already busy channel or global lock also
   * prevents a start.
   */
  if (channel >= FEEDER_CHANNEL_COUNT || (unsigned)operation <= FEEDER_IDLE ||
      (unsigned)operation >= FEEDER_STATE_COUNT ||
      controller->channels[channel] != FEEDER_IDLE ||
      feeder_locked(controller)) {
    return false;
  }

  /* Exclusive operations additionally require all other channels to be idle.
   * Feed and retract can otherwise coexist on different channels.
   */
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
  /* Apply the same guard used by the menu before recording the operation.
   */
  if (!feeder_can_start(controller, channel, operation)) {
    return false;
  }
  controller->channels[channel] = operation;
  return true;
}

bool feeder_finish(feeder_controller_t *controller, uint8_t channel) {
  /* Check array bounds and reject completion of an idle channel.
   */
  if (channel >= FEEDER_CHANNEL_COUNT ||
      controller->channels[channel] == FEEDER_IDLE) {
    return false;
  }
  controller->channels[channel] = FEEDER_IDLE;
  return true;
}

bool feeder_report_filament(feeder_controller_t *controller, uint8_t channel,
                            feeder_filament_t filament) {
  /* Check each enum before storing it, because the UI later uses these
   * values to index label tables.
   */
  if (channel >= FEEDER_CHANNEL_COUNT ||
      (unsigned)filament.presence >= FEEDER_FILAMENT_PRESENCE_COUNT ||
      (unsigned)filament.material >= FEEDER_MATERIAL_COUNT ||
      (unsigned)filament.color >= FEEDER_COLOR_COUNT) {
    return false;
  }
  /* A controller report that a channel is unloaded clears its material and
   * color in this API.
   */
  if (filament.presence == FEEDER_FILAMENT_UNLOADED) {
    filament.material = FEEDER_MATERIAL_UNKNOWN;
    filament.color = FEEDER_COLOR_UNKNOWN;
  }
  controller->filament[channel] = filament;
  return true;
}
