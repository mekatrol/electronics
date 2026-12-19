/* Foreground Feeder 2 USB experiment protocol. Its dry-run stepper backend
 * records when requests take effect in software without touching STEP
 * (pulse), DIR (direction) or ENABLE (driver activation) outputs.
 */
#ifndef FEEDER_TIMING_H
#define FEEDER_TIMING_H

/* Advance the motor-disabled backend and a bounded amount of USB work. */
void feeder_timing_service(void);

#endif
