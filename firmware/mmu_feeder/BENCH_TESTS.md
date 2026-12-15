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
channels. USB CDC remains unimplemented. Display contrast and orientation,
encoder and button behavior, RGB feedback, sounder if fitted, and SPI timing
have no separate pass/fail results in this log.

The planned checks are in [AGENTS.md](AGENTS.md).

Host tests simulate the settings card and advance time in software. This log
records measurements and observations from the actual board. Record the
firmware commit and setup with each observation so later runs can reproduce
the same conditions.

## Programming attempt

On 14 December 2026, the supplied OpenOCD 0.12.0 log showed an ST-Link
V2J37S7 connecting over HLA SWD at 1000 kHz. The probe reported 3.224901 V
and detected and halted the Cortex-M3 at `0x1fff0080`. OpenOCD then reported
`Error setting register r12` and shut down. Programming and image verification
were not confirmed. The board revision, firmware commit and wiring were not
provided.

## Stepper signal and motion checks

The project owner reported a motor connected to X. No driver identification,
signal measurements or motion results have been recorded. Use Y for the first
timing capture with motor power isolated, X left plugged in and no motor on Y.
Probe the socket's logic pins using board ground as the reference.

1. Capture all five ENABLE signals and the unused load signals through power-on,
   reset, application start, watchdog reset and an unhandled fault. Record any
   transient and its duration. Confirm the installed modules' inactive level
   before enabling motor power.
2. On the LCD, open **Feeder 2 → Stepper → Y scope test** and select **Start**. Verify
   **Stop (running)** appears and Y STEP (P0.19) continues beyond two seconds.
   Measure about 500 µs high, 500 µs low and 1 ms between rising edges.
   Trigger on the STEP channel's rising edge near 1.5 V and start at 500 µs/div.
   Repeat at both DIR (P0.20) levels by clicking the DIR row while stopped.
   Confirm Y ENABLE (P2.8) remains high and X STEP remains low with X ENABLE high.
   Exercise the encoder during the run and record response and timing variation.
3. Click **Stop (running)** and confirm STEP returns low with no further edges
   and the row returns to **Start**. Start again and select **Back** to verify
   the signal stops on leaving the menu. Reopen the menu and verify it shows
   **Start**. The optional UART `y` and `Y` commands still emit finite trains.
4. For each socket, record the driver model, mode, current limit and measured
   STEP, DIR and ENABLE before a powered jog. Once verified, test one motor
   at a time in both directions and record start, completion, cancellation
   and driver release. Use the LCD to command the X jog.

### Powered X test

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
For the settings check, save different current and jog values for two
feeders, wait for the verified SD save, power-cycle and record the restored
values. Check that both drivers start disabled. TODO: verify on hardware.

### Reported X shaft stall check

On 15 December 2026, the project owner reported that 16/32 was the lowest
current setting at which they could no longer stall the shaft. The applied
load and measured phase current were unspecified. The firmware uses this
reported setting as the default current scale.

### Reported Y STEP frequency

On 15 December 2026, the project owner reported that one full cycle of
the Y scope test occupied five horizontal divisions at 200 µs/div. That
gives a period of 1 ms and a frequency of 1 kHz, matching the firmware
target. The scope's automatic readout had previously shown 10 kHz.
The project owner described the trace as extremely noisy with the probe set
to 10×. The firmware revision, scope channel attenuation, probe ground
arrangement, duty cycle and stop behavior were not recorded.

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
**Cancel** preserves the settings. Power-cycle after the LCD shows `SD saved` to
verify that each feeder restores its own settings. Repeat with a blank
settings file and with no card to check defaults and visible save failures.
Measure the onboard SD clock during initialization and transfers to verify
400 kHz and 15 MHz respectively.

In **Setup → Backlight color**, verify that the on-screen color name and panel
lighting follow each detent. Check that **Cancel** restores the previous
color, and that saving a different color restores it after a power cycle.
The connected panel was reported to show red when green was selected with
GRB byte order. Verify red, green, blue, and white with the RGB byte order
and increased brightness.
If the name changes without a lighting change, capture the NeoPixel data
signal at the panel and check the byte order, pulse widths, and low latch interval.
TODO: verify on hardware.
