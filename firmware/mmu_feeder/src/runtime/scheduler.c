/* The cooperative scheduler runs periodic tasks in the foreground. Each
 * callback returns control to the scheduler on completion, so lengthy work
 * should advance in small steps across calls.
 */

#include "scheduler.h"

static bool time_reached(uint32_t now, uint32_t deadline) {
  /* Interpret the wrapped subtraction as signed to compare deadlines across
   * a tick rollover. This assumes the time difference stays below half the
   * counter range.
   */
  return (int32_t)(now - deadline) >= 0;
}

void runtime_scheduler_initialize(runtime_scheduler_t *scheduler,
                                  uint32_t now_milliseconds) {
  /* Make all tasks eligible for their first run at the supplied time.
   */
  for (uint8_t index = 0u; index < scheduler->task_count; index++) {
    scheduler->tasks[index].next_run_milliseconds = now_milliseconds;
  }
}

void runtime_scheduler_run_once(runtime_scheduler_t *scheduler,
                                uint32_t now_milliseconds) {
  /* Walk priorities from lowest number to highest. Tasks sharing a priority
   * run in table order.
   */
  for (uint16_t priority = 0u; priority <= 255u; priority++) {
    for (uint8_t index = 0u; index < scheduler->task_count; index++) {
      runtime_task_t *const task = &scheduler->tasks[index];
      if (task->enabled && task->priority == priority &&
          time_reached(now_milliseconds, task->next_run_milliseconds)) {
        /* Reschedule before calling so a callback can never re-enter itself. */
        /* Schedule from this pass's time so a late task runs once and skips
         * missed intervals.
         */
        task->next_run_milliseconds =
            now_milliseconds + task->period_milliseconds;
        task->callback();
      }
    }
  }
}
