# MMU Feeder

Independent filament feeder firmware for the BIGTREETECH SKR 1.4 Turbo
(LPC1769) and Mini 12864 V1.0 display. The intended system actively feeds and
retracts filament across five stepper-driven channels, reducing the space needed
for a passive buffer. It is intended to work with an MMU independently of the
printer. The LCD will provide a preload workflow to feed filament up to its
sensor and onward to the MMU.

Initial sensor hardware is planned around ADS1015 ADC boards and KY-035 magnetic
sensors detecting filament tension and compression. The sensor interface should
allow other sensor types. Motor drivers, wiring, voltages, calibration and
control strategy remain to be verified. The mechanics must handle heavy full
spools as well as lighter ones.

This is a board bring-up foundation, not yet a functional feeder: motor
control, filament sensing, preload and the MMU control strategy are not
implemented. It contains a scheduler, work queue, tick, watchdog, UART loopback,
SD/FAT32 read support, LCD bring-up, and board ADC code. USB CDC is
not implemented. Hardware checks for this project remain open. Unused heater
outputs are held low by the safety code; do not attach loads until
reset states and wiring are verified.

The Mini 12864 connects directly to the SKR and has no processor of its own;
there is one firmware image. The phased plan is in [AGENTS.md](AGENTS.md).

## Prerequisites

Install:

- GNU Make.
- Arm GNU Toolchain containing `arm-none-eabi-gcc`,
  `arm-none-eabi-objcopy`, and `arm-none-eabi-size`.
- Python 3, used to insert the LPC1769 vector-table checksum.

Ensure those programs are on `PATH`. Use a terminal where GNU Make is named
`make`; on Windows this can be MSYS2, Chocolatey, Scoop, xPack, or another GNU
Make distribution.

### Windows PowerShell With WSL

Install the ARM cross-compiler and binary utilities in WSL:

```powershell
wsl sudo apt update
wsl sudo apt install gcc-arm-none-eabi binutils-arm-none-eabi
```

Then, from the project directory open in VS Code, verify the toolchain and
build the firmware:

```powershell
wsl make toolchain-check
wsl make clean all
```

The build output is:

```text
build/mainboard/btt_skr_1_4_turbo/firmware.bin
```

## VS Code and clangd

On Linux or native Windows, open the project directory in VS Code. If you
build in WSL, open it with `wsl code .` from PowerShell or use **WSL: Reopen
Folder in WSL**. Install the recommended clangd and Makefile Tools extensions
in the environment where you build. The workspace disables Microsoft C/C++
IntelliSense to avoid duplicate diagnostics.

From the project directory, generate the compilation database:

```sh
make compile-db
```

The target writes `compile_commands.json` at the repository root, where
clangd discovers it automatically. It uses the Makefile's compiler, source
list and flags for firmware C files and the host test. Generating the database
requires Python 3 and does not build the firmware. If native Windows exposes
Python 3 as `python`, use `make compile-db PYTHON=python`.

The database is ignored by Git because it contains local paths. Regenerate
it after changing source locations, build flags or toolchain settings. Pass
the same Make overrides you use to build, and generate it inside WSL when
using the WSL extension. If diagnostics remain stale, run **clangd: Restart
language server** from the command palette. `make clean` clears firmware
and test outputs while keeping the editor database available.

Use **Ctrl+Shift+B** to build, or **Terminal → Run Task** for Clean and build,
Clean, Test, and Flash. Flash requires a connected ST-Link and OpenOCD. See the
programming section.

## Build

From this directory:

```sh
make
```

`make mainboard` is an explicit alias for the default build.

Useful commands:

```sh
make clean
make print-config
make test
```

Outputs:

- `build/mainboard/btt_skr_1_4_turbo/firmware.bin`

The image is linked after the factory BTT bootloader. Copy `firmware.bin` to a
FAT32 SD card, then follow the SKR update procedure. Verify the pin map and reset-state behavior before connecting motor power or loads.

The Phase 2 diagnostic UART is UART0 at 115200 8N1 and performs bounded
one-byte loopback. Connect EXP1 to EXP1 and EXP2 to EXP2 with
power removed. After flashing and resetting, the LCD should show `MMU FEEDER` and `DISPLAY READY`. Keep motor power and loads disconnected during this test.

## Program The SKR Firmware

### Recommended: BTT SD-Card Bootloader

1. Run `wsl make clean all`.
2. Format a microSD card as FAT32.
3. Copy
   `build/mainboard/btt_skr_1_4_turbo/firmware.bin`
   to the card root as `firmware.bin`.
