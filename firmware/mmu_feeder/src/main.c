/* This file connects the board drivers and feeder services. Startup
 * configures the peripherals once, then a cooperative scheduler calls short
 * foreground services by priority and period.
 */

#include <stdint.h>

#include "ads1015.h"
#include "clock.h"
#include "display.h"
#include "feeder_panel.h"
#include "feeder_settings.h"
#include "hal.h"
#include "i2c.h"
#include "scheduler.h"
#include "sd_card.h"
#include "stepper.h"
#include "temperature.h"
#include "uart.h"

/* Periods are measured in milliseconds. Priorities are ordered from most
 * urgent to least urgent because the scheduler dispatches lower values first.
 */
enum {
  BRINGUP_INPUT_PERIOD_MS = 1u, /* Poll UART, encoder and I2C each tick. */
  BRINGUP_SERVICE_PERIOD_MS = 10u, /* Spread analog, SD and LCD work out. */
  WATCHDOG_SERVICE_PERIOD_MS = 100u, /* Check health well before expiry. */
};

enum {
  PRIORITY_WATCHDOG, /* Check the fault latch before foreground services. */
  PRIORITY_CONTROL,  /* Run the board analog diagnostics. */
  PRIORITY_UART,     /* Advance diagnostic loopback. */
  PRIORITY_ENCODER,  /* Apply input changes before refreshing the display. */
  PRIORITY_SENSOR,   /* Advance the external analog converter. */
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

/* UART bench commands and reply bytes use ASCII. The Y train lasts about
 * two seconds for scope capture. The X jog is shorter and slower for bring-up
 * after its enable configuration has been verified.
 */
enum {
  UART_SCOPE_Y_LOW = 'y', /* Scope train with DIR low. */
  UART_SCOPE_Y_HIGH = 'Y', /* Scope train with DIR high. */
  UART_JOG_X_LOW = 'x', /* Powered jog with DIR low, when verified. */
  UART_JOG_X_HIGH = 'X', /* Powered jog with DIR high, when verified. */
  UART_STOP_STEPPER = '!', /* Cancel either type of burst. */
  UART_STEPPER_ACCEPTED = '+', /* Start accepted or stop processed. */
  UART_STEPPER_REJECTED = '-', /* Start rejected, no change to active burst. */
  JOG_STEP_COUNT = 100u, /* Rising edges per short motor jog. */
  JOG_PERIOD_US = 5000u, /* Nominal 200 Hz bench jog rate. */
};

static void service_communication(void) {
  uint8_t value;

  /* Advance UART and dispatch at most one received byte per pass. A start
   * arms the timer and returns while LCD and encoder services keep running.
   */
  uart_service();
  if (!uart_read_byte(&value)) {
    return;
  }

  /* Route scope commands only to Y. The X commands require an independently
   * verified enable configuration and are rejected on the default build.
   */
  switch (value) {
  case UART_SCOPE_Y_LOW:
  case UART_SCOPE_Y_HIGH:
    value = stepper_start_scope_y(value == UART_SCOPE_Y_HIGH)
                ? UART_STEPPER_ACCEPTED : UART_STEPPER_REJECTED;
    break;
  case UART_JOG_X_LOW:
  case UART_JOG_X_HIGH:
    value = stepper_start(STEPPER_X, value == UART_JOG_X_HIGH,
                          JOG_STEP_COUNT, JOG_PERIOD_US, true)
                ? UART_STEPPER_ACCEPTED : UART_STEPPER_REJECTED;
    break;
  case UART_STOP_STEPPER:
    /* Cancel Timer 0 and return the current socket to its idle state. */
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
  feeder_settings_service(&feeder);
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
      {ads1015_service, BRINGUP_INPUT_PERIOD_MS, 0u, PRIORITY_SENSOR, true},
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
