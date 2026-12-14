# Bench Tests

Record the board revision, firmware commit, equipment, wiring, expected and
actual results, and pass/fail for each test. The Phase 2 exit check remains
open. TODO: verify on hardware.

The planned checks are in [AGENTS.md](AGENTS.md).

## Phase 2 programming attempt

On 14 December 2026, the supplied OpenOCD 0.12.0 log showed an ST-Link
V2J37S7 connecting over HLA SWD at 1000 kHz. The probe reported 3.224901 V
and detected and halted the Cortex-M3 at `0x1fff0080`. OpenOCD then reported
`Error setting register r12` and shut down. Programming and image verification
were not confirmed. The board revision, firmware commit and wiring were not
provided.

## Rotary menu and settings checks pending

With motor power disconnected, verify both wheel directions, one menu step
per detent, one action per press, and wraparound on the home screen and feeder
menus. Check Load, Unload, Material type and Material color on each feeder.
Use a provisioned SD card and power-cycle after the LCD shows `SD saved` to
verify that each feeder restores its own settings. Repeat with a blank
settings file and with no card to check defaults and visible save failures.
TODO: verify on hardware.
