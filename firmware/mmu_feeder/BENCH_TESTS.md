# Bench Tests

Record the board revision, firmware commit, equipment, wiring, expected and
actual results, and pass/fail for each test.

## Reported display and sensor operation

On 15 December 2026, the project owner reported that the display and menu
worked and the Hall-effect sensors could be read correctly. Board revision,
firmware commit, reference voltages,
ADC counts, and results for individual display and menu checks were not
supplied with this report.

The bench log still lacks measurements for clock and tick timing, watchdog
and fault recovery, UART and SD operation, all five driver connections and
inactive output levels, and the ADS1015 response to known inputs on all five
channels. Native USB CDC is implemented and awaiting bench verification.
Display contrast and orientation,
encoder and button behavior, RGB feedback, sounder if fitted, and SPI timing
have no separate pass/fail results in this log.

The planned checks are in [AGENTS.md](AGENTS.md).

Host tests simulate the settings card and advance time in software. This log
records measurements and observations from the actual board. Record the
firmware commit and setup with each observation so later runs can reproduce
the same conditions.

## Native USB CDC

Keep motor power disconnected during these checks and record the board
revision, firmware commit, host OS and observed result. On 19 December 2026,
the supplied Linux USB listing showed `1fc9:0083 MMU Feeder`. The board
opened as `/dev/ttyACM0` and passed all 18 echo probes with 4,419 bytes
returned in 0.149 s. Board revision, flashed commit and motor power state
were not recorded for this run.