4. Turn off the SKR and disconnect motor power.
5. Insert the card, then power-cycle the SKR.
6. Check the card. A successful BTT bootloader update normally renames the
   file to `FIRMWARE.CUR`.

### ST-Link V2 And OpenOCD

The SKR 1.4 Turbo uses an NXP LPC1769. Use OpenOCD's `lpc17xx` target; do not
use STM32CubeProgrammer or `st-flash`.

Install OpenOCD and USB tools in WSL:

```powershell
wsl sudo apt update
wsl sudo apt install openocd usbutils
```

Wire the ST-Link V2 to the SKR SWD/JTAG programming header:

```text
ST-Link SWDIO -> SKR SWDIO
ST-Link SWCLK -> SKR SWCLK
ST-Link GND   -> SKR GND
ST-Link 3.3V  -> SKR 3.3V reference only
```

Verify the exact header labels and orientation on the board before applying
power. Do not connect the ST-Link 5 V pin. Power the SKR normally and keep
motor power disconnected.

#### First-Time WSL USB Setup

WSL needs each ST-Link USB device shared through `usbipd-win`. Install it from
an Administrator PowerShell terminal:

```powershell
winget install --interactive --exact dorssel.usbipd-win
```

Restart PowerShell after installation. Keep a WSL terminal running while
attaching USB devices:

```powershell
wsl
```

In a second Administrator PowerShell terminal, list the connected devices:

```powershell
usbipd list
```

Find the row named `STM32 STLink` with VID:PID `0483:3748`. Share its current
bus ID:

```powershell
usbipd bind --busid=<BUSID>
```

`bind` requires Administrator privileges. The equals-sign form shown above is
preferred. If `usbipd` reports that the bus ID does not exist, unplug and
reconnect the probe, rerun `usbipd list`, and use its new bus ID.

Binding is normally persistent for that USB device. Each time Windows, WSL, or
the probe restarts, attach it again from PowerShell:

```powershell
usbipd attach --wsl --busid=<BUSID>
wsl lsusb
```

`wsl lsusb` should show a line containing `0483:3748`. While attached to WSL,
the probe is unavailable to native Windows programming tools.

Confirm that `usbipd list` reports the probe as `Attached`, not merely
`Shared`:

```text
BUSID  VID:PID    DEVICE       STATE
7-1    0483:3748  STM32 STLink Attached
```

If the state is only `Shared`, attach it before running OpenOCD:

```powershell
usbipd attach --wsl --busid=<BUSID>
```

#### Add Another ST-Link

Repeat the list, bind, and attach process for every additional probe:

```powershell
usbipd list
usbipd bind --busid=<SECOND_BUSID>
usbipd attach --wsl --busid=<SECOND_BUSID>
wsl lsusb
```

Bus IDs describe USB ports and can change after moving or reconnecting a
probe. Always use the current value from `usbipd list`.

Build and program from the project directory:

```powershell
wsl make clean all
wsl make flash
```

Successful output includes:

```text
Info : STLINK V2...
Info : Target voltage: ...
Info : [lpc17xx.cpu] Cortex-M3 ... processor detected
** Programming Finished **
** Verified OK **
** Resetting Target **
shutdown command invoked
```

`** Verified OK **` confirms that OpenOCD read the programmed image back
successfully. An initial program-counter value in the LPC ROM area, such as
`0x1fff0080`, can appear when OpenOCD first halts the target and is not by
itself a programming failure.

The `flash` target programs and verifies the raw `firmware.bin` explicitly at
`0x00004000` through:

```text
interface/stlink.cfg
target/lpc17xx.cfg
```

The first 16 KiB factory BTT bootloader region is not erased or programmed.
Do not replace the raw-binary command with OpenOCD's `program` helper and an
ELF file; this OpenOCD/LPC17xx combination may write the ELF container at
address zero and destroy the bootloader.

When multiple ST-Links are attached, obtain their serial numbers with:

```powershell
wsl lsusb -v -d 0483:3748
```

Then select one for OpenOCD with:

```powershell
wsl make flash STLINK_SERIAL=<STLINK_SERIAL_NUMBER>
```

Detach the probe from WSL when finished:

```powershell
usbipd detach --busid=<BUSID>
```

Detaching does not remove the persistent binding. Use `usbipd attach` again
for the next programming session.

## Current Safety Behavior

The current firmware drives the board heater outputs low and provides no motor
control. Verify all output reset states on the actual board before attaching
loads. No feeder behavior or safety function has yet been commissioned.

## Documentation

- [AGENTS.md](AGENTS.md) - project instructions and phased plan.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) - foundation and development map.
- [docs/BENCH_TESTS.md](docs/BENCH_TESTS.md) - hardware verification checklist.
