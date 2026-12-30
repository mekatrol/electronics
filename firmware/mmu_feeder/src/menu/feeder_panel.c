/* The panel adapter links actual pins, the encoder decoder, the menu state,
 * the SD settings service, the stepper timer and the display driver. It reads inputs and
 * translates menu events into requests for other modules and polls the
 * driver UART for raw StallGuard load during the continuous bench test.
 * It services independent Hall feedback requests from the LCD and MMU callers
 * and reports feeder activation and STEP pulse directions to the Home compositor.
 */

#include "board_pins.h"
#include "display.h"
#include "encoder.h"
#include "feeder_panel.h"
#include "feeder_proportional.h"
#include "feeder_settings.h"
#include "feeder_ui.h"
#include "gpio.h"
#include "hal.h"
#include "stepper.h"
#include "status_message.h"
#include "tmc2209.h"

#include <stddef.h>

static encoder_t encoder;
/* Panel state includes the current bench load readout and menu selection. */
static feeder_ui_t ui;
static uint8_t page; /* Next eight-pixel LCD strip to refresh. */
static uint8_t home_arrow_frame; /* Quarter-turn sampled once per full Home refresh. */
static uint8_t home_active_feeders; /* Host activation mask sampled once per full Home refresh. */
static int16_t home_servo_rates[FEEDER_CHANNEL_COUNT]; /* Signed STEP pulses/s per feeder for the current Home refresh. */
static uint16_t sensor_frame_feed_cap; /* Rate ceiling in STEP pulses/s for the current LCD refresh. */
static feeder_p_snapshot_t sensor_frame; /* One control snapshot for every strip in a sensor refresh. */
static bool dialog_drawn; /* True while the last refresh used the modal layout. */

static bool jog_rate_changed; /* Queue one save after the current jog ends. */
static uint32_t stall_poll_ms; /* Millisecond timestamp of last rate change or read request. */
static bool stall_first_poll; /* True until the initial read at the requested speed starts. */

enum {
  PANEL_TITLE_PAGE = 0u, /* First refresh strip and top of each text menu title. */
  PANEL_HOME_FRAME_MS = 400u, /* Hold each quarter-turn for 400 ms so it is readable on the LCD. */
  PANEL_SENSOR_STATUS = 1u, /* Shadow mode and feedback health. */
  PANEL_SENSOR_COUNTS = 2u, /* Latest ADC counts and current error. */
  PANEL_SENSOR_GAIN = 3u, /* Target counts and Kp in hundredths. */
  PANEL_SENSOR_SERVO = 4u, /* Servo setup, run, stop or recovery status. */
  PANEL_SENSOR_RATE = 5u, /* Requested and applied STEP pulses/s. */
  PANEL_DECIMAL_RADIX = 10, /* Render values in base ten. */
  PANEL_DECIMAL_START = 10000, /* Highest decimal place for signed STEP rates up to 20,000 pulses/s. */
  PANEL_DIALOG_TEXT_PAGE = 3u, /* Put the dialog text near the vertical center. */
  BACKLIGHT_ROUNDING = FEEDER_BRIGHTNESS_MAX / 2u, /* Round to the nearest LED code. */
  STALL_SETTLE_MS = 250u, /* Allow several full steps at the target before sampling. */
  STALL_SAMPLE_MS = 25u, /* Leave room for one UART read and bus gap per request. */
};

/* Apply the Feeder 2 motion envelope to all five matching fixtures. */
enum {
  SERVO_NO_OWNER = FEEDER_CHANNEL_COUNT, /* No feedback request owns the shared driver UART. */
  SERVO_RECOVERY_SAMPLES = 2u, /* Require two consecutive fresh valid readings. */
  SERVO_RETRY_DELAY_MS = 500u, /* Back off repeated driver setup or timer failures. */
};

typedef enum {
  SERVO_IDLE, /* No driver setup requested for this attempt yet. */
  SERVO_CONFIGURING, /* Driver UART verification is in progress with ENABLE inactive. */
  SERVO_READY, /* Verified current allows updating the STEP stream from fresh feedback. */
  SERVO_STOP_MANUAL, /* UART stop or screen exit. Latched until the visit ends. */
  SERVO_RETRY_FEEDBACK, /* Feedback became invalid after setup began. */
  SERVO_RETRY_CURRENT, /* Saved current cannot energize the driver. */
  SERVO_RETRY_DRIVER, /* Driver UART configuration was rejected or failed. */
  SERVO_RETRY_TIMER, /* Timer 0 could not accept a feedback rate. */
} servo_state_t;

typedef struct {
  bool requested; /* True while the operator or MMU requests feedback on this feeder. */
  servo_state_t state; /* UART setup, readiness, stop or recovery reason. */
  uint8_t recovery_samples; /* Consecutive fresh samples since release and retry delay. */
  uint32_t recovery_sequence; /* Last conversion examined during recovery. */
  uint32_t retry_started_ms; /* Wrapping tick when the driver was released. */
  uint32_t sequence; /* Last conversion consumed for this stream. */
  int16_t target_pps; /* Last accepted signed STEP target, zero when the stream is released. */
} servo_channel_t;

static servo_channel_t servos[FEEDER_CHANNEL_COUNT];
/* RAM-only host selection. Bit index matches the zero-based feeder index.
 * The running requests are separate so the LCD can temporarily take ownership.
 */
