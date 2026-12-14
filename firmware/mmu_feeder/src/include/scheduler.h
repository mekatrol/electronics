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
  runtime_task_callback_t callback;
  uint32_t period_milliseconds;
  uint32_t next_run_milliseconds;
  uint8_t priority;
  bool enabled;
} runtime_task_t;

typedef struct {
  runtime_task_t *tasks;
  uint8_t task_count;
} runtime_scheduler_t;

void runtime_scheduler_initialize(runtime_scheduler_t *scheduler,
                                  uint32_t now_milliseconds);
void runtime_scheduler_run_once(runtime_scheduler_t *scheduler,
                                uint32_t now_milliseconds);

#endif
