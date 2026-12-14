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

Keep the project usable from this directory on Windows and Linux. Record
actual hardware observations in [BENCH_TESTS.md](BENCH_TESTS.md).

## Next priority - Stepper motor bring-up

Get all five stepper motors working on the SKR 1.4 Turbo.

- Identify the installed driver modules and verify the five sockets' STEP,
  DIR and ENABLE signals, driver configuration, enable polarity and current
  limits against the actual hardware.
- Keep motors disconnected during initial signal checks. Verify that driver
  enables and unused load outputs stay inactive through reset, boot,
  watchdog reset and unhandled faults.
- Implement bounded step generation and supervised bench jogs. Connect and
  test one motor at a time, verifying direction, start, stop and disable in
  both directions before testing the five channels together.
- Record the driver setup, measured signals and motion results for each
  channel in [BENCH_TESTS.md](BENCH_TESTS.md).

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

## Build

Maintain root Makefile targets `mmu_feeder`, `all`, `clean`, and
`print-config` for Windows and Linux. Keep startup and the linker script
under `src/`, board pin definitions under `src/include/`, and the passive
display under `src/display/`. Document the toolchain and commands in
[README.md](README.md#build).

`make clean all` with `arm-none-eabi-gcc` must produce
`build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin` at the BTT bootloader
application offset.

## Working rules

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
