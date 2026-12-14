# MMU Feeder Project Instructions

## Mission

Build independent five-channel filament feeder firmware for the BIGTREETECH SKR
1.4 Turbo (LPC1769) and Mini 12864 V1.0. Actively feed and retract filament to
an MMU, reducing the need for a space-consuming passive buffer. The LCD should
support preloading filament to its sensor and onward to the MMU. Design for
full, heavy spools as well as light spools.

Initial sensing is planned using ADS1015 ADC boards and KY-035 magnetic
sensors to detect filament tension and compression. Allow other filament sensor
interfaces. Five stepper motors are intended; motor drivers, mechanics, sensor
wiring, voltages, control thresholds and MMU interaction remain to be verified.
Keep the controller independent of the printer and usable with an MMU.

Work in phases and verify each exit check before starting the next. Keep the
project usable from this directory on Windows and Linux. The existing code is a starting point, not evidence of feeder functionality
or a completed bench test.

## Architecture and scope

- Retain layered C, bare-metal interrupts, bounded non-blocking scheduling,
  USB device/CDC, UART, SD, and the directly attached Mini 12864 where useful.
- Use one SKR firmware image; the display has no MCU or separate firmware.
- Separate filament sensors, motor drivers, feeder control, and UI through
  hardware-independent interfaces. Support five channels without assuming a
  particular sensor type.
- Exclude printer-specific motion planning, G-code, toolhead firmware and
  unrelated oven functionality. Determine driver support from actual hardware.
- Keep unused heater outputs safely off. Never energize motors or other loads
  just to prove a build. Default motor enables to a verified safe state.

## Phase 1 - Project and build

The Phase 1 Linux build exit check is recorded in [README.md](README.md#build).
The Phase 2 bench checks remain open.

Maintain root Makefile targets `mmu_feeder`, `all`, `clean`, and `print-config`
for Windows and Linux. Keep startup and the linker script under `src/`, board
pin definitions under `src/include/`, and the passive display under
`src/display/`. Build `firmware.bin` at the
BTT bootloader application offset. Document the toolchain and build commands.

Exit check: `make clean all` with `arm-none-eabi-gcc` succeeds and produces
`build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin`.

## Phase 2 - Runtime and safe board IO

Verify clocks, tick, watchdog, bounded scheduler, UART, USB CDC and SD access.
Identify and verify five motor driver connections and safe reset/fault states.
Implement non-blocking I2C and ADS1015 access after verifying wiring, addresses,
voltage levels and channel allocation. Keep unused outputs safe. Verify output levels through reset, boot, watchdog
reset and unhandled faults. Verify ADS1015 readings against known inputs.

Exit check: record physical tests of timing, communication, SD, sensor ADC
access and safe output states; motors remain disconnected during initial tests.

## Phase 3 - Display and controls

Verify EXP mapping and display hardware. Implement bounded display updates,
debounced input and feedback, then a five-channel status and preload UI.
Keep motion and safety decisions outside the display driver. Verify the LCD
contrast and orientation, encoder and button, RGB LEDs, and the sounder if
present. Review SPI transaction timing and any shared-bus use.

Exit check: display, controls and feedback pass bench tests with motors disabled.

## Phase 4 - Feeder control

Implement five independent channel state machines, abstract filament sensors,
calibration, bounded feed/retract control, configuration and preload workflow.
Define how the controller responds to tension and compression without assuming
printer communication. Add host tests for calibration, state transitions,
limits, sensor faults, timeout and multi-channel behavior.

Exit check: host simulations demonstrate preload, feed, retract and safe fault
handling for all five channels and representative sensor implementations.

## Phase 5 - Safety and commissioning

Verify motor pin mapping, direction, enable polarity and current limits with safe test
setups. Test sensor ranges and disconnection, mechanical travel, stalled or
heavy spools, timeouts, reset and watchdog behavior. Establish safe responses
to invalid sensor data and motion faults; require deliberate recovery where
appropriate. Confirm preload, feed, retract and travel limits on the assembled
mechanism. Record actual setup, results and remaining risks in
`BENCH_TESTS.md`.

Exit check: supervised bench tests demonstrate safe fault handling and reliable
feed/retract with representative empty and full spools.

## Working rules

- State the active phase at the start of work; do not silently skip exit checks.
- Update README and relevant Markdown when behavior or setup changes.
- Keep `main.c` small, interrupts short and work bounded and non-blocking.
- Use named enums for integer constants and typed `const` objects for strings
  and other data. Keep protocol values, register masks, record offsets, timing
  limits and user-visible strings out of executable expressions. Explain what
  each constant controls, including its units or encoding and why the value
  was chosen where that is not obvious.
- Document every struct member at its declaration, including private and
  anonymous structs. Explain what the member represents and, where relevant,
  its units, valid values, ownership and lifetime, or when it is updated.
- Mark uncertain hardware facts `TODO: verify on hardware` and leave affected
  outputs safe until verified.
- Add detailed comments to every new or modified code file. Explain its role
  and how it interacts with nearby modules. Within each function or method,
  comment every distinct group of logic, including setup, validation, loops,
  branches, state transitions, error handling and cleanup. Explain both what
  the code does and why it takes that approach. Prefer more useful detail
  when in doubt.
- Write for a developer with no prior knowledge of the project, connected
  devices or their datasheets. Introduce each device and relevant protocol,
  define abbreviations, and explain registers, bit fields, units, constants,
  timing, signal polarity, data formats and sequencing wherever they affect
  the code. Describe what the software assumes and mark uncertain hardware
  facts `TODO: verify on hardware`.
- Apply the same standard to public headers, assembly, linker scripts, build
  rules, tests, helper scripts and configuration. Use the file's supported
  comment syntax or document its entries in nearby Markdown if the format has
  no comments. Explain what each test scenario exercises and why its expected
  result matters. Update comments alongside behavior changes.
