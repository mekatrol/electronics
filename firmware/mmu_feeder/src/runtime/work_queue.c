/* The work queue holds a fixed number of callbacks and arguments in storage
 * supplied by the caller. Items run in arrival order. Fixed capacity lets
 * callers handle overload without needing a heap allocator.
 */

#include "work_queue.h"

void runtime_work_queue_initialize(runtime_work_queue_t *queue,
                                   runtime_work_item_t *storage,
                                   uint8_t capacity) {
  /* An empty queue starts with its head at the beginning of the supplied
   * storage.
   */
  queue->items = storage;
  queue->capacity = capacity;
  queue->read_index = 0u;
  queue->count = 0u;
}

bool runtime_work_queue_push(runtime_work_queue_t *queue,
                             runtime_work_item_t item) {
  uint8_t write_index;
  /* Reject a full queue before computing the tail, including the zero-
   * capacity case.
   */
  if (queue->count == queue->capacity) {
    return false;
  }
  /* Wrap the tail to the beginning when queued items cross the end of the
   * array.
   */
  write_index = (uint8_t)((queue->read_index + queue->count) % queue->capacity);
  queue->items[write_index] = item;
  queue->count++;
  return true;
}

bool runtime_work_queue_run_one(runtime_work_queue_t *queue) {
  runtime_work_item_t item;
  /* Report an empty queue without reading an uninitialized slot.
   */
  if (queue->count == 0u) {
    return false;
  }
  /* Copy and remove the oldest item before invoking it, leaving the slot
   * available if the callback queues more work.
   */
  item = queue->items[queue->read_index];
  queue->read_index = (uint8_t)((queue->read_index + 1u) % queue->capacity);
  queue->count--;
  item.callback(item.argument);
  return true;
}
