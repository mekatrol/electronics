/* Board-wide startup, millisecond time and watchdog operations. Read elapsed
 * time using unsigned subtraction across wraparound. The fault latch tells
 * foreground code to stop refreshing the watchdog after safe output
 * handling.
 */

#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

void hal_initialize_safe_outputs(void);
void hal_fault(void);
bool hal_fault_latched(void);
uint32_t hal_milliseconds(void);
void hal_initialize_tick(void);
void hal_initialize_watchdog(void);
void hal_feed_watchdog(void);
void hal_enable_interrupts(void);

#endif
