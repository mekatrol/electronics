# Feeder 2 onboard control plan

Run the Feeder 2 feedback loop on the SKR 1.4 Turbo. The onboard controller
consumes each fresh Hall sample and requests a signed STEP rate from the
supervised stepper backend. Implement proportional control (P) first,
proportional–integral–derivative control (PID) second, and a linear–quadratic
regulator (LQR) third. Use the same fixture, sensing and motion limits for
each stage. The reported Feeder 2 endpoints are 578 counts fully retracted and 1061
fully fed. The reading drops if the magnet moves beyond the sensor. Start
with an 800-count setpoint and verify usable travel, noise and response
on the bench.

Keep native USB CDC ACM as the virtual serial port for telemetry,
diagnostics, and execution of defined firmware commands. Retain UART0 for
existing wired diagnostics. The Windows and Linux host tool and its VS Code
launch remain the entry point. The board schedules the feedback loop from
its acquisition clock. Serial logging and remote requests run as bounded
foreground work.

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
  represents, how the firmware estimates it, and what the weights penalize.
- Document every struct member at its declaration, including private and
  anonymous structs. Explain its meaning, units, valid values and, where
  relevant, who owns it and when it changes. Give constants names and
  explain what each controls and why its value was chosen. Document every
  test scenario and why the expected result matters. When a configuration
  format has no comments, explain its entries in nearby Markdown.

Review the comments as part of completing each stage. A reader should be
able to follow a Hall sample from acquisition through the onboard
controller and back to a STEP pulse. Explain the stale-data stop path and
how a lost USB session releases remotely armed motion. Update comments alongside behavior changes.

## 1. Bring up USB with motion disabled

Firmware and the VS Code host check are implemented. Linux status
requests have passed on the bench. The PCB mill USB code and grblHAL LPC176x configuration were
consulted as references. The feeder backend follows the LPC1769 register
sequence in NXP UM10360 and uses no imported USB driver source.

- The 12 MHz board crystal feeds a dedicated 48 MHz USB PLL. IRQ 24 handles
  device events below the two stepper timers. TODO: verify on hardware the
  USB clock accuracy, wiring and pull-up behavior.
- The initial bring-up used binary echo to verify transfers. The timing
  protocol now uses one packet of buffering per direction and hardware
  backpressure when the host stops reading. The UART diagnostics remain
  available.
