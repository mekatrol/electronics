# MMU Feeder

Board bring-up firmware for the BIGTREETECH SKR 1.4 Turbo (LPC1769) and Mini
12864 V1.0. The firmware initializes the board clock, GPIO, SysTick and watchdog,
and runs a cooperative scheduler. It services UART0 bench commands and diagnostic loopback, the
onboard temperature ADC, the onboard SD interface and the LCD. The startup path initializes the onboard SD card and loads feeder settings
from FAT16 or FAT32 when a settings file is present.

The display, menu and Hall diagnostics are working. Feeder 2 runs local
sensor-driven control from its Test PID screen. The owner reports good
bidirectional midpoint tracking with the proportional defaults. Native
USB CDC provides firmware version and configuration access, feeder selection, live feedback and motor-disabled timing diagnostics.

## Native USB host connectivity

With motor power disconnected, install the feeder firmware and
connect the SKR's native USB port with a data cable. The firmware exposes a
USB Communications Device Class virtual serial port called **MMU Feeder**.
Look for a `COM` port on Windows 10/11 or a `/dev/ttyACM*` port on Linux.
On Linux, the account running VS Code or Python needs access to that device.
The bench firmware uses the NXP example USB identity `1fc9:0083`. Use the
port that appeared when you connected the feeder, especially if another
development board uses the same identity.