static uint8_t active_feeders;
static uint8_t servo_uart_owner = SERVO_NO_OWNER; /* Feeder index owning the single pending TMC2209 transaction. */

 /* Feeder order follows the physical socket labels on the SKR board. Keep
 * the translation explicit so the UI never uses Setup as a socket index.
 */
static const stepper_channel_t feeder_sockets[FEEDER_CHANNEL_COUNT] = {
    STEPPER_X, STEPPER_Y, STEPPER_Z, STEPPER_E0, STEPPER_E1,
};
/* Map each menu color to its active red, green and blue components. The
 * selected brightness supplies the intensity for each active component.
 */
static const bool backlight_rgb[FEEDER_BACKLIGHT_COUNT][3] = {
    [FEEDER_BACKLIGHT_WHITE] = {true, true, true},
    [FEEDER_BACKLIGHT_RED] = {true, 0u, 0u},
    [FEEDER_BACKLIGHT_GREEN] = {0u, true, 0u},
    [FEEDER_BACKLIGHT_BLUE] = {0u, 0u, true},
    [FEEDER_BACKLIGHT_YELLOW] = {true, true, 0u},
    [FEEDER_BACKLIGHT_CYAN] = {0u, true, true},
    [FEEDER_BACKLIGHT_MAGENTA] = {true, 0u, true},
};

/* Pack the two encoder signals into the form expected by the transition
 * lookup.
 */
static uint8_t encoder_pins(void) {
  return (gpio_read(BOARD_DISPLAY_ENCODER_A_PIN) << 1u) |
         gpio_read(BOARD_DISPLAY_ENCODER_B_PIN);
}

void feeder_panel_initialize(feeder_controller_t *controller) {
  /* TODO: verify on hardware the detent sequence and active-low button. */
  gpio_configure_input(BOARD_DISPLAY_ENCODER_A_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_B_PIN, true);
  gpio_configure_input(BOARD_DISPLAY_ENCODER_BUTTON_PIN, true);
  /* Sample the initial electrical states before polling so startup does not
   * fabricate an encoder transition or click.
   */
  encoder.previous = encoder_pins();
  encoder.pressed = !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN);
  /* Use the shared feeder settings and seed defaults before the SD service
   * attempts a restore.
   */
  ui.controller = controller;
  feeder_settings_defaults(controller);

  /* Set up the identified TMC2209 at boot, with ENABLE still inactive.
   * Leave the UI's enable request clear so this transaction cannot energize
   * the motor. An explicit Enable reapplies the selected current after SD load.
   */
  (void)tmc2209_configure(STEPPER_X, FEEDER_CURRENT_DEFAULT, false);
}

/* Sample the commanded enable and timer activity for button interpretation
 * and rendering. The interrupt may complete a move between panel passes.
 */
static void sample_stepper_state(void) {
  /* Both motor screens display the selected socket's actual timer state. */
  if (ui.screen == FEEDER_UI_STEPPER || ui.screen == FEEDER_UI_STALL_TEST) {
    stepper_channel_t const socket = feeder_sockets[ui.channel];
    ui.stepper_supported = tmc2209_supported(socket);
    ui.stepper_enabled = stepper_bench_enabled(socket);
    ui.stepper_running = stepper_bench_running(socket);
  }
}

/* The LCD follows the selected feeder; requested streams are serviced
 * regardless of which feeder the LCD is displaying.
 */
static bool servo_screen(void) {
  /* The separate PID screen is the only panel entry that starts feedback. */
  return ui.screen == FEEDER_UI_TEST_PID;
}

static bool sensor_screen(void) {
  /* These screens allow the operator to handle the shuttle by hand. */
  return ui.screen == FEEDER_UI_SENSOR || ui.screen == FEEDER_UI_CALIBRATION ||
         ui.screen == FEEDER_UI_CAPTURE;
}

static void stop_servo(uint8_t index, servo_state_t reason) {
  servo_channel_t *const servo = &servos[index];
  /* Only the owner may cancel an in-flight setup. Releasing this socket
   * leaves other sockets' STEP streams and driver transactions alone.
   */
  if (servo_uart_owner == index) {
    tmc2209_cancel();
    servo_uart_owner = SERVO_NO_OWNER;
  }
  stepper_sensor_stop(feeder_sockets[index]);

  /* Clear the active PID gain and history when releasing the driver.
   * The next verified setup restores the operator's selected cap.
   * Recovery counts fresh conversions and a manual stop requires a request. */
  feeder_proportional_set_feed_cap(index, FEEDER_P_FEED_CAP_INACTIVE);
  servo->target_pps = 0;
  servo->state = reason;
  servo->retry_started_ms = hal_milliseconds();
  servo->recovery_sequence = feeder_proportional_snapshot(index)->sample.sequence;
  servo->recovery_samples = 0u;
  feeder_proportional_set_applied(index, 0);
}

/* Only the selected feeder pauses for sensor access or the powered PID test.
 * Bench jogs and stall tests use Timer 0 exclusively, so they pause all five.
 */
static bool host_servo_allowed(uint8_t index) {
  return ui.screen != FEEDER_UI_STEPPER && ui.screen != FEEDER_UI_STALL_TEST &&
         !((sensor_screen() || servo_screen()) && ui.channel == index);
}

