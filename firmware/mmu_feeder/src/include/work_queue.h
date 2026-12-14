/* Fixed-capacity first-in, first-out queue of callbacks with 32-bit
 * arguments. The caller owns the backing storage. Pushing can fail when full
 * and a run removes at most one item before invoking its callback.
 */

#ifndef WORK_QUEUE_H
#define WORK_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*runtime_work_callback_t)(uint32_t argument);

/* Each item pairs a function with the argument passed to it when dequeued.
 */
typedef struct {
  runtime_work_callback_t callback;
  uint32_t argument;
} runtime_work_item_t;

/* The read index is the oldest slot, and count is the number of pending
 * items.
 */
typedef struct {
  runtime_work_item_t *items;
  uint8_t capacity;
  uint8_t read_index;
  uint8_t count;
} runtime_work_queue_t;

void runtime_work_queue_initialize(runtime_work_queue_t *queue,
                                   runtime_work_item_t *storage,
                                   uint8_t capacity);
bool runtime_work_queue_push(runtime_work_queue_t *queue,
                             runtime_work_item_t item);
bool runtime_work_queue_run_one(runtime_work_queue_t *queue);

#endif
