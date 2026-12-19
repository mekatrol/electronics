# Feeder 2 host control plan

Stream fresh Hall sensor samples over native USB CDC ACM (a USB virtual serial
port) and accept signed step-rate commands for Feeder 2. The host runs the
experimental controller and the SKR generates STEP pulses and enforces motion
limits. The reported shuttle rest position is 595 counts, with about 1000
counts at maximum compression. Use 800 counts as the initial setpoint and
verify the usable travel, noise and response on the bench.

## Commenting and documentation requirements

Apply these requirements to every stage and every new or modified code file,
including firmware, public and private headers, startup assembly, linker and
build rules, host scripts, controller examples and tests. Write for someone
who can read the language and is encountering the project, hardware and
control algorithms for the first time.

- Start each file with its purpose and how it interacts with nearby modules.
  Within each function, use natural sentences to explain what each distinct
  block does and why the implementation does it that way. Cover setup,
  validation, loops, decisions, state transitions, errors and cleanup. For
  instance, explain that the parser discards an oversized line through the
  next newline so a partial command cannot be mistaken for a new one.
- Introduce the Hall sensor, magnet and spring shuttle, the ADS1015 converter,
  the USB CDC virtual serial port, and the STEP, DIR and ENABLE signals where
  the code first relies on them. Explain relevant registers and bit fields,
  signal polarity, units, timing, data formats and sequencing. Identify
  assumptions made by the code and use `TODO: verify on hardware` where a
  hardware fact still needs confirmation.
- Introduce each control algorithm alongside its implementation. For
  proportional–integral–derivative (PID) control, explain the three terms,
  sample timing and how the integral behaves when the motor reaches a limit.
  For the linear–quadratic regulator (LQR), explain what each model state
  represents, how the host estimates it, and what the weights penalize.
  For a learned controller, explain the training and runtime inputs,
  output units, where the model comes from, and what happens when an input
  falls outside the range used for training.
- Document every struct member at its declaration, including private and
  anonymous structs. Explain its meaning, units, valid values and, where
  relevant, who owns it and when it changes. Give constants names and
  explain what each controls and why its value was chosen. Document every
  test scenario and why the expected result matters. When a configuration
  format has no comments, explain its entries in nearby Markdown.

Review the comments as part of completing each stage. A reader should be
able to follow a Hall sample from acquisition through the host controller
and back to a STEP pulse, including how stale data or a lost USB connection
stops motion. Update comments alongside behavior changes.

## 1. Bring up USB with motion disabled

- Start with the USB device and CDC class code in
  `~/repos/pcb-mill/firmware/pcb-mill/src/drivers/{usb,usb_cdc}` and compare
  it with the newer `~/repos/pcb-cnc-mill/firmware/drivers` version. The
  `pcb-mill` SKR 1.4 Turbo USB HAL is a stub. Use the checked-out
  `~/repos/grblHAL/LPC176x/src/{usb_serial.c,cdc_vcom.c,cdc_desc.c}`
  as the LPC17xx reference when choosing the device backend. Check source
  and library licenses and retain applicable notices before importing code.
- Implement the board backend for the USB clock, pins, device connection
  and interrupts. Verify the USB-specific clock source and accuracy against
  the board oscillator and existing application clock setup. Install the USB
  handler in external IRQ slot 24 in `src/startup.s`, preserving the
  bootloader offset and Timer 0/Timer 1 vectors. Confirm board wiring and
  connect behavior. TODO: verify on hardware.
- Use bounded receive and transmit buffers. Service endpoint events in short
  interrupts and parse application messages in the foreground. Prioritize
  STEP timing over USB and make telemetry replaceable under backpressure.
  Leave the existing UART diagnostic entry point available.
- Build the standard firmware image, then test enumeration, bidirectional
  transfer, reset, reconnect and a host that stops reading. Check a COM port
  on Windows and a ttyACM port on Linux. Record results with motor power
  disconnected.

## 2. Stream actual conversions and measure turnaround

- Reuse the ADS1015 driver. The documented mapping for Feeder 2 is input A1
  at address 0x48. TODO: verify on hardware. Add a sample sequence and
  acquisition timestamp updated when the conversion result is read, plus
  validity and age. Preserve LCD diagnostics for the other feeders. The
  current ADC service scans channels in rotation, so measure the fresh
  Feeder 2 rate first. If needed, prioritize its conversions in experiment
  mode while still servicing the other channels.
- Start with versioned, length-limited newline-delimited ASCII records.
  Telemetry carries sample sequence, timestamp, raw counts, validity,
  motion state, requested rate, applied step rate and fault status. Commands
  carry a session identifier, command sequence, referenced sample sequence
  and signed rate in STEP pulses per second. Include status, arm, stop and
  disarm commands. Acknowledge command acceptance and report the time it
  first takes effect in the stepper backend. Provide the same command path
  in a motor-disabled timing test.
- Build a Python serial tool for Windows and Linux that logs timestamped
  CSV, tracks dropped samples and acknowledgments, and runs a timing-only
  controller. Start at 50 Hz and try 100 Hz once fresh conversions support
  it. Use firmware timestamps to measure sample-to-command application
  latency on one clock. Record median, 95th and 99th percentiles, maximum,
  missed deadlines and sample gaps with LCD and SD activity. Repeat under
  ordinary host load and during USB disconnect and recovery.

## 3. Add supervised Feeder 2 motion

- Add a supervised signed-rate mode to the Timer 0 stepper backend. Give
  USB experiments and LCD jogs mutually exclusive ownership. Require a
  deliberate local enable for experiment mode and explicit host arming
  with a fresh sensor reading. Apply rate and acceleration limits on the
  SKR, and stop STEP generation before reversing DIR with the verified
  driver setup and hold timings.
- Define zero rate as an armed standstill and make stop and disarm release
  the driver. Enforce a firmware command lease, an experiment duration
  and travel or pulse limits independently of the host. Only a fresh,
  valid command for the active session renews the lease. Stale or invalid
  sensor feedback, lease expiry, USB reset/disconnect and local stop
  revoke motion authority. Reconnect requires a fresh arm. Set the actual
  limits from bench observations, including any travel after disabling
  under spring load. TODO: verify on hardware.
- Follow the existing bring-up procedure to verify Feeder 2 driver setup,
  enable polarity and current limits. Scope STEP, DIR and ENABLE with the
  motor disconnected, including USB faults, watchdog reset and command
  expiry. Then connect one motor and run short bounded moves in both
  directions, first unloaded and then with filament. Record the sign,
  deadband, usable travel and response delay before commanding closed-loop
  motion.

## 4. Compare controllers on the same fixture

- Use a common host controller interface that takes timestamped sensor
  data and returns a signed rate. Start with low-gain proportional control
  near 800 to verify correction direction. Add PID with anti-windup and
  use the measured sample intervals.
- Fit a discrete plant model from bounded input-output trials near 800.
  Validate it on separate runs, then use it for LQR with a state estimate
  derived from the Hall measurements and applied rates. Train or evaluate
  a learned controller offline first, then run it in shadow mode before
  allowing it to command supervised motion.
- Run each controller with the same setpoint, firmware limits and
  disturbance trials. Record tracking error, overshoot, settling time,
  time near travel limits, command saturation, and deadline misses.
  Choose the loop rate and command lease from measured plant response
  and end-to-end timing. If host latency tails or sample gaps prevent
  repeatable control, move the fast loop onto the SKR and keep USB for
  logging, setpoints and experiment setup.

Record actual wiring, measurements and motion results in
[Bench tests](../BENCH_TESTS.md). Update the README with build, USB and host
tool instructions as each stage lands.
