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