static void set_servo_request(uint8_t index, bool active) {
  servo_channel_t *const servo = &servos[index];
  /* Preserve the history of an unchanged request. Restart a changed request
   * from a released driver so setup and fresh feedback are required again.
   */
  if (servo->requested != active) {
    stop_servo(index, active ? SERVO_IDLE : SERVO_STOP_MANUAL);
    servo->requested = active;
  }
}

feeder_panel_selection_result_t feeder_panel_request_servo(uint8_t index, bool active) {
  /* Validate the index before reading the channel or building its mask. */
  if (index >= FEEDER_CHANNEL_COUNT) {
    return FEEDER_PANEL_SELECTION_INVALID;
  }

  /* Releases bypass both gates. Report the feeder's recorded presence
   * first so the operator knows when this channel still needs loading.
   * Loaded feeders still require a clear board fault latch to activate.
   */
  if (active && ui.controller->filament[index].presence != FEEDER_FILAMENT_LOADED) {
    return FEEDER_PANEL_SELECTION_UNLOADED;
  }
  if (active && hal_fault_latched()) {
    return FEEDER_PANEL_SELECTION_FAULT;
  }

  /* Record intent even during a menu override so exiting restores the
   * latest host selection. An off command releases host motion immediately.
   */
  uint8_t const bit = (uint8_t)(1u << index);
  if (active) {
    active_feeders |= bit;
  } else {
    active_feeders &= (uint8_t)~bit;
    if (host_servo_allowed(index)) {
      set_servo_request(index, false);
    }
  }
  return FEEDER_PANEL_SELECTION_OK;
}

uint8_t feeder_panel_active_feeders(void) {
  /* Report intent even when safety checks or the LCD suspend stepping. */
  return active_feeders;
}

void feeder_panel_stop_servo(void) {
  /* Clear host and test requests before the timer release. Clear the bench
   * setup flag too, so future driver replies cannot enable a stopped motor.
   */
  active_feeders = 0u;
  ui.stepper_configuring = false;
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    set_servo_request(index, false);
  }
  stepper_stop();
}

bool feeder_panel_read_config(uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* A boot restore or SD reset can still replace the committed values. */
  if (feeder_settings_loading()) {
    return false;
  }
  feeder_settings_export(ui.controller, image);
  return true;
}

feeder_panel_config_result_t feeder_panel_write_config(
    const uint8_t image[FEEDER_SETTINGS_IMAGE_BYTES]) {
  /* Home has no pending edit previews or LCD motor tests. Require host
   * selection off so settings writes cannot affect running feedback. */
  if (ui.screen != FEEDER_UI_HOME || active_feeders != 0u ||
      ui.stepper_configuring || feeder_settings_loading()) {
    return FEEDER_PANEL_CONFIG_BUSY;
  }
  /* A motor can hold current while it emits no pulses. Check requests
   * and the timer driver before applying changes to live settings. */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    if (servos[index].requested || stepper_sensor_running(feeder_sockets[index]) ||
        stepper_bench_enabled(feeder_sockets[index])) {
      return FEEDER_PANEL_CONFIG_BUSY;
    }
  }
  /* Only a validated image changes RAM or queues a save. The normal SD
   * service handles persistence after acknowledgment. */
  if (!feeder_settings_import(ui.controller, image)) {
    return FEEDER_PANEL_CONFIG_INVALID;
  }
  feeder_settings_changed(ui.controller, hal_milliseconds());
  return FEEDER_PANEL_CONFIG_OK;
}

/* Translate physical filament travel to the socket's electrical DIR
 * level. Keep this mapping at the motor boundary so calibrated Hall
 * limits, reported rates and the raw electrical jogs retain their meaning. */
static bool drive_dir_high(uint8_t index, bool feed) {
  /* Swap the default levels for this feeder only when its wiring requires it. */
  bool const default_high = feed ? BOARD_FEEDER_DIR_FEED_HIGH : BOARD_FEEDER_DIR_RETRACT_HIGH;
  return default_high != ui.controller->stepper[index].drive_reversed;
}

/* Convert the shared per-feeder setting from its SD and encoder units
 * to STEP pulses/s for both the timer and the feedback controller. */
static uint16_t feed_rate_pps(uint8_t index) {
  return ui.controller->stepper[index].feed_rate * FEEDER_FEED_RATE_UNIT_PPS;
}

