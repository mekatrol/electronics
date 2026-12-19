/* This file connects the board drivers and feeder services. Startup
 * configures the peripherals once, then a cooperative scheduler calls short
 * foreground services by priority and period.
 */

#include <stdint.h>

#include "ads1015.h"
#include "clock.h"
#include "display.h"
#include "feeder_panel.h"
#include "feeder_proportional.h"
#include "feeder_settings.h"
#include "feeder_timing.h"
#include "hal.h"
#include "i2c.h"
#include "scheduler.h"
#include "sd_card.h"
#include "stepper.h"
#include "temperature.h"
#include "uart.h"
#include "usb_cdc.h"

/* Periods are measured in milliseconds. Priorities are ordered from most
 * urgent to least urgent because the scheduler dispatches lower values first.
 */
enum {
  BRINGUP_INPUT_PERIOD_MS = 1u, /* Poll serial, encoder and I2C each tick. */
  BRINGUP_SERVICE_PERIOD_MS = 10u, /* Spread analog, SD and LCD work out. */
  WATCHDOG_SERVICE_PERIOD_MS = 100u, /* Check health well before expiry. */
};

enum {
  PRIORITY_WATCHDOG, /* Check the fault latch before foreground services. */
  PRIORITY_CONTROL,  /* Run the board analog diagnostics. */
  PRIORITY_SENSOR,   /* Acquire feedback and update P before foreground telemetry. */
  PRIORITY_UART,     /* Advance UART diagnostics. */
  PRIORITY_ENCODER,  /* Apply input and local servo changes before telemetry. */
  PRIORITY_USB,      /* Advance the USB experiment protocol. */
  PRIORITY_STORAGE,  /* Advance storage and update the panel's SD status. */
  PRIORITY_DISPLAY,  /* Draw one page using the latest state. */
};

/* The same controller holds channel and display preferences for the panel
 * and SD settings service.
 */
static feeder_controller_t feeder;

/* Service the diagnostic analog inputs during bring-up.
 */
static void service_control(void) { temperature_service(); }

/* Advance the non-blocking ADC state machine and let feedback consume any result
 * immediately. USB and display only read the control snapshot later. */
static void service_feedback(void) {
  ads1015_service();
  feeder_proportional_service();
}

/* UART stop and reply bytes use ASCII. The LCD starts powered movement. */
enum {
  UART_JOG_X_LOW = 'x', /* Legacy X command, rejected on UART. */
  UART_JOG_X_HIGH = 'X', /* Legacy X command, rejected on UART. */
  UART_STOP_STEPPER = '!', /* Cancel an active jog, stall test, hold or servo. */
  UART_STEPPER_ACCEPTED = '+', /* Stop processed. */
  UART_STEPPER_REJECTED = '-', /* Legacy serial start rejected. */
};

static void service_communication(void) {
  uint8_t value;

  /* Advance UART and dispatch at most one received byte per pass so
   * communication cannot monopolize the foreground scheduler.
   */
  uart_service();
  if (!uart_read_byte(&value)) {
    return;
  }

  /* Keep serial stop and the rejection reply for legacy starts. Other
   * bytes continue to serve as a communication loopback.
   */
  switch (value) {
  case UART_JOG_X_LOW:
  case UART_JOG_X_HIGH:
    value = UART_STEPPER_REJECTED;
    break;
  case UART_STOP_STEPPER:
    /* Inhibit local feedback before releasing the timer so the next sample
     * cannot undo a serial stop on the current Sensor screen visit.
     */
    feeder_panel_stop_servo();
    stepper_stop();
    value = UART_STEPPER_ACCEPTED;
    break;
  default:
    /* Keep existing loopback behavior for unreserved bytes. */
    break;
  }

  /* Queue the acknowledgment or echo without waiting for UART transmission. */
  (void)uart_write_byte(value);
}

/* Advance the SD transport first so the settings layer can observe the
 * result of the current card operation.
 */
static void service_storage(void) {
  sd_card_service();
  feeder_settings_service(&feeder, hal_milliseconds());
}

/* Refresh the hardware reset timer only while the software fault latch is
 * clear.
 */
static void service_health(void) {
  if (!hal_fault_latched()) {
    hal_feed_watchdog();
  }
}

int main(void) {
  /* Each entry supplies a callback, period in milliseconds, next deadline,
   * priority and enable flag. The scheduler initializes the zero deadlines.
   */
  static runtime_task_t tasks[] = {
      {service_control, BRINGUP_SERVICE_PERIOD_MS, 0u, PRIORITY_CONTROL, true},
      {service_communication, BRINGUP_INPUT_PERIOD_MS, 0u, PRIORITY_UART, true},
      /* The USB timing backend runs in the foreground without stepper GPIO access. */
      {feeder_timing_service, BRINGUP_INPUT_PERIOD_MS, 0u, PRIORITY_USB, true},
      {service_feedback, BRINGUP_INPUT_PERIOD_MS, 0u, PRIORITY_SENSOR, true},
      {service_storage, BRINGUP_SERVICE_PERIOD_MS, 0u, PRIORITY_STORAGE, true},
      {feeder_panel_input, BRINGUP_INPUT_PERIOD_MS, 0u, PRIORITY_ENCODER, true},
      {feeder_panel_display, BRINGUP_SERVICE_PERIOD_MS, 0u, PRIORITY_DISPLAY, true},
      {service_health, WATCHDOG_SERVICE_PERIOD_MS, 0u, PRIORITY_WATCHDOG, true},
  };
  runtime_scheduler_t scheduler = {tasks,
                                   (uint8_t)(sizeof(tasks) / sizeof(tasks[0]))};

  /* Keep interrupts masked while setting the CPU clock and initializing the
   * output latches, timebase and devices.
   */
  __asm volatile("cpsid i" ::: "memory");
  clock_initialize();
  hal_initialize_safe_outputs();
  stepper_initialize();
  hal_initialize_tick();
  uart_initialize();
  i2c_initialize();
  temperature_initialize();
  sd_card_initialize();
  display_module_initialize_hardware();
  feeder_panel_initialize(&feeder);
  usb_cdc_initialize();
  /* Give tasks their first deadlines before starting the watchdog and
   * enabling interrupts.
   */
  runtime_scheduler_initialize(&scheduler, hal_milliseconds());
  hal_initialize_watchdog();
  hal_enable_interrupts();

  /* Use a single tick snapshot for each pass so all tasks in that pass
   * compare against the same time.
   */
  while (1) {
    runtime_scheduler_run_once(&scheduler, hal_milliseconds());
  }
}
