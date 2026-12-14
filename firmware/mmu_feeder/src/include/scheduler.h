/* Cooperative periodic scheduling with a caller-owned task table. Each
 * foreground pass runs enabled and due callbacks in ascending priority
 * number using the supplied millisecond snapshot.
 */

#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*runtime_task_callback_t)(void);

/* Period is the interval between callback deadlines. Next run stores the
 * calculated deadline. Smaller priority numbers run first.
 */
typedef struct {
  /* Foreground function to run when this task is enabled and due. It must
   * return promptly so other tasks can run.
   */
  runtime_task_callback_t callback;
  /* Interval in milliseconds from the dispatch tick to the next deadline.
   * A late run skips missed intervals.
   */
  uint32_t period_milliseconds;
  /* Earliest eligible dispatch tick in wrapping milliseconds. Written by
   * the scheduler at initialization and before each callback.
   */
  uint32_t next_run_milliseconds;
  /* Dispatch order. Lower values run first, with ties resolved in task-
   * array order.
   */
  uint8_t priority;
  /* True when the scheduler may dispatch this task. A disabled task keeps
   * its stored deadline.
   */
  bool enabled;
} runtime_task_t;

typedef struct {
  /* Caller-owned, writable task array. Keep it valid while the scheduler
   * uses it, because dispatch updates the deadlines in place.
   */
  runtime_task_t *tasks;
  /* Number of task entries in the array, from zero to 255. */
  uint8_t task_count;
} runtime_scheduler_t;

void runtime_scheduler_initialize(runtime_scheduler_t *scheduler,
                                  uint32_t now_milliseconds);
void runtime_scheduler_run_once(runtime_scheduler_t *scheduler,
                                uint32_t now_milliseconds);

#endif