static void service_servo(uint8_t index, tmc2209_result_t result, bool uart_busy) {
  servo_channel_t *const servo = &servos[index];
  stepper_channel_t const socket = feeder_sockets[index];
  const feeder_p_snapshot_t *const feedback = feeder_proportional_snapshot(index);

  /* A deliberate stop takes precedence over automatic retries. */
  if (!servo->requested) {
    return;
  }

  /* Release active feedback before a card reset can replace calibration,
   * current and speed. Keep the request so setup can resume with the new
   * settings once storage finishes. */
  if (feeder_settings_loading()) {
    if (servo->state != SERVO_IDLE) {
      stop_servo(index, SERVO_IDLE);
    }
    return;
  }

  /* Verify calibration from the current settings before allowing motion. */
  const feeder_sensor_settings_t *sensor = &ui.controller->sensor[index];
  if (!feeder_proportional_calibrated(sensor)) {
    /* Keep the selection while waiting for a usable calibration, but
     * release the socket once and require fresh conversions on recovery.
     */
    if (servo->state != SERVO_RETRY_FEEDBACK) {
      stop_servo(index, SERVO_RETRY_FEEDBACK);
    }
    return;
  }

  /* An invalid acquisition releases the driver. Valid endpoint readings
   * still participate in midpoint control, with the direction guards
   * applied to the resulting rate below. A new fault during recovery
   * restarts qualification with ENABLE off. */
  int16_t const counts = feedback->sample.counts;
  uint32_t const sequence = feedback->sample.sequence;
  if (feedback->fault != FEEDER_P_VALID) {
    if (servo->state > SERVO_STOP_MANUAL) {
      servo->recovery_samples = 0u;
      servo->recovery_sequence = sequence;
    } else if (feedback->fault != FEEDER_P_WAITING || servo->state != SERVO_IDLE) {
      stop_servo(index, SERVO_RETRY_FEEDBACK);
    }
    return;
  }

  /* Recover with the motor released. Count fresh conversions only, and
   * back off failed setup attempts and rejected timer requests.
   */
  if (servo->state > SERVO_STOP_MANUAL) {
    uint32_t const elapsed = hal_milliseconds() - servo->retry_started_ms;
    uint32_t const delay = servo->state >= SERVO_RETRY_CURRENT ? SERVO_RETRY_DELAY_MS : 0u;
    if (elapsed < delay) {
      servo->recovery_sequence = sequence;
      return;
    }
    if (sequence == servo->recovery_sequence) {
      return;
    }
    servo->recovery_sequence = sequence;
    if (++servo->recovery_samples < SERVO_RECOVERY_SAMPLES) {
      return;
    }

    /* Verify driver configuration again before restarting motion. */
    servo->state = SERVO_IDLE;
  }

  /* Start UART verification automatically using the saved nonzero current.
   * Wait for any pending UART setup so it cannot race this request.
   */
  if (servo->state == SERVO_IDLE) {
    if (!uart_busy && servo_uart_owner == SERVO_NO_OWNER) {
      /* Report zero current separately from a driver UART failure. */
      uint8_t const current = ui.controller->stepper[index].current;
      if (current < FEEDER_CURRENT_HARDWARE_MIN || current > FEEDER_CURRENT_MAX) {
        stop_servo(index, SERVO_RETRY_CURRENT);
      } else if (tmc2209_configure(socket, current, false)) {
        servo_uart_owner = index;
        servo->state = SERVO_CONFIGURING;
      } else {
        stop_servo(index, SERVO_RETRY_DRIVER);
      }
    }
    return;
  }

  /* A successful setup consumes the current sample. Demand a new sample
   * before generating STEP so motion cannot start from pre-setup feedback.
   */
  if (servo->state == SERVO_CONFIGURING) {
    if (result == TMC2209_CONFIGURED) {
      /* Restore the selected cap and gains before consuming the next
       * conversion, including when USB takes over after an LCD test. */
      feeder_proportional_set_pid_gains(index, FEEDER_PID_DEFAULT_KI, FEEDER_PID_DEFAULT_KD);
      feeder_proportional_set_feed_cap(index, feed_rate_pps(index));
      servo->state = SERVO_READY;
      servo->sequence = feedback->sample.sequence;
      servo->target_pps = 0;
    } else if (result != TMC2209_PENDING) {
      /* Verification failed or the transaction ended without confirmation. */
      stop_servo(index, SERVO_RETRY_DRIVER);
    }
    return;
  }

  /* If Timer 0 expired between foreground passes, require fresh feedback
   * and setup even if a new conversion has replaced the expired reading. */
  bool const running = stepper_sensor_running(socket);
  if (!running && servo->target_pps != 0) {
    stop_servo(index, SERVO_RETRY_FEEDBACK);
    return;
  }
  /* An unchanged sample cannot renew the deadline or apply a cap edit. */
  if (servo->sequence == sequence) {
    return;
  }

  /* Enforce the travel guards independently of the setpoint. Apply the
   * selected cap to both directions, only on a fresh conversion, using its original expiry. */
  int16_t const cap = (int16_t)feed_rate_pps(index);
  int16_t rate = feedback->requested_pps;
  if (feeder_proportional_at_limit(sensor, counts, rate)) {
    rate = 0;
  } else if (rate > cap) {
    rate = cap;
  } else if (rate < -cap) {
    rate = -cap;
  }

  /* Zero releases the driver. On reversal, leave the conversion pending
   * until the next poll so STEP is idle before changing electrical DIR.
   */
  if (running && (rate == 0 || (rate < 0) != (servo->target_pps < 0))) {
    stepper_sensor_stop(socket);
    servo->target_pps = 0;
    if (rate != 0) {
      return;
    }
  }
  servo->sequence = sequence;
  if (rate == 0) {
    return;
  }

  /* Refresh the ramp target and absolute expiry together. Same-direction
   * updates preserve Timer 0 phase and ENABLE across Hall conversions.
   */
  bool const dir_high = drive_dir_high(index, rate > 0);
  uint16_t const magnitude = rate < 0 ? -rate : rate;
  uint32_t const deadline_ms = feedback->sample.acquired_ms + FEEDER_P_MAX_AGE_MS;
  if (stepper_sensor_set_rate(socket, dir_high, magnitude, deadline_ms)) {
    servo->target_pps = rate;
  } else {
    stop_servo(index, SERVO_RETRY_TIMER);
  }
}