- Run the [host connectivity check](../README.md#native-usb-host-connectivity)
  on Windows and Linux with motor power disconnected. Record enumeration,
  transfers, reset, reconnect and backpressure in
  [Bench Tests](../BENCH_TESTS.md#native-usb-cdc).

## 2. Qualify the sensor and diagnostic stream

The first Linux trials measured roughly 6 Hz of fresh Feeder 2 conversions
with the stock round-robin ADS1015 service. The target had been 50 Hz.
Moving the loop onto the SKR removes the USB round trip from control timing.
The ADC cadence still constrains the onboard loop.
See the [measured results](../BENCH_TESTS.md#feeder-2-usb-timing).

- Reuse the ADS1015 driver and the documented Feeder 2 mapping, A1 at address
  0x48. TODO: verify on hardware. Profile the time spent in bus transactions,
  conversion wait and scheduler dispatch. If needed, prioritize Feeder 2
  while preserving the other channels' LCD diagnostics. Measure cadence,
  gaps and jitter on the firmware clock during LCD and SD activity. Set the
  loop cadence and stale threshold from those measurements and the plant
  response.
- Keep one diagnostic sample row per observed conversion sequence. Record
  fault or actuator state transitions as status events when there is no new
  conversion. Track sequence gaps, acquisition intervals, command results
  and link errors. Preserve the latest snapshot under USB backpressure.
- Keep the versioned, length-limited serial command path for status, stop,
  disarm and experiment setup. Add explicit commands as the onboard phases
  land, including setpoint, gains, mode and start. Validate ranges on the
  board, check the active session for commands that change motion or
  configuration, and acknowledge each command with its result and
  firmware timestamp. Require a deliberate local enable and current valid
  feedback before a remote start. Keep remote stop available to terminate an
  active run. Require a fresh arm on reconnect.
- The host normally reads diagnostics and requests status. The optional
  motor-disabled rate test remains available for USB turnaround measurements.
  Keep Windows, Linux, reset, reconnect, and backpressure checks in the
  bench record.

### Version 1 wire format

Native USB CDC carries lowercase ASCII. A line ends with LF, and fields
are separated by single spaces. Each `u32` occupies eight hexadecimal digits,
each `i16` uses four two's-complement hexadecimal digits, and each flag or
result uses one hexadecimal digit. USB packet boundaries can occur at
any position in a line. The firmware discards malformed and oversized
command lines through LF. The host can correlate a well-formed command's ACK
by session and command sequence.

| Record | Fields in order |
| --- | --- |
| `C1` host command (36 bytes before LF) | Session u32, command sequence u32, referenced sample u32, opcode, requested rate i16 |
| `T1` telemetry | Sample sequence u32, acquired tick u32, counts i16, validity flag, age u32, armed flag, requested rate i16, actual applied rate i16, fault flag |
| `A1` acknowledgment | Session u32, command sequence u32, result flag, acceptance/decision tick u32, backend tick u32, shadow rate i16 |

Milliseconds are based on the same wrapping 32-bit firmware clock. Use
unsigned subtraction for sample-to-backend latency. Telemetry reports age at
serialization, with `ffffffff` before the first completed read. The sample
sequence increments only when a conversion result is read successfully.
Fault codes are `0` healthy, `1` awaiting conversion, `2` ADC read error,
`3` sample older than 100 ms and `4` board fault. A fault clears validity.

`Q` requests status without motion authority. `A` arms a dry run with a
nonzero session ID and a current valid sample reference. `R` submits a
rate between −2000 and +2000 STEP pulses/s, including zero, with the
latest valid sample sequence. `S` stops and `D` disarms the timing session,
including when ADC feedback is invalid. Every opcode except `R` uses a
zero rate. Commands for an active session must have increasing sequences.
Use a new session ID for each arm. Result codes are `0` accepted, `1` session
error, `2` replay or out-of-order command, `3` invalid or outdated sample
reference and `4` invalid opcode, rate or session value.

An accepted control command reaches the dry-run backend on the next
scheduled pass. The ACK carries the backend consumption tick and the
resulting shadow rate. For status and rejection, both ticks describe the
decision and the shadow rate reports the current backend state. The timing
backend owns no Timer 0 or GPIO outputs. Its physical applied rate field
is always zero. USB reset, detach and host terminal close clear pending
commands and dry-run authority. Under transmit backpressure the firmware
retains a pending ACK and rebuilds telemetry from the newest snapshot as
space becomes available.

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

## 4. Onboard proportional control (P)

- Give the controller a timestamped Hall sample and setpoint in ADC counts.
  Compute signed STEP pulses per second by multiplying the position error
  by a bounded proportional gain. Run the update once per fresh conversion.
  Keep pulse generation and rate, acceleration, duration, and travel
  enforcement in the supervised stepper layer.
- Start with a small gain and test the direction at a setpoint near 800.
  Raise the gain in bounded trials. Log counts, error, requested and applied
  rate, output limits and timing. Verify that stale or invalid input,
  local stop, remote stop, and loss of remote authority release motion.
- Record the P baseline and pass the motion and sensor fault bench checks
  before enabling PID.

The current build calculates P for all five feeders. Immediately
after servicing the ADS1015, the firmware checks the latest conversion
sequence for each channel. On a fresh valid result it computes
`error = 800 - counts` and `request = clamp(trunc(error × 25 / 100), -100, 100)`.
Requests are signed STEP pulses/s, with positive meaning the trial
controller wants counts to increase. TODO: verify on hardware the physical
direction for each feeder. An ADC error, board fault or age above 250 ms
clears the request and error. The existing T1 dry-run command protocol
retains its 100 ms sample-reference limit. The P cutoff allows for
the measured 169 ms round-robin conversion interval and still needs to be
qualified under load before powered control.

The LCD updates each feeder's Sensor view from a snapshot captured at the
start of its refresh. The same controller state feeds background USB
reporting. Feeder 2 has a local bench executor scoped to its Sensor view.
It automatically verifies the saved TMC2209 current on entry with valid
feedback. The measured Y socket polarity is DIR high to feed and DIR low
to retract.
See the [Feeder 2 servo procedure](../BENCH_TESTS.md#feeder-2-sensor-servo).

Timer 0 accumulates the requested rate once per millisecond to produce a
continuous STEP stream. Each fresh conversion refreshes the signed rate
and sample expiry. A same-direction update leaves pulse phase and ENABLE
intact, including at low rates. Feeding is capped at 47 pulses/s, the
previous eight-pulse-per-169-ms average rounded down, and retracting at
100 pulses/s. Zero releases the driver, and reversal stops STEP before
changing DIR. Feed is inhibited at 950 counts to leave margin below the
1000-count ceiling.

The timer releases ENABLE at 250 ms of sample age even if foreground
polling stalls. Feedback outside 578–999 or loss of feedback releases
ENABLE and pauses the servo. Two fresh in-range readings, verified driver
configuration and another fresh reading authorize restart. Driver or
timer failures add a 500 ms retry delay. UART0 stop and Sensor exit end the
current visit. TODO: verify on hardware peak travel between samples and
after release. Stage 3 covers remotely supervised signed-rate motion.

### Proportional feedback wire format

Send `C1 00000000 00000001 00000000 M 0000` followed by LF to subscribe.
`M` is read-only and requires a zero rate. The normal A1 acknowledgment
echoes its supplied session and command sequence. A subscription begins
with one snapshot per feeder, then publishes new sample sequences and
fault and applied-rate transitions. F1 replaces automatic T1 records for that stream.
Explicit status and dry-run state changes can still produce T1 records.
A USB stream reset clears the subscription.

| Record | Fields in order |
| --- | --- |
| `F1` feedback (64 bytes including LF) | One-based feeder flag, sample sequence u32, acquired tick u32, age u32, counts i16, setpoint i16, error i16, Kp in hundredths u16, requested rate i16, applied rate i16, fault flag |

The hexadecimal widths and signed encoding match T1, with u16 occupying
four digits. Age is in milliseconds at the most recent control pass and
is `ffffffff` before an acquisition. The fault codes have the same values
as T1, with stale defined by the P cutoff. Invalid feedback preserves the
last counts, clears error and request, and sets a nonzero fault code.
Ki and Kd are zero throughout this stage. Applied rate reports the signed
Feeder 2 stream rate while Timer 0 owns it, and zero while idle. A rate limit is observable when the
unclamped proportional calculation exceeds the documented ±100 pulses/s
bound. Under USB backpressure, pending feedback is rebuilt from the latest
snapshot. Per-feeder sequence gaps show superseded conversions.

## 5. Onboard PID

- Extend the same controller interface. Use the measured interval between
  fresh conversions for integral and derivative terms. Add integral
  anti-windup at rate or acceleration saturation, and filter the derivative
  of the measured position to limit sensitivity to conversion noise.
  Reset accumulated state on disarm, stale input, and mode changes.
- Verify P behavior with integral and derivative gains set to zero. Tune
  integral action first and then derivative action in supervised trials.
  Use the P fixture, setpoint, disturbances and motion limits for comparison.

## 6. Onboard LQR

- Collect bounded input-output data around the setpoint near 800. Fit a
  discrete plant model offline and validate it against separate runs.
  Document the model states, the estimator inputs from the Hall sensor
  and applied STEP rate, the update interval, and the state and effort
  weights.
- Run the estimator and controller on the SKR in shadow mode before
  granting motion authority. Compare its predicted state and requested
  rate to measured behavior and verify the same limits and fault handling.
  Enable supervised LQR trials only after that check.
- Compare P, PID and LQR using tracking error, overshoot, settling time,
  saturation, time near travel limits and local timing deadline misses.
  Keep the plant fit and analysis offline. Use USB for logs, configuration
  and explicit commands during all trials.

Record actual wiring, measurements and motion results in
[Bench tests](../BENCH_TESTS.md). Update the README with build, USB and host
tool instructions as each stage lands.
