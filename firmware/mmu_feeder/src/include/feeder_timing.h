/* Foreground USB selection and Feeder 2 experiment protocol. The dry-run backend
 * records when requests take effect in software without touching STEP
 * (pulse), DIR (direction) or ENABLE (driver activation) outputs.
 */
#ifndef FEEDER_TIMING_H
#define FEEDER_TIMING_H

/* Advance dry-run timing and dispatch a bounded amount of USB work. */
void feeder_timing_service(void);

#endif
