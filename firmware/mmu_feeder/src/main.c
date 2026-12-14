#include <stdint.h>

#include "clock.h"
#include "display.h"
#include "hal.h"
#include "runtime_scheduler.h"
#include "sd_card.h"
#include "temperature.h"
#include "uart.h"

static void service_control(void) { temperature_service(); }

static void service_communication(void) {
  uint8_t value;
  uart_service();
  /* Diagnostic loopback is bounded to one byte per scheduler pass. */
  if (uart_read_byte(&value)) {
    (void)uart_write_byte(value);
  }
}

static void service_storage(void) { sd_card_service(); }

static void service_display(void) {
  display_module_run_background_tasks();
  display_module_run_feedback_tasks();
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
      {service_storage, 10u, 0u, 5u, true},
      {service_display, 250u, 0u, 6u, true},
      {service_health, 100u, 0u, 0u, true},
  };
  runtime_scheduler_t scheduler = {tasks,
                                   (uint8_t)(sizeof(tasks) / sizeof(tasks[0]))};

  __asm volatile("cpsid i" ::: "memory");
  clock_initialize();
  hal_initialize_safe_outputs();
  hal_initialize_tick();
  uart_initialize();
  temperature_initialize();
  sd_card_initialize();
  display_module_initialize_hardware();
  runtime_scheduler_initialize(&scheduler, hal_milliseconds());
  hal_initialize_watchdog();
  hal_enable_interrupts();

  while (1) {
    runtime_scheduler_run_once(&scheduler, hal_milliseconds());
  }
}