The host checker runs in the workspace's `.venv`. To recreate the environment
on Linux, run these commands from the project root.

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r tools/requirements.txt
.venv/bin/python tools/usb_connectivity.py --list
```

On Windows, use `py -m venv .venv` and run the last two commands with
`.venv\Scripts\python.exe`.

The 115200 baud setting is virtual serial metadata.

The LPC1769 uses its dedicated USB PLL for a 48 MHz USB clock, with the core
still clocked by PLL0. The USB interrupt runs below Timer 0 and Timer 1, and
the USB protocol is serviced by the foreground scheduler. The USB device
register sequence follows UM10360, chapters 4 and 11.
[NXP LPC176x/5x User Manual](https://pessina.mib.infn.it/CROSS/html/File_pdf/LPC1768_UM10360.pdf)

TODO: verify on hardware the crystal, pull-up, enumeration, reconnect and
backpressure behavior.

### Interactive feeder control

Open the project directory in VS Code with the **Python** and **Python
Debugger** extensions installed. Press **F5** to start **Feeder USB Client**
and enter the SKR serial port. Type commands in the integrated terminal. From a shell, use
`python tools/usb_connectivity.py --port /dev/ttyACM0` in the
activated virtual environment, or substitute your Windows port such as `COM5`.

| Terminal command | Effect |
| --- | --- |
| `on 3` | Select Feeder 3 for local PID feedback if it is marked loaded. Use **Load** in the feeder's LCD menu to record that filament is present. |
| `off 3` | Clear Feeder 3's USB selection. The other selections stay as they were. |
| `reset` | Clear all five selections and stop all motor activity with one command. |
| `status` | Show the selected feeders. |
| `version` | Read the running firmware release. |
| `config` | Display all committed settings as JSON. |
| `config read feeder.json` | Export all committed settings to a new JSON file. |
| `config write feeder.json` | Validate and apply the settings from a JSON file, then queue an SD save. |
| `quit` | Close the serial port. Selections stay in RAM until cleared or the board restarts. |

The client queries the current selection on connection. An acknowledgment
reports the requested selection independently of whether the driver is
stepping. Use `reset` before quitting when all feeders should be off.
To change settings, export a file, edit its values, then write it back.
The JSON groups panel settings under `panel` and channel settings under
`1` through `5`. It includes filament presence, material and color,
motor current, jog length, idle timeout, feed rate, and Hall sensor
calibration for each feeder. Panel settings cover backlight color,
brightness and status message duration. Colors, materials and presence use
the numeric values in [feeder_filament.h](src/include/feeder_filament.h)
and [feeder_state.h](src/include/feeder_state.h). Use 0 or 1 for
`sensor_reversed`. Current uses 1/32 of the configured driver reference,
jog length uses 100-pulse increments, and feed rate uses 100 pulses/s
increments. The per-feeder `drive_reversed` field is 0 for electrical DIR
high on feed and 1 for DIR low on feed. Older JSON files that omit the field
use 0. Hall point values are signed ADC counts. For new calibrations,
`sensor_low` is the retract travel limit and `sensor_high` is the feed travel
limit. Either ADC slope is valid. Set `sensor_reversed` to 1 for descending
readings when preparing a JSON file. Legacy ascending records with the flag
set retain their flipped direction.

Return the LCD to Home and stop all feeders before writing. Writes require
the full configuration and apply every validated field together. The
acknowledgment confirms application in RAM and queues the normal
`FEEDER.CFG` save. Check the LCD for the SD save result. Reads and writes
can report busy while boot settings load or an SD initialization runs.

For initial USB checks, keep the motors disconnected.

## Live feeder feedback

Open **Feeder 1–5 → Test PID** on the Mini 12864 to see feedback health, raw
Hall counts, position error, setpoint, proportional gain, servo status, and
requested and applied STEP rates. `Kp x100 25` means
0.25 STEP pulses/s per normalized position unit in Test PID. `Req` and `Out` are in STEP pulses/s.
The setpoint defaults to 800 counts and can be calibrated for each feeder.

The onboard proportional controller updates once per fresh conversion on
each feeder. The baseline controller clamps the signed request to
±100 STEP pulses/s. Invalid feedback clears the error and requested rate.
A sample older than 250 ms clears the request even if no new result
arrives. The cutoff gives margin over the 169 ms Feeder 2 scan interval
observed on Linux. Each feeder has its own PID state and defaults to the
working proportional-only gains when active.

Opening **Test PID** requests feedback on the selected feeder.
The TMC2209 must verify the saved current before STEP starts. Press the
encoder to exit and release that feeder. UART0 `!` revokes all feedback
requests and releases all drivers. All five feeders start with the Feeder 2 direction convention, Hall setpoint,
travel guards and rate limits. Calibrate each feeder under **Sensor**.

USB selections remain in effect on Home and ordinary menu screens. The
selected channel pauses in **Sensor**, calibration and capture screens.
**Test PID** takes local control of its selected channel for the visit.
The **Stepper** menu and its stall tests pause all USB-selected channels
because bench operations use Timer 0 exclusively. Leaving these screens
restores the latest USB selections. A USB `off` can clear the selection
during a test. The encoder exits the local test, and `reset` stops it.
UART0 `!` also clears all selections and stops all motors.

Any subset of the five feeders can run together. Each stream uses its own
Hall feedback. The shared driver UART verifies one socket at a time, and
already-running streams continue during another socket's setup.

### Feeder 2 direction and speed

Feeder 2 uses the **Y driver socket**. Firmware maps its Hall feedback to
**ADS1015 address `0x48`, input A1**. TODO: verify the ADC wiring on the
fixture. The operator confirmed the direction and endpoint readings.
The Hall count rises toward the feed end of travel and can fall again
if the magnet passes the sensor.

| Fresh Hall reading | Servo correction toward 800 | Y DIR | Example request at the 2,000 pulses/s cap |
| --- | --- | --- | --- |
| Below 780, toward the default Retract ADC of 578 | Feed | High | +1,815 pulses/s at 578 |
| 780 through 813, inclusive | Release the driver | STEP idle | 0 |
| Above 813, toward the default Feed ADC of 950 | Retract | Low | −1,815 pulses/s at 950 |

Test PID scales each reading by its distance from Mid ADC as a fraction of
the calibrated travel on that side. Low and Max are each 215 normalized
position units from Mid, so equivalent fractions request the same speed
with the default proportional-only gains. `FEEDER_PID_DEADBAND_COUNTS`
sets the deadband to 20 of those units (about 9.3% of each side's span).
A value of zero disables it. LCD and USB still report ADC and error in
raw counts, and the unpowered shadow P calculation still uses raw counts.
[Controller settings header](src/include/feeder_proportional.h)

A valid reading below 578 can still command feed. At or below 578 the
retract guard inhibits retract. At or above 950 the feed guard inhibits
feed and permits corrective retract, including at readings above 1000.
These corrections let the feeder follow the midpoint while the MMU
or another external system feeds or retracts filament.

Each feeder has one saved **Feed rate (pps)** from **100 to 20,000 STEP
pulses/s**, in 100 pulses/s steps. Set it in **Stepper** or turn the encoder
in **Test PID**. Both edit the same SD setting. Test PID displays it as
**Rate cap**, the bidirectional limit used in Test PID and USB `on`.
Stepper jogs use it as their target speed. The cap also selects a symmetric
P gain. A clean SD initialization sets each feeder to **200 pulses/s**.
At 2,000 the display shows `Kp x100 931`, or 9.31 pulses/s per normalized position unit beyond the deadband. `Req` is the controller's signed request. `Out` shows the
signed rate applied by Timer 0 and is zero when idle.

### Controller settings

The working configuration uses proportional control. The optional PID
terms are set at build time by `FEEDER_PID_DEFAULT_KI` and
`FEEDER_PID_DEFAULT_KD` in
[feeder_proportional.h](src/include/feeder_proportional.h). Both default
to zero. Ki is in hundredths of
(STEP pulses/s) per normalized unit-second and Kd is in hundredths of (STEP
pulses/s) per normalized unit/s. The rate cap still selects Kp as described above.
The direction and speed examples use the default zero Ki and Kd.

The integral accumulates the error beyond the deadband using elapsed
acquisition time. It skips increments that would push farther against
the rate cap or a directional travel guard. The derivative opposes Hall
position changes using a first-order low-pass filter with a 250 ms time
constant. Inside the deadband the servo requests zero and clears both
terms. Servo stop, loss of feedback and changes to the cap or gains also
clear their history. Each restart begins with a proportional-only sample.

The LCD and USB F1 stream report Kp and the combined signed request.
Each active feeder starts with the build-default Ki and Kd and maintains
its own measurement slope and integral.

### Feedback timing and stops

Timer 0 generates a continuous STEP stream between Hall conversions.
Feedback uses a 50 µs phase tick and groups STEP edges across the five
sockets, allowing up to 20,000 commanded pulses/s per channel with up to
40,000 timer interrupts/s for the group. The one-shot matches reserve
20 µs high and, at the ceiling, 30 µs low. Interrupt service and rearming
add to the nominal period. TODO: verify on hardware the actual frequency,
jitter and interrupt load with all five channels active and the LCD, USB
and sensor services running. Check STEP with the motors disconnected
before testing loaded tracking one channel at a time.

After DIR and ENABLE settle, feedback starts from zero and accelerates by
20 STEP pulses/s per millisecond toward the current request. From rest, a
sustained request of 10,000 pulses/s takes 500 ms to reach and 20,000 takes
1,000 ms. Smaller increases take proportionally less time. Each channel
ramps independently between Hall conversions. Same-direction updates preserve
STEP phase and ENABLE and apply rate reductions immediately. A reversal stops
STEP before changing DIR and starts a new ramp from zero. A zero request
releases the driver.
The timer also releases each socket’s ENABLE at 250 ms of its own sample age. After feedback
loss, the servo waits for two fresh valid readings, verifies driver
configuration again and waits for another fresh reading before stepping.
Driver UART or timer failures add a 500 ms retry delay. Zero saved current
keeps the driver off.

USB sends feedback in the foreground with command acknowledgments taking
priority. If the host stops reading, the firmware keeps the latest snapshot
for each feeder and continues running the onboard controller.

### USB wire format

Records are ASCII with single-space separators and end with LF. USB packet
boundaries can occur anywhere in a line. Numeric fields use lowercase
hexadecimal. A `u32` takes eight digits, a `u16` or two's-complement
`i16` takes four, and flags and result codes take one. The firmware
discards malformed or oversized commands through LF.

| Record | Fields in wire order |
| --- | --- |
| `C1` command (36 bytes before LF) | Session u32, command sequence u32, referenced sample u32, uppercase opcode, requested rate i16 |
| `A1` acknowledgment | Session u32, command sequence u32, result, decision tick u32, backend tick u32, shadow rate i16 |
| `T1` Feeder 2 timing telemetry | Sample sequence u32, acquisition tick u32, counts i16, validity, age u32, armed flag, dry-run requested rate i16, dry-run applied rate i16, fault |
| `F1` controller feedback (64 bytes including LF) | One-based feeder number, sample sequence u32, acquisition tick u32, age u32, counts i16, setpoint i16, raw error i16, Kp in hundredths u16, requested rate i16, applied rate i16, fault |

All rates use STEP pulses/s. Tick and age fields use the firmware's
wrapping millisecond clock. Use unsigned subtraction for elapsed time.
The sample sequence advances on each successful conversion read. Age
is `ffffffff` before the first read. Fault codes are `0` healthy,
`1` awaiting conversion, `2` ADC error, `3` stale and `4` board fault.
T1 uses a 100 ms freshness limit and F1 uses 250 ms. A fault clears T1
validity and clears F1 error and request.

| Opcode | Function |
| --- | --- |
| `Q` | Request T1 status. |
| `M` | Subscribe to F1 for all five feeders. |
| `A` | Arm a dry run with a new nonzero session ID and a current valid sample reference. |
| `R` | Set a dry-run rate from −20,000 to +20,000 pulses/s using the latest valid sample sequence. |
| `S`, `D` | Clear the dry-run rate and release the session, including when feedback is invalid. |

Only `R` accepts a nonzero rate. Commands within an active dry-run
session must have increasing command sequences. A1 echoes the session and
command sequence. Results are `0` accepted, `1` session error, `2`
repeated or out-of-order command, `3` invalid sample reference and `4`
invalid opcode, rate or session value. Accepted dry-run commands reach the
backend on a subsequent scheduler pass. For status, subscriptions and
rejections, both A1 ticks give the decision time. The T1 physical applied
rate is always zero.

Send `C1 00000000 00000001 00000000 M 0000` followed by LF to subscribe.
After the acknowledgment, F1 sends an initial snapshot of each feeder,
then reports new conversions and fault or applied-rate changes. F1 takes
over automatic T1 updates. A status request or dry-run state change can
still produce T1. USB stream reset, detach or terminal close clears the
subscription and pending dry-run state. Under transmit backpressure, the
firmware retains pending acknowledgments and sends the latest available
snapshot when there is room.

#### Feeder selection records

The interactive client and an external controller can send the same records
on the SKR port. Send one command at a time and match the reply by sequence.

| Record | Fields in wire order |
| --- | --- |
| `U1` request | Sequence u32, uppercase opcode, feeder digit |
| `V1` reply | Echoed sequence u32, result digit, selection mask u16 |

Use `N` to select a feeder and `F` to clear it, with the LCD feeder number
`1`–`5`. Use `R 0` for a global reset or `Q 0` to query the current
selection. Results are `0` accepted, `4` invalid opcode or feeder, and
`5` board fault, and `6` feeder unloaded or filament presence unknown.
An unloaded feeder returns `6` even if the board fault latch is set.
An earlier build used `5` for both reasons, so the mock displays both
possibilities for that reply. A rejected command leaves
the selection mask intact. Bit 0 maps to Feeder 1 and
bit 4 maps to Feeder 5. The sequence correlates replies. The firmware does
not use it for session ownership or replay filtering.

For example, with Feeder 3 marked loaded, send `U1 00000001 N 3`
followed by LF. If only Feeder 3 is
selected, the device replies `V1 00000001 0 0004` followed by LF. A USB
stream reset drops partial requests and pending replies. A reconnecting
client can query the current selection before deciding what to send next.

### Firmware version and configuration records

Requests are `K1 <sequence> V` for the firmware release,
`K1 <sequence> R` for a settings snapshot, and
`K1 <sequence> W <image>` for a complete settings replacement. The
sequence is a hexadecimal u32. The firmware release is independent of the
USB record version and the SD settings format version.

Replies start with `L1 <sequence> <result>`. Result `0` means accepted,
`4` means invalid command or settings image, and `7` means busy.
A successful version reply adds a release string, for example
`L1 00000001 0 1.0.0`. Write acknowledgments and rejected requests end
after the result digit.

A successful read returns five replies of the form
`L1 <sequence> 0 <offset> <data>`. The offset is a two-digit byte index.
Each data field carries up to 20 bytes encoded as contiguous lowercase
hexadecimal pairs. Offsets advance through one snapshot, starting at
`00`. The last record starts at `50` and carries three bytes. A write
carries the same 83-byte image as one field of 166 hexadecimal digits.
The image is the structured portion of `FEEDER.CFG`, from the `MMU`
signature and format byte `0e` through its final CRC-8 byte, with no
sector padding. Version `0e` stores drive polarity in the high bit of each
motor current byte. The firmware still loads version `0d` settings using
the original drive polarity and saves them in the current format on the
next edit. The byte layout and validation rules are defined in
[feeder_settings.c](src/storage/feeder_settings.c). A USB stream reset
discards partial writes and unsent snapshot chunks.

## SKR 1.4 Turbo

- LPC1769 with an Arm Cortex-M3 core and 512 KiB of internal flash.
- The application links at `0x00004000`, after the factory BTT bootloader.
- The linker uses 32 KiB of local SRAM.
- The firmware configures the core clock for 120 MHz.
- Startup and the linker script are in `src/`. Board pin definitions and HAL
  headers are in `src/include/`, with HAL implementations in `src/hal/`.

TODO: verify startup, clock timing and the memory layout on hardware.

## Mini 12864 V1.0

The passive display connects directly to EXP1 and EXP2. Its driver is included
in the SKR firmware image. With power removed, connect
EXP1 to EXP1 and EXP2 to EXP2. Keep motor power and loads disconnected during
bring-up.

The driver uses software SPI mode 3 and a UC1701 initialization sequence.
It sets the LCD electronic volume to `0x3F` and starts the three NeoPixels
at white with a level of 64 out of 255 per active color component. Home is a
title-free grid of six icons, with feeders 1–3 on top and feeders 4–5 plus
the Setup gear below. All six tiles share the same 38 × 28 pixel footprint.
Turn the wheel to move the rounded focus outline and press to open the
focused feeder menu or Setup. Each feeder shows its number next to the loaded
icon when filament is present and stopped, a clockwise arrow while feeding or
loading, or a counterclockwise arrow while retracting or unloading. During
automatic feedback control, each tile follows its motor's direction
and returns to the filament presence icon when stepping stops. Loaded feeders
that are switched on show a dot at the bottom right of the icon, including
while the motor is stopped. The arrows
rotate in quarter-turns every 400 ms. An unloaded feeder at rest shows the unloaded icon beside its
number. With default settings, all five feeders start as unloaded. Unknown
filament presence at rest shows the hourglass.
**Back** is the first selectable option in submenus and value pickers.
In **Setup → Emulate icons**, press the encoder to toggle the Home preview,
then return to Home. Feeders 1–5 show idle, unloaded, loaded, animated feed,
and animated retract, respectively. The preview only affects the display.
It starts off after a device reset and is never saved to SD.
In **Setup → Backlight color**, turn the encoder to preview white, red, green,
blue, yellow, cyan, or magenta. Press the encoder to confirm the color and
queue a save to SD. Select **Back** to restore the previous color and press
to return to Setup.
In **Setup → Backlight brightness**, turn the encoder to preview **5% to 100%**
in 5-point steps. Press to save the displayed percentage, or turn backward
past 5% to select **Back** and discard the preview. Brightness applies to
every color.
In **Setup → Status duration**, turn the encoder to choose **1 to 60 seconds**
in one-second steps. Press to save the displayed duration, or turn backward
past 1 second to select **Back** and discard the preview. The default is
**1 second**.
Status messages open a bordered dialog over the current screen. Each new
message replaces the previous one and starts a fresh timer. Press the
encoder to dismiss the dialog immediately. Turns are ignored while it is
open. When it closes, the menu or screen returns with its selection intact.
If a bench move or motor setup is active, the dismiss press also releases
the selected motor. The firmware restores the panel settings at startup.

The title uses inverted colors. Horizontal rules frame the highlighted
option. A right arrow opens another menu or screen, and the return arrow
marks Back. Menu entries can use the bottom row.

- **Back** returns home.
- **Load** and **Unload** record manual filament status and return to the home
  screen. They do not move motors or verify filament presence.
- **Material type** and **Material color** open a value picker. Turn the wheel
  to scroll through values and press to save the selected value. Select **Back**
  to exit without saving.
- **Stepper** opens the selected feeder’s enable, current, jog and idle timeout controls.

Each feeder defaults to **Unloaded**, **PLA**, and **Black**. Unloading from
the menu preserves the chosen material and color. The feeder menu scrolls to show **Stepper** above the status row.

### SD settings setup

Use the onboard SKR slot with a FAT16 or FAT32 card. The firmware supports
an unpartitioned volume or a primary MBR partition. Open **Setup** below
Feeder 5 and select **Initialise SD card**. Turn the wheel from **Back** to
**Reset and save**, then press to create a missing `FEEDER.CFG` or reset an
existing settings record to **Unloaded**, **PLA**, and **Black** for all five
feeders, a **White** backlight at **25%**, and each stepper’s defaults of **16/32**
current, **100** jog pulses and a **20-second** idle timeout. Reset also restores
the default status duration and Hall sensor calibration. The card keeps its format and
other files. This firmware uses settings format 13. Initialise the SD
settings before saving changes.
Confirming the reset returns to Home. Wait for `SD initialised` before
removing power. The message is posted after settings load successfully at boot or an SD
settings reset completes.
Creation needs a free data cluster and a free slot in the existing root
directory.

Power down before removing or inserting the card. The firmware starts the
onboard card in SPI mode at 400 kHz and switches to 15 MHz after initialization.
Load, Unload, and committed editor changes queue a save of all five feeders’
filament, shared feed rate, other stepper settings, backlight color and
brightness, and status duration. Motor enable and motion state are never
saved. The LCD shows `SD saved` after the card reports completion and the firmware reads back and verifies the
written sector.
At boot, the LCD shows `Config loaded` after restoring settings from the SD card.
`SD init failed` indicates that the card did not initialize at boot. Edits
still work in RAM if the card or settings file is unavailable. The firmware
uses defaults if the record fails validation.

- `SD boot read failed` means the firmware could not read the card’s first
  sector or the partition’s boot sector. Try reseating the card with power off.
- `Use FAT16 or FAT32` means the card layout is unsupported. A card formatted
  as exFAT or partitioned with GPT needs a compatible layout for settings.
- `Invalid FAT volume` means the firmware read the boot data but its FAT
  geometry or signature failed validation.
- `FEEDER.CFG missing` means the settings file has yet to be created.
  Choose **Setup → Initialise SD card**.
- `Check FEEDER.CFG` means the file has an unexpected size or allocation,
  is read-only, or contains unrecognized settings data. Initialization can
  reset a writable 512-byte settings file with unrecognized data.
- `SD root full` or `SD card full` means creation needs a free directory
  entry or data cluster, respectively.
- `SD create failed` means firmware could not complete and verify creation.
  If a write failed or power was lost during creation, check the volume
  for filesystem errors before retrying.
- `SD read failed` means the card initialized but a settings-sector read failed.

### Feeder sensor readout and calibration

Select a feeder on the home screen, then open **Sensor** to see its live raw
ADS1015 count, for example `ADC 500`. Select **Back** to return to the feeder
menu. The selected feeder stays released while the Sensor menu is open. Each input is measured relative to ground at the ±4.096 V full-scale
setting (2 mV per count). Keep the input voltage within the ADC supply rails.

| Feeder | ADS1015 address | Input |
|---|---|---|
| 1 | `0x48` | A0 |
| 2 | `0x48` | A1 |
| 3 | `0x48` | A2 |
| 4 | `0x48` | A3 |
| 5 | `0x49` | A0 |

The SKR I²C port uses P0.0 for SDA and P0.1 for SCL. Use a shared ground
and SDA/SCL pull-ups to 3.3 V. With the ADCs powered at 3.3 V, tie ADDR to GND
for `0x48` and to VDD for `0x49`. With the second ADC absent, Feeder 5 shows
`ADC unavailable`. The ADC driver retries about once a second while the other feeders
continue updating. TODO: verify on hardware.
Open **Sensor → Calibrate**. The title bar shows the current raw ADC reading
while you choose **Retract ADC**, **Mid ADC**, or **Feed ADC**.
Move the shuttle by hand to the end of travel in the named motor direction,
or to the desired deflection for **Mid ADC**, then press again to save the
settled reading. A turn cancels capture. A missing or stale conversion leaves
the editor waiting for a valid reading.

Set points in any order. The endpoint readings determine the feedback
direction and travel range. Test PID keeps the driver released until the
midpoint lies strictly between the two endpoints. For example, a retract
reading of 1242, midpoint of 821, and feed reading of 464 are valid with
swapped magnetic poles. Each feeder's points and derived direction are
saved to `FEEDER.CFG`.

See the [ADS1015 datasheet](https://www.ti.com/lit/ds/symlink/ads1015.pdf).

The LCD uses the printable ASCII glyphs from Marlin's public-domain
[Marlin6x12 Fixed bitmap font](https://github.com/MarlinFirmware/Marlin/blob/2.1.x/Marlin/src/lcd/dogm/fontdata/fontdata_ISO10646_1.h).
The glyphs in `src/display/display_font.c` are stored as vertical columns.
Tall glyphs and descenders are fitted to seven pixels. Fixed ten-pixel menu rows
leave blank space between the lettering and selection rules. Longer menus scroll to keep the
current option visible. Home artwork lives in
[src/display/feeder_icons.c](src/display/feeder_icons.c) as compile-time
`const` arrays. Each initializer row corresponds to a row on the LCD,
with columns ordered left to right. Change a `0` to `1` to draw that pixel.

The beeper and expansion SD detect pins are defined but unused. Runtime SD access uses the SKR onboard interface on separate pins.

| Function | SKR EXP pin | LPC1769 pin |
|---|---:|---:|
| LCD clock | EXP2-2 | P0.15 |
| LCD MOSI | EXP2-6 | P0.18 |
| Encoder button | EXP1-2 | P0.28 |
| LCD chip select | EXP1-3 | P1.18 |
| LCD data/command | EXP1-4 | P1.19 |
| LCD reset | EXP1-5 | P1.20 |
| NeoPixel data | EXP1-6 | P1.21 |
| Beeper | EXP1-1 | P1.30 |
| SD detect | EXP2-7 | P1.31 |
| Encoder A | EXP2-3 | P3.26 |
| Encoder B | EXP2-5 | P3.25 |

TODO: verify connector mapping, timing, contrast and orientation on hardware.

## Prerequisites

Install:

- GNU Make.
- Arm GNU Toolchain containing `arm-none-eabi-gcc`,
  `arm-none-eabi-objcopy`, and `arm-none-eabi-size`.
- Python 3, used to insert the LPC1769 vector-table checksum.

Ensure those programs are on `PATH`. The VS Code tasks resolve `make` through
the task shell. For native Windows, use a GNU Make installation that provides
`make.exe`, then fully quit and reopen VS Code if you changed `PATH`. In a
VS Code PowerShell terminal, use `Get-Command make, arm-none-eabi-gcc, python`
to check that the native build tools are visible. Check `Get-Command openocd`
before using **Flash**. Run `make toolchain-check` to verify the ARM build
tools before starting the combined task.

For a portable Windows setup, the VS Code tasks also search
`.vscode/.toolchain/make/bin`, `.vscode/.toolchain/arm/bin`, and
`.vscode/.toolchain/openocd/bin` before the inherited `PATH`. Extract each
distribution so its `bin` directory is at the corresponding path. These
directories are local to the checkout and ignored by Git. To use the same
tools in a regular PowerShell terminal, prepend those directories to the
terminal's `PATH`.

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
build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin
```

