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
#include "temperature.h"
#include "uart.h"

static feeder_controller_t feeder;

static void service_control(void) { temperature_service(); }

static void service_communication(void) {
  uint8_t value;
  uart_service();
  /* Diagnostic loopback is bounded to one byte per scheduler pass. */
  if (uart_read_byte(&value)) {
    (void)uart_write_byte(value);
  }
}

static void service_storage(void) {
  sd_card_service();
  feeder_settings_service(&feeder);
}

static void service_health(void) {
  if (!hal_fault_latched()) {
    hal_feed_watchdog();
  }
}

int main(void) {
  static runtime_task_t tasks[] = {
      {service_control, 10u, 0u, 1u, true},
      {service_communication, 1u, 0u, 2u, true},
      {ads1015_service, 1u, 0u, 4u, true},
      {service_storage, 10u, 0u, 5u, true},
      {feeder_panel_input, 1u, 0u, 3u, true},
      {feeder_panel_display, 10u, 0u, 6u, true},
      {service_health, 100u, 0u, 0u, true},
  };
  runtime_scheduler_t scheduler = {tasks,
                                   (uint8_t)(sizeof(tasks) / sizeof(tasks[0]))};

  __asm volatile("cpsid i" ::: "memory");
  clock_initialize();
  hal_initialize_safe_outputs();
  hal_initialize_tick();
  uart_initialize();
  i2c_initialize();
  temperature_initialize();
  sd_card_initialize();
  display_module_initialize_hardware();
  feeder_panel_initialize(&feeder);
  runtime_scheduler_initialize(&scheduler, hal_milliseconds());
  hal_initialize_watchdog();
  hal_enable_interrupts();

  while (1) {
    runtime_scheduler_run_once(&scheduler, hal_milliseconds());
  }
}