| Check | Expected result | Observed |
| --- | --- | --- |
| Enumerate after power-on | Windows assigns a COM port and Linux assigns a ttyACM device. Product string is MMU Feeder. | Linux enumeration observed. Windows and the power-on sequence remain pending. |
| Run the [connectivity script](README.md#native-usb-host-connectivity) | The current firmware acknowledges the USB status request. | Pass on Linux. Windows pending. |
| Reset with the port open, then close and reopen it | The device enumerates again and a fresh status request succeeds. | Pending |
| Unplug and reconnect the data cable, then list ports again | The device returns, possibly under another port name, and a fresh status request succeeds. | Pending |
| Stop host reads during sustained transfer | Once host and board queues fill, writes back up or time out. The LCD and UART remain responsive, and status requests succeed after draining the stream or reconnecting. | Pending |

TODO: verify on hardware the 12 MHz main oscillator, USB clock accuracy,
and P2.9 pull-up assertion and release during enumeration and reconnect.

## Feeder 2 USB timing

TODO: verify on hardware the Feeder 2 Hall sensor connection to ADS1015
address `0x48`, input A1. Keep motor power disconnected and use the standard
timing build described in [README](README.md#feeder-2-usb-diagnostics).

On 19 December 2026, a Linux run on `/dev/ttyACM0` used an eight-second
50 Hz target and requested zero STEP pulses/s. The board reported 49 fresh
conversions with no sample sequence gaps. The sampled count was 580, and
the physical STEP rate field reported zero throughout. The board
acknowledged status, arm, 48 rate commands and disarm with zero rejected
commands and zero missing ACKs. The board revision, flashed commit, motor
power state, LCD activity and SD activity were unrecorded.

| Measurement | Median | p95 | p99 | Maximum |
| --- | ---: | ---: | ---: | ---: |
| Conversion interval (ms, 48 intervals) | 168 | 169 | 169 | 169 |
| Sample-to-dry-run backend (ms, 48 rate commands) | 18 | 27 | 30 | 30 |

The host missed 352 slots out of 400. Of the 48 applied dry-run commands,
13 exceeded the 20 ms deadline. The observed conversion cadence was about
6 Hz. Repeat under controlled LCD, SD and host load, and measure USB reset
and cable recovery separately.

1. Record the board revision, firmware commit, host OS, USB port, SD activity,
   LCD page and sensor wiring. Move the shuttle by hand and check the sign,
   rest counts, usable travel and raw noise. Confirm other feeders still
   update on the LCD.
2. Run a dry-run USB latency trial with `--timing --hz 50` while changing LCD pages and exercising normal SD
   settings reads or writes. Repeat under ordinary host load and on Windows
   and Linux. Keep the CSV and record median, p95, p99 and maximum
   sample-to-backend latency, acquisition intervals, sequence gaps, missing
   ACKs and missed deadlines. Repeat at 100 Hz only if investigating USB timing after fresh conversions support it.
3. Run an extended trial, disconnect USB, and reconnect during the run. Check
   the CSV for link loss, a new session and resumed telemetry. Repeat with a
   board reset. Use the new port name in a separate run if the OS changes it.
4. Check actual applied STEP rate stays zero throughout the timing trial.
   Compare the signed requested rate with the ACK shadow rate. Keep powered
   motion checks in the [stepper procedure](#stepper-signal-and-motion-checks).

## Proportional feedback

TODO: verify on hardware with motor power disconnected. Record the firmware
revision, USB port, ADC wiring, LCD activity and SD activity. Use the
[host P monitor](README.md#live-feeder-feedback) while viewing each
feeder's Sensor screen. Move the connected shuttles by hand and compare
LCD and console counts, error sign, requested rate and the ±100 STEP pulses/s
limit. On read-only feeders, check that applied rate stays zero. Record conversion intervals,
fault codes, and how quickly the requested rate clears after loss of
sensor feedback. Pause host reads and reconnect USB during a run. Compare
the resumed snapshots with the live LCD and record any sequence gaps.

## Feeder 2 Sensor servo

The project owner tested Feeder 2 and reported that Y DIR low retracts and
DIR high feeds. The Hall ADC read 578 counts fully retracted and 1061 counts
fully fed. Feeding farther makes the reading fall again as the magnet
moves beyond the sensor. Motor current, travel per STEP pulse and coast
distance were unrecorded.

In a subsequent Sensor-screen trial, the owner reported `Stop: ADC high
1046` while the live reading had returned to 585. The shuttle did not
visibly reach the high end of travel. The number of outlying conversions,
their timing relative to STEP or ENABLE and the cause were unverified.
With motor power off and the shuttle held near 585, use the USB P monitor
to check whether Feeder 2 reports another excursion while the panel is
outside Sensor. Record the feeder number, sequence and count immediately
before and after any excursion.

TODO: verify the firmware limits on hardware. Start with the
[stepper signal and motion checks](#stepper-signal-and-motion-checks) for Y.

1. With the motor disconnected, scope signals in **Feeder 2 → Sensor** while
   varying the Hall reading. At 578, check that feeding is allowed with DIR
   high. Between 800 and 950, check that a retract command uses DIR low.
   Check with a simulated positive request that feeding is inhibited at 950.
   At 1000, check that ENABLE releases and the panel shows the triggering
   count. Return the input to 585 and check two fresh in-range conversions,
   verified driver configuration and another fresh conversion precede the
   next pulse. Repeat below 578 and check that another bad sample interrupts
   recovery.
2. Check automatic recovery after ADC disconnect and driver UART failure.
   Verify the driver stays released until the fault clears, including the
   retry delay for a driver failure. Sustain an in-range error while
   scoping STEP and ENABLE. Verify regular pulses and continuous ENABLE
   across Hall samples and beyond 200 pulses. Check zero request, reversal,
   250 ms sample expiry, UART0 `!`, exit, and reset. Other Sensor screens
   should remain read-only.
3. After the signal checks pass, connect only the Y motor. Measure the peak
   count, physical travel per feed pulse and coast after driver release.
   Use the measurements to qualify the 50-count margin below the ceiling
   and the continuous feed rate before relying on either.

## Programming attempt

On 14 December 2026, the supplied OpenOCD 0.12.0 log showed an ST-Link
V2J37S7 connecting over HLA SWD at 1000 kHz. The probe reported 3.224901 V
and detected and halted the Cortex-M3 at `0x1fff0080`. OpenOCD then reported
`Error setting register r12` and shut down. Programming and image verification
were not confirmed. The board revision, firmware commit and wiring were not
provided.

On 19 December 2026, the VS Code build produced the USB-enabled
`firmware.bin`. OpenOCD 0.12.0 reported `Error: open failed` while opening
the ST-Link at the start of `make flash`. No target connection, flash write,
or image verification was logged for that attempt. The later Linux enumeration
and echo results are recorded above.

## Stepper signal and motion checks

Keep motors disconnected for the initial signal checks. Probe the
selected socket's STEP, DIR and ENABLE pins relative to board ground.

1. Capture all five ENABLE signals and the unused load signals through power-on,
   reset, application start, watchdog reset and an unhandled fault. Record any
   transient and its duration. Confirm the installed modules' inactive level
   before enabling motor power.
2. After recording each driver model, mode and current limit, use **Enable**
   and the two **Jog DIR** entries to verify the selected socket's signals.
   Check for about 5 ms between STEP rising edges and about 20 µs high.
   Verify both DIR levels, inactive ENABLE on other sockets, and STEP low
   with ENABLE inactive after **Stop + disable**.
3. Connect and test one motor at a time. Record start, direction, completion,
   cancellation and driver release in both directions.

### Powered stepper tests

The owner subsequently reported the same driver modules on all five sockets.
With motors disconnected, exercise **Enable** on each socket and capture its
UART setup and ENABLE level. Check that only the selected socket enables
after accepted-write verification. Record each VREF and verify the current
limit before connecting and jogging one motor at a time. TODO: verify on hardware.

#### Initial X setup

The project owner confirmed that X has a BIGTREETECH TMC2209 V1.2
intended for driver UART. The board was bought for this project and has no
previous working configuration. The motor came from the Z axis of a
Prusa i3 clone. It has a NEMA 17 frame and an unreadable label. The model,
rated phase current and step angle are unknown. UART routing and
communication, current limit, input microstep subdivision and powered
motion remain unverified. The owner prefers to leave the motor connected.
With the current and enable behavior verified, mark the unloaded shaft and
try the 100-pulse jog in each DIR setting from **Feeder 1 → Stepper**.
On Enable, verify that X stays inactive during the UART exchange, enables
only after write confirmation, and stays inactive if the UART link is
unavailable. Record the observed VREF, current and UART result. The
firmware requests the saved value for both run and hold, with a default
of 16/32 of the carrier’s reference limit.
With the motor disconnected, capture the boot and Enable UART exchanges.
Check that CHOPCONF.MRES is 5 (eight STEP pulses per full step) and that
GCONF.mstep_reg_select is set so the register controls STEP resolution.
Verify ENABLE stays inactive throughout boot. TODO: verify on hardware.
Record observed travel and whether the motor holds after Enable and jog
completion. Check that Disable, Stop + disable and Back release the motor.
TODO: verify on hardware. For each socket, measure ENABLE release about 20
seconds after Enable with no jog, then repeat with a jog started before the
deadline. Check that ENABLE stays active throughout the jog and releases
about 20 seconds after its final falling STEP edge. Record both idle times
and check that the menu offers Enable again after release. Set different
idle timeouts for two feeders and wait for **SD saved**. Power-cycle and
confirm both values are restored, then measure each ENABLE release against
its restored timeout.
With the motor disconnected, set a 30,000-pulse jog and capture STEP. Turn
the encoder both ways during the move, and verify the measured rate settles
to the displayed value and the full jog still produces 30,000 rising edges.
Repeat and press the encoder during a rate change to verify that STEP returns
low and ENABLE releases. Wait for **SD saved**, then check that the next jog
starts at the last selected rate. Save different current, jog and feed rate
values for two feeders, power-cycle and confirm each feeder restores its
own values and both drivers start disabled. TODO: verify on hardware.

### Stall Detect validation

TODO: verify on hardware. Start with the signal checks with the motor
disconnected. On each **Feeder → Stepper → Stall Detect**, verify that the
selected ENABLE stays inactive until UART setup succeeds, then its STEP starts at 200 pulses/s
with DIR low. Turn the encoder both ways and verify that STEP changes
smoothly to the displayed rate, in 100-pulse/s increments, with limits of
100 and 1,600 pulses/s. Reopen the screen to confirm it starts at 200
pulses/s. Press the encoder during configuration, during a live speed
change, and again in a separate run during steady rotation. Confirm each exit
leaves STEP low and ENABLE inactive. Verify zero saved current keeps the
driver disabled and a failed driver UART read ends a run.

Once driver settings and unloaded jogs are verified, use a secured motor
and a guarded load fixture. At a fixed saved current, record the unloaded
**SG load** once the speed has settled. Check that a speed change clears
the old minimum and starts a fresh reading at the new speed. Increase load slowly and record **SG load** just
before the first missed steps, along with **SG min**. Press to stop as soon
as the motor stalls. Repeat with the same settings to check repeatability.
Record the saved current scale, measured STEP rate, unloaded and near-stall
readings, and observed stop behavior.

Set **SG threshold** below the unloaded reading and start another run.
Raise the load until a reading reaches or crosses the threshold. Verify
that STEP stops, ENABLE goes inactive, and **Threshold reached** and the
trigger value stay visible. Press to return to **Stepper**, then repeat
with **Off** to check the readout-only behavior. Check that a live speed
change clears the previous reading and compares against a fresh sample
after the new speed settles.

### Reported X shaft stall check

On 15 December 2026, the project owner reported that 16/32 was the lowest
current setting at which they could no longer stall the shaft. The applied
load and measured phase current were unspecified. The firmware uses this
reported setting as the default current scale.

## ADS1015 sensor checks

The connected ADS1015 A0 reading on the LCD home screen was reported working
with the initial single-input firmware. Reference voltages and measured
counts were not recorded.

Keep motors disconnected. Verify the ADS1015 supply, shared ground, 3.3 V
bus pull-ups and ADDR straps. Confirm SDA is P0.0 and SCL is P0.1. With only
`0x48` installed, check Feeder 5 → Sensor displays `Sensor unavailable` and
readings for Feeders 1–4 continue updating. Apply ground, then a measured
1.000 V to each mapped input and check that its Sensor screen reads near
0, then near 500 counts. Vary one input at a time to verify the channel
mapping. Repeat for Feeder 5 after installing `0x49`. Record measured inputs,
displayed counts and pass/fail for each feeder. TODO: verify on hardware.

## Detailed rotary menu and settings checks

With motor power disconnected, verify both wheel directions, one menu step
per detent, one action per press, and wraparound on the home screen and feeder
menus. Check Load, Unload, Material type and Material color on each feeder.
Start with a formatted FAT16 or FAT32 card without a settings file. Confirm
**Setup → Initialise SD card** (below Feeder 5) creates `FEEDER.CFG`, preserves other files, and reports
`SD initialised`. Change feeder settings, confirm initialization again, then
power-cycle to check that all five sets of defaults persist. Verify that
**Back** preserves the settings. Power-cycle after the LCD shows `SD saved` to
verify that each feeder restores its own settings. Repeat with a blank
settings file and with no card to check defaults and visible save failures.
Measure the onboard SD clock during initialization and transfers to verify
400 kHz and 15 MHz respectively.

In **Setup → Backlight color**, verify that the on-screen color name and panel
lighting follow each detent. Check that **Back** restores the previous
color, and that saving a different color restores it after a power cycle.
The connected panel was reported to show red when green was selected with
GRB byte order. Verify red, green, blue, and white with the RGB byte order
at several brightness levels.
In **Setup → Backlight brightness**, verify a live preview from 5% through
100% and check that **Back** restores the saved intensity. Save a different
brightness, wait for `SD saved`, then power-cycle and check both brightness
and color. Check that SD initialization restores white at 25%. Verify that
**Back** is the first option below the title in each submenu and picker.
If the name changes without a lighting change, capture the NeoPixel data
signal at the panel and check the byte order, pulse widths, and low latch interval.
TODO: verify on hardware.