/* Advance configuration and load reads without blocking panel input. A
 * verified setup is required before either motor screen can energize a socket.
 */
static void service_motor_driver(void) {
  /* Reconcile host requests before touching the driver UART. The local
   * PID visit owns its selected socket until exit, including after a stop.
   */
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    if (!(servo_screen() && ui.channel == index)) {
      bool const selected = (active_feeders & (1u << index)) != 0u;
      set_servo_request(index, selected && host_servo_allowed(index));
    }
  }

  /* Drain boot setup as well as requests made from either motor screen. */
  uint16_t load;
  tmc2209_result_t const result = tmc2209_service(&load);
  /* Route completion only to its owner. Idle peers may then start setup,
   * while already verified peers keep consuming ADC samples in parallel.
   */
  uint8_t const owner = servo_uart_owner;
  if (owner != SERVO_NO_OWNER) {
    if (result != TMC2209_PENDING) {
      servo_uart_owner = SERVO_NO_OWNER;
    }
    service_servo(owner, result, true);
  }
  for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
    if (index != owner) {
      service_servo(index, TMC2209_PENDING, result == TMC2209_PENDING);
    }

    /* Read Timer 0's ramped rate even between Hall conversions so the LCD
     * and USB report the actuator rate. The timer returns zero on release.
     * The accepted target supplies the physical feed/retract sign.
     */
    int16_t const applied = (int16_t)stepper_sensor_applied_rate(feeder_sockets[index]);
    feeder_proportional_set_applied(index, servos[index].target_pps < 0 ? -applied : applied);
  }
  if (owner != SERVO_NO_OWNER || result == TMC2209_PENDING) {
    return;
  }

  bool const stall_test = ui.screen == FEEDER_UI_STALL_TEST;
  /* The selected feeder cannot change until Back cancels the transaction. */
  if (ui.stepper_configuring) {
    ui.stepper_configuring = false;
    if (result != TMC2209_CONFIGURED) {
      ui.stepper_uart_failed = result == TMC2209_FAILED;
      return;
    }

    /* Apply the saved idle interval through the normal enable path.
     * While the stall waveform is active, Timer 0 services STEP edges
     * instead of the idle timeout.
     */
    stepper_channel_t const socket = feeder_sockets[ui.channel];
    ui.stepper_rejected = !stepper_bench_enable(
        socket, ui.controller->stepper[ui.channel].idle_seconds);
    if (stall_test && !ui.stepper_rejected) {
      /* Release the newly enabled driver if motion could not claim the timer. */
      bool const dir_high = drive_dir_high(ui.channel, ui.stall_direction == FEEDER_STALL_FEED);
      if (!stepper_start_stall_test(socket, dir_high)) {
        stepper_bench_disable(socket);
        ui.stepper_rejected = true;
      }
      /* Keep the low launch rate and let Timer 0 ramp to the measurement target. */
      stepper_stall_set_speed(socket, ui.stall_speed);
      stall_poll_ms = hal_milliseconds();
      stall_first_poll = true;
    }
    return;
  }

  /* Poll only while this screen still owns active motion. A stop from
   * another interface also cancels the driver transaction.
   */
  if (!stall_test) {
    return;
  }
  stepper_channel_t const socket = feeder_sockets[ui.channel];
  if (!stepper_bench_running(socket)) {
    return;
  }
  if (result == TMC2209_FAILED) {
    /* A bench run with no feedback cannot show where the motor stalls. */
    stepper_bench_disable(socket);
    ui.stepper_uart_failed = true;
    return;
  }
  /* Wait for the timer ramp and then let fresh full-step measurements
   * replace the previous speed's result. Ignore any reply still in flight
   * when the user turned the encoder.
   */
  uint32_t const now = hal_milliseconds();
  if (!stepper_stall_at_speed(socket)) {
    stall_poll_ms = now;
    return;
  }
  /* Publish raw load statistics only after the waveform reaches its target. */
  if (result == TMC2209_STALL_SAMPLE && !stall_first_poll) {
    feeder_ui_stall_sample(&ui, load);
  }

  /* Pace reads so requests never overlap on the single wire. The first
   * read after a speed change waits for the longer settling interval.
   */
  uint32_t const interval = stall_first_poll ? STALL_SETTLE_MS : STALL_SAMPLE_MS;
  if (now - stall_poll_ms >= interval) {
    if (tmc2209_request_stall_sample()) {
      stall_poll_ms = now;
      stall_first_poll = false;
    } else {
      /* If the driver no longer accepts reads, release the bench motor. */
      stepper_bench_disable(socket);
      ui.stepper_uart_failed = true;
    }
  }
}

/* Read the selected feeder's cached ADC conversion. The input and display
 * tasks share the foreground, so a snapshot requires no interrupt lock. */
static void sample_manual_adc(uint32_t now_ms) {
  /* Failed and stale conversions can neither populate a readout nor be saved. */
  ads1015_sample_t sample;
  ads1015_status_t const status = ads1015_snapshot(ui.channel, now_ms, &sample);
  ui.sensor_valid = status == ADS1015_READY && sample.age_ms <= FEEDER_P_MAX_AGE_MS;
  ui.sensor_counts = sample.counts;
}

