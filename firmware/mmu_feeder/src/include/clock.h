/* Initializes the LPC1769 CPU clock. The frequency constant is in hertz and
 * is shared by drivers that compute peripheral clock dividers and signal
 * timings.
 */

#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

#define MMU_FEEDER_CORE_CLOCK_HZ (120000000u)

void clock_initialize(void);

#endif // CLOCK_H