## VS Code and clangd

On Linux or native Windows, open the project directory in VS Code. If you
build in WSL, open it with `wsl code .` from PowerShell or use **WSL: Reopen
Folder in WSL**. Install the recommended clangd and Makefile Tools extensions
in the environment where you build. The workspace disables Microsoft C/C++
IntelliSense to avoid duplicate diagnostics.

clangd uses the repository's `.clang-format` settings when formatting C code
in VS Code. The 120-column limit leaves room for inline comments on declarations
such as `FEEDER_CURRENT_DEFAULT`.

From the project directory, run `make` to generate the compilation database
and build the firmware. To refresh the database by itself, run:

```sh
make compile-db
```

The target writes `compile_commands.json` at the repository root, where
clangd discovers it automatically. It uses the Makefile's compiler, source
list and flags for firmware C files and the host test. Generating the database
requires Python 3 and does not build the firmware. The Makefile defaults to
`python` on native Windows and `python3` on Linux and WSL. Pass `PYTHON` on the
Make command line if your installation uses a different executable name.

The database is ignored by Git because it contains local paths. The default
build refreshes it with the current source locations and compiler flags. Pass
the same Make overrides you use to build, and generate it inside WSL when
using the WSL extension. If diagnostics remain stale, run **clangd: Restart
language server** from the command palette. `make clean` removes firmware
and test outputs and `compile_commands.json`. The next default build
recreates the database.