void feeder_panel_input(void) {
  bool click;
  /* The button is interpreted as pressed when low. Pass both raw inputs
   * through the decoder before using movement or clicks.
   */
  int8_t direction = encoder_sample(&encoder, encoder_pins(),
      !gpio_read(BOARD_DISPLAY_ENCODER_BUTTON_PIN), &click);
  /* Refresh supported-socket and motion state before interpreting input. */
  sample_stepper_state();
  uint32_t const now_ms = hal_milliseconds();
  /* A modal consumes both turns and the dismiss click. Keep consuming input
   * until the renderer switches back, so a click at expiry cannot activate
   * an item that is still obscured. Driver service must still run.
   */
  if (jog_rate_changed && !ui.stepper_running) {
    /* Leave the LCD available for live adjustment until motion ends. */
    jog_rate_changed = false;
    feeder_settings_changed(ui.controller, now_ms);
  }
  if (status_message_text(now_ms)[0] != '\0' || dialog_drawn) {
    if (click) {
      status_message_dismiss(now_ms);
      page = PANEL_TITLE_PAGE;
      /* A modal must not intercept the click that exits powered feedback. */
      if (servo_screen()) {
        set_servo_request(ui.channel, false);
        (void)feeder_ui_press(&ui);
      }
      /* Keep a stop available on the first press even when storage
       * feedback appeared during a bench move or pending motor setup.
       */
      if ((ui.screen == FEEDER_UI_STEPPER || ui.screen == FEEDER_UI_STALL_TEST) &&
          (ui.stepper_running || ui.stepper_configuring)) {
        if (ui.stepper_configuring) {
          tmc2209_cancel();
        }
        ui.stepper_configuring = false;
        stepper_bench_disable(feeder_sockets[ui.channel]);
      }
    }
    service_motor_driver();
    return;
  }
  if (direction != 0 && servo_screen()) {
    /* Commit a Test PID detent to the same setting as Stepper. For an
     * active controller, update its gain before the next Hall conversion.
     * A simultaneous click exits and takes precedence over the edit. */
    if (!click && !feeder_settings_loading()) {
      uint8_t const previous_rate = ui.controller->stepper[ui.channel].feed_rate;
      feeder_ui_move(&ui, direction > 0);
      if (ui.controller->stepper[ui.channel].feed_rate != previous_rate) {
        if (servos[ui.channel].state == SERVO_READY) {
          feeder_proportional_set_feed_cap(ui.channel, feed_rate_pps(ui.channel));
        }
        feeder_settings_changed(ui.controller, now_ms);
      }
    }
  } else if (direction != 0 && !(click && ui.screen == FEEDER_UI_CAPTURE)) {
    uint16_t const previous_speed = ui.stall_speed;
    feeder_stepper_settings_t *motor = ui.screen == FEEDER_UI_STEPPER
                                          ? &ui.controller->stepper[ui.channel] : NULL;
    uint8_t const previous_rate = motor ? motor->feed_rate : 0u;
    feeder_ui_move(&ui, direction > 0);
    /* Apply each jog adjustment immediately and save the final starting
     * rate after the last pulse or a stop.
     */
    if (motor && motor->feed_rate != previous_rate) {
      stepper_set_speed(feeder_sockets[ui.channel], feed_rate_pps(ui.channel));
      jog_rate_changed = true;
    }
    /* Publish a live target only for a real change. Samples and the
     * minimum will restart after the new rate settles.
     */
    if (ui.screen == FEEDER_UI_STALL_TEST && ui.stall_speed != previous_speed) {
      stepper_stall_set_speed(feeder_sockets[ui.channel], ui.stall_speed);
      stall_poll_ms = hal_milliseconds();
      stall_first_poll = true;
    }
  }
  /* Let each accepted click change screen or queue storage work. Suspend
   * clicks during load or initialization so an edit does not race with
   * restored settings.
   */
  if (click && (!feeder_settings_loading() || ui.screen == FEEDER_UI_STALL_TEST || servo_screen())) {
    /* Release PID test motion before applying the Back action, including
     * when storage is busy. A later entry starts a fresh visit.
     */
    if (servo_screen()) {
      set_servo_request(ui.channel, false);
    }
    /* Capture from the freshest sample at the accepted press. The display
     * snapshot can be older because it stays fixed across multiple strips. */
    if (ui.screen == FEEDER_UI_CAPTURE) {
      sample_manual_adc(now_ms);
    }
    bool const entering_from_menu = ui.screen == FEEDER_UI_MENU;
    feeder_ui_action_t const action = feeder_ui_press(&ui);
    if (entering_from_menu && sensor_screen()) {
      /* The motor service pauses this feeder before manual work. Refresh
       * the readout from the newly selected feeder on the next display pass.
       */
      ui.sensor_valid = false;
    }
    if (servo_screen()) {
      /* Start the test with fresh PID history even if this socket was
       * already running under host control. Preserve its host selection.
       */
      set_servo_request(ui.channel, false);
      if (!hal_fault_latched()) {
        set_servo_request(ui.channel, true);
      }
    }
    switch (action) {
      case FEEDER_UI_SAVE:
        feeder_settings_changed(ui.controller, hal_milliseconds());
        break;
      case FEEDER_UI_INITIALIZE_SD:
        feeder_settings_initialize_card(ui.controller, hal_milliseconds());
        break;
      case FEEDER_UI_STALL_START:
      case FEEDER_UI_STEPPER_ENABLE: {
        /* Bench configuration must not interrupt a feedback request or
         * reconfigure a driver that is maintaining Hall position.
         */
        bool feedback_requested = false;
        for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
          feedback_requested |= servos[index].requested;
        }
        if (feedback_requested) {
          ui.stepper_rejected = true;
          break;
        }
        /* Supersede any pending boot setup so the user's request applies
         * the saved run and hold limit along with the fixed STEP resolution.
         * ENABLE stays inactive during configuration.
         */
        tmc2209_cancel();
        if (action == FEEDER_UI_STALL_START) {
          /* Cancel a prior jog or hold before applying stall-test settings. */
          stepper_bench_disable(feeder_sockets[ui.channel]);
        }
        ui.stepper_configuring = tmc2209_configure(
            feeder_sockets[ui.channel], ui.controller->stepper[ui.channel].current,
            action == FEEDER_UI_STALL_START);
        ui.stepper_rejected = !ui.stepper_configuring;
        break;
      }
      case FEEDER_UI_STEPPER_DISABLE:
        /* Cancel pending configuration before releasing a possible hold. */
        if (ui.stepper_configuring) {
          tmc2209_cancel();
        }
        ui.stepper_configuring = false;
        stepper_bench_disable(feeder_sockets[ui.channel]);
        break;
      case FEEDER_UI_STEPPER_JOG_LOW:
      case FEEDER_UI_STEPPER_JOG_HIGH:
        /* Translate the saved settings into an edge count and starting rate. */
        ui.stepper_rejected = !stepper_bench_move(
            feeder_sockets[ui.channel], action == FEEDER_UI_STEPPER_JOG_HIGH,
            ui.controller->stepper[ui.channel].jog * FEEDER_JOG_PULSES_PER_UNIT,
            feed_rate_pps(ui.channel));
        break;
      case FEEDER_UI_NO_CHANGE:
        break;
    }
    /* Restart display refresh at the top after processing a click.
     */
    page = 0u;
  }

  /* Process the input first so a pending cancellation wins over a reply
   * that became ready during this polling pass.
   */
  service_motor_driver();
}

/* Write a short label and a signed value without pulling stdio into the
 * LCD path. The sensor fields fit up to five decimal digits plus a sign. */
static char *sensor_value(char *out, const char *label, int16_t value) {
  /* Copy the label and give negative values a leading sign. */
  while (*label != '\0') {
    *out++ = *label++;
  }
  if (value < 0) {
    *out++ = '-';
    value = -value;
  }

  /* Skip leading zeros while retaining the units digit for a zero value. */
  char *const first = out;
  for (int16_t place = PANEL_DECIMAL_START; place != 0; place /= PANEL_DECIMAL_RADIX) {
    if (value >= place || place == 1 || out != first) {
      *out++ = (char)('0' + value / place);
      value %= place;
    }
  }
  *out = '\0';
  return out;
}

static const char *sensor_line(uint8_t row, char *line) {
  static const char statuses[][FEEDER_HOME_COLUMNS + 1u] = {
      [FEEDER_P_VALID] = "Feedback: OK",
      [FEEDER_P_WAITING] = "Feedback: waiting",
      [FEEDER_P_ADC_ERROR] = "Feedback: ADC error",
      [FEEDER_P_STALE] = "Feedback: stale",
      [FEEDER_P_BOARD_FAULT] = "Feedback: board fault",
  };
  static const char servo_status[][FEEDER_HOME_COLUMNS + 1u] = {
      [SERVO_IDLE] = "Servo: waits for ADC",
      [SERVO_CONFIGURING] = "Servo: driver setup",
      [SERVO_READY] = "Servo: ready",
      [SERVO_STOP_MANUAL] = "Stop: requested",
      [SERVO_RETRY_FEEDBACK] = "Retry: feedback",
      [SERVO_RETRY_CURRENT] = "Wait: motor current",
      [SERVO_RETRY_DRIVER] = "Retry: driver UART",
      [SERVO_RETRY_TIMER] = "Retry: timer refused",
  };
  static const char invalid_calibration[] = "Check Sensor points";
  static const char feed_cap[] = "OK Rate cap ";
  static const char adc[] = "ADC ";
  static const char error[] = " Err ";
  static const char target[] = "SP ";
  static const char gain[] = " Kp x100 ";
  static const char requested[] = "Req ";
  static const char applied[] = " Out ";

  /* Override the readout rows only. The UI still owns the title and Back.
   * Every line fits 21 characters, including signed counts and errors. */
  switch (row) {
    case PANEL_SENSOR_STATUS:
      /* Show the selected bidirectional rate ceiling alongside healthy feedback.
       * Leave enough room for the full diagnostic text when feedback fails. */
      if (servos[ui.channel].requested && sensor_frame.fault == FEEDER_P_VALID) {
        (void)sensor_value(line, feed_cap, sensor_frame_feed_cap);
        return line;
      }
      return statuses[sensor_frame.fault];
    case PANEL_SENSOR_COUNTS:
      (void)sensor_value(sensor_value(line, adc, sensor_frame.sample.counts),
                         error, sensor_frame.error_counts);
      break;
    case PANEL_SENSOR_GAIN:
      (void)sensor_value(sensor_value(line, target, sensor_frame.target_counts),
                         gain, sensor_frame.gain);
      break;
    case PANEL_SENSOR_SERVO:
      /* Explain a refused start before reporting the driver state. */
      if (!feeder_proportional_calibrated(&ui.controller->sensor[ui.channel])) {
        return invalid_calibration;
      }
      return servo_status[servos[ui.channel].state];
    case PANEL_SENSOR_RATE:
      (void)sensor_value(sensor_value(line, requested, sensor_frame.requested_pps),
                         applied, sensor_frame.applied_pps);
      break;
    default:
      break;
  }
  return line;
}