Use **Ctrl+Shift+B** to build. In **Terminal → Run Task**, choose
**Clean, build, and flash** to rebuild from scratch and program the board.
**Clean and build**, **Clean**, **Test**, and **Flash** are also available
as separate tasks. Flashing requires a connected ST-Link and OpenOCD.

## Build

From this directory:

```sh
make
```

`make` and `make all` build the firmware and refresh the clangd compilation
database. `make mmu_feeder` builds the firmware image only.

Useful commands:

```sh
make clean
make print-config
make test
```

On 14 December 2026, `make clean all` with `arm-none-eabi-gcc` produced
`build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin` on Linux. The host runtime
tests passed with `make test`.

The image is linked after the factory BTT bootloader. Copy `firmware.bin` to a
FAT32 SD card, then follow the SKR update procedure. Verify the pin map and reset-state behavior before connecting motor power or loads.

## Stepper bring-up

Timer 0 generates STEP edges in interrupts while the foreground continues
servicing the LCD, encoder and other devices. The backend maps all five driver
sockets and accepts one waveform at a time. An enabled driver releases
automatically after its configured idle timeout (20 seconds by default),
measured from enable or the final falling STEP edge of the last powered move. The timeout runs in the stepper
backend and applies to every powered move through it. Disabling a jog
returns STEP low and releases the driver immediately. Driver ENABLE is
assumed active low.
TODO: verify on hardware, including the levels while the bootloader or reset
controls the pins. [SKR 1.4 pin reference](https://github.com/MarlinFirmware/Marlin/blob/bugfix-2.1.x/Marlin/src/pins/lpc1768/pins_BTT_SKR_V1_4.h)
[NXP LPC1769 timer reference](https://media.digikey.com/pdf/Data%20Sheets/NXP%20PDFs/LPC176x%2C5x_UM.pdf#page=501)

On UART0 at 115200 8N1, send `!` to stop and disable all active motors.
The firmware replies `+` once the stop is processed and echoes other
bytes. Use a 3.3 V logic adapter.

### Per-feeder stepper controls

Open **Feeder 1–5 → Stepper** on the Mini 12864. The feeders correspond to
SKR sockets **X, Y, Z, E0, E1** in that order. All start disabled. Powered
operation is available on all five sockets with the matching TMC2209
modules reported by the owner. **Enable** and **Stall Detect** verify the
selected driver's UART configuration before asserting ENABLE. TODO: verify
on hardware the UART jumpers, ENABLE polarity and current limit for each
socket. [SKR driver configuration](https://global.bttwiki.com/SKR%20V1.4.html)

- **Max current** sets the run and hold limit as a fraction of the carrier’s
  VREF-defined full-scale current. The range is **0/32–32/32**, with
  **16/32** as the default. **0/32** keeps the driver disabled. The actual
  motor current depends on the carrier’s reference voltage and sense
  resistors. Press the row, turn to adjust and press again to save. Opening
  the editor stops an active jog, cancels any pending enable and releases the
  driver. Select **Enable** to apply the saved limit. [TMC2209 datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/TMC2209_datasheet_rev1.09.pdf)
- **Jog steps** sets **100–30,000 STEP pulses**. Each detent adds 100
  pulses up to 1,000, then adds 1,000 pulses. Press,
  turn and press again to save. The TMC2209 uses eight STEP pulses per motor
  full step (1/8 microstepping). Mechanical travel also depends on the motor
  and drive mechanism.
- **Enable** programs the saved current and reapplies 1/8 microstepping over
  the driver UART. Firmware also programs this resolution on X at boot with
  the driver disabled. The board expects UART node 0 (MS1 and MS2 low) with the
  socket’s UART jumper installed. The driver engages after the accepted-write
  counter confirms all three register writes. **Driver UART error** leaves
  the motor disabled.
  [SKR driver UART pin map](https://github.com/MarlinFirmware/Marlin/blob/bugfix-2.1.x/Marlin/src/pins/lpc1768/pins_BTT_SKR_V1_4.h)
- **Jog DIR low** and **Jog DIR high** move an enabled motor in opposite
  directions at the saved starting rate. During a jog, turn the encoder
  to adjust the rate live and press it to stop and release the driver.
  The final adjusted rate is saved to SD after the jog finishes or is stopped.
  After an idle release, select **Enable** before jogging again.
- **Feed DIR: High / Low** selects which electrical DIR level feeds
  filament on this feeder. Use the two electrical jogs to identify which
  direction feeds toward the MMU, then stop and disable the driver. Scroll
  past **Feed rate (pps)** and press the encoder to toggle and save the
  setting. If the motor is holding, the first press releases it. The
  setting applies to feedback and stall diagnostics. Hall calibration
  remains independent.
- **Feed rate (pps)** sets the selected feeder’s jog target and feedback ceiling from
  **100 to 20,000 STEP pulses/s** in increments of 100. New settings
  start at **200 STEP pulses/s**. Jogs targeting more than 2,000 pulses/s
  launch at 2,000 pulses/s and ramp toward the selected rate. Timer 0
  applies live rate commands at
  pulse boundaries while preserving the jog’s direction and pulse count.
  Filament travel per pulse depends on the drive mechanism.
- **Idle timeout (s)** sets the selected feeder’s hold time from **1 to 120**
  seconds in one-second increments. Press to edit, turn the knob, then press
  to save to SD. Open the editor with the motor stopped. Editing releases an
  enabled motor so the next **Enable** uses the saved timeout.

- **Stall Detect Feed** and **Stall Detect Retract** are available on
  **Feeder 1–5**. The screen title identifies the direction. Each test applies
  the saved **Max current** and ramps to the shared default of 800 STEP
  pulses/s after driver setup. Feed uses the level selected in **Feed DIR**
  and retract uses the opposite level. Stop or exit the test before
  selecting the other direction.
  Turn the encoder during the test to adjust the displayed speed in
  100-pulse/s increments from 100 to 1,600 STEP pulses/s. Press the encoder
  once to stop, disable the motor and return to **Stepper**. A zero
  current setting prevents motion, and a driver UART error stops the test.
  The idle timeout applies when holding at rest and does not end this run.
- **SG load** is the latest raw StallGuard4 reading at the selected speed.
  **SG min** is the lowest reading sampled at that speed. Both readings
  restart after each speed change settles. Lower values mean less torque
  headroom. Speed and current affect the readings. The diagnostic uses
  StealthChop with CoolStep current scaling disabled. The values are live
  statistics for the bench screen. Press the encoder to stop. The Hall/PID
  loop uses Hall feedback and travel guards independently of these screens.

Before applying motor power, verify the socket signals with the motor
disconnected, and set the carrier’s reference for the motor’s current
rating. For the first unloaded jog, mark the shaft and start at 100 pulses.
[TMC2209 V1.2 carrier documentation](https://github.com/bigtreetech/BIGTREETECH-TMC2209-V1.2)

## Program The SKR Firmware

### Recommended: BTT SD-Card Bootloader

1. Run `make clean all` from Linux or native Windows, or `wsl make clean all`
   from PowerShell when building in WSL.
2. Format a microSD card as FAT32.
3. Copy
   `build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin`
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

#### Native Windows USB Driver

If OpenOCD reports `Error: open failed` before it identifies the target,
check the ST-Link in Device Manager. Windows can list the probe even when its
debug interface has no driver. For an STM32 STLink with **Code 28**, install
the signed [STSW-LINK009 USB driver](https://www.st.com/en/development-tools/stsw-link009.html)
with administrator privileges, then unplug and reconnect the probe. Once
Device Manager shows the probe working, run the VS Code **Flash** task.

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

The firmware drives both heater outputs, the heated-bed output and the fan
output low during GPIO initialization and in the fault handler.
TODO: verify output polarity and reset states on hardware before attaching loads.

## Documentation

The source comments explain how each device communicates with the controller
and how the firmware handles timing, errors and state transitions. Start with
`src/main.c` to see how the services are called, then follow their public
headers in `src/include/` into the implementations. The checked-in VS Code
files use the editor's JSON-with-comments format. Make generates the
separate, machine-readable `compile_commands.json`.


- [AGENTS.md](AGENTS.md) documents project instructions and the phased plan.

## Feeder state machine and menu

The hardware-independent controller in `src/feeder/feeder_state.c` tracks
Idle, Load Filament, Unload Filament, Retract, and Feed for each of five
channels. The menu in `src/menu/feeder_menu.c` starts Load or Unload on the
selected channel. Either operation requires all channels to be idle and locks
menu navigation, channel selection, menu actions, and new feeder operations.
The lock clears when the operation service calls `feeder_finish()` for the
active channel after the operation ends and its outputs are safe.

The control API starts Feed and Retract on idle channels. These operations can
run on different channels concurrently. Additional menu actions supply a
callback and a mask of selected-channel states in which the action is allowed.
For example, a status action can use every state and a settings action can
require Idle. Both are disabled during Load or Unload. The public headers live
under `src/include/`.

Run `make test` to verify the rotary navigation, manual filament settings,
FAT32 settings read/write against a simulated card, and controller state
transitions. The hardware-independent operation API is available for later
motor and sensor integration. Physical motion and sensor-driven completion
require feeder control and commissioning.