void feeder_panel_display(void) {
  /* Apply the preview or saved color and brightness. The driver caches the
   * applied color to avoid repeating unchanged LED data.
   */
  const bool *rgb = backlight_rgb[feeder_ui_backlight(&ui)];
  uint8_t const level = (feeder_ui_brightness(&ui) * UINT8_MAX + BACKLIGHT_ROUNDING)
                        / FEEDER_BRIGHTNESS_MAX;
  display_module_set_backlight(rgb[0] ? level : 0u, rgb[1] ? level : 0u,
                              rgb[2] ? level : 0u);

  /* Render the actual timer state, including stops initiated through UART. */
  sample_stepper_state();
  /* Switch layouts at the top of the screen. Refresh one strip at a time
   * so dismissing or replacing a message cannot block encoder polling.
   */
  uint32_t const now_ms = hal_milliseconds();
  const char *status = status_message_text(now_ms);
  bool const show_dialog = status[0] != '\0';
  if (show_dialog != dialog_drawn) {
    page = PANEL_TITLE_PAGE;
    dialog_drawn = show_dialog;
  }

  if (show_dialog) {
    /* Every dialog strip contributes to the border, including blank ones. */
    static const char empty[] = "";
    display_module_write_dialog_page(page, page == PANEL_DIALOG_TEXT_PAGE ? status : empty);
  } else if (ui.screen == FEEDER_UI_HOME) {
    /* Capture direction and animation together so artwork spanning two
     * strips stays consistent through a stop or reversal.
     */
    if (page == PANEL_TITLE_PAGE) {
      home_arrow_frame = (now_ms / PANEL_HOME_FRAME_MS) % FEEDER_HOME_ARROW_FRAMES;
      home_active_feeders = active_feeders;
      /* The timer can expire independently of the foreground servo service.
       * Only show a signed rate for a socket with an active STEP waveform.
       */
      for (uint8_t index = 0u; index < FEEDER_CHANNEL_COUNT; ++index) {
        home_servo_rates[index] = feeder_proportional_snapshot(index)->applied_pps;
      }
    }

    /* Transfer one graphical strip per panel pass to keep refresh bounded. */
    uint8_t pixels[DISPLAY_WIDTH_PIXELS];
    feeder_home_page(ui.controller, home_servo_rates, home_active_feeders, ui.channel, ui.emulate_icons,
                     home_arrow_frame, page, pixels);
    display_module_write_pixel_page(page, pixels);
  } else {
    /* Use compact rows for both live readouts. Capture sensor data at the
     * first strip so a conversion halfway through cannot split its fields. */
    bool const sensor = servo_screen();
    if (sensor && page == PANEL_TITLE_PAGE) {
      sensor_frame = *feeder_proportional_snapshot(ui.channel);
      sensor_frame_feed_cap = feed_rate_pps(ui.channel);
    }
    /* Hold the manual ADC value across strips as well, so adjacent strips
     * of the Calibrate title always render the same digits. */
    if (sensor_screen() && page == PANEL_TITLE_PAGE) {
      sample_manual_adc(now_ms);
    }
    uint8_t const height = sensor || ui.screen == FEEDER_UI_STALL_TEST
                               ? DISPLAY_READOUT_ROW_HEIGHT : DISPLAY_MENU_ROW_HEIGHT;
    uint8_t const y = page * DISPLAY_PAGE_HEIGHT;
    uint8_t const first = y / height;
    uint8_t const offset = y % height;

    /* A row boundary carries a rule if the current or preceding row is
     * selected. Use an empty logical row below the menu for the bottom rule.
     */
    char scratch[FEEDER_HOME_COLUMNS + 1u];
    bool const previous = first > PANEL_TITLE_PAGE && feeder_ui_line(&ui, first - 1u, scratch);
    char upper[FEEDER_HOME_COLUMNS + 1u];
    char lower[FEEDER_HOME_COLUMNS + 1u];
    bool const upper_selected = feeder_ui_line(&ui, first, upper);
    bool const lower_selected = feeder_ui_line(&ui, first + 1u, lower);
    display_menu_row_t rows[2] = {
        {upper, feeder_ui_arrow(&ui, first), first == PANEL_TITLE_PAGE, previous || upper_selected},
        {lower, feeder_ui_arrow(&ui, first + 1u), false, upper_selected || lower_selected},
    };

    /* Apply sensor data to either text row that intersects this strip. */
    if (sensor) {
      rows[0].text = sensor_line(first, upper);
      rows[1].text = sensor_line(first + 1u, lower);
    }
    display_module_write_menu_page(page, offset, height, rows);
  }

  /* Refresh one bounded hardware page per service pass. */
  page = (page + 1u) % DISPLAY_PAGE_COUNT;
}
