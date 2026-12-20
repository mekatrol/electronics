# Implementation plan for feeder stall protection and MMU3 monitoring

This extends the feeder design documented in [README.md](README.md), following
[AGENTS.md](AGENTS.md). Record measured results in [BENCH_TESTS.md](BENCH_TESTS.md).
The existing servo is a Hall-feedback loop driving a stepper. Keep that loop,
the five sockets, the Mini 12864 and the independent operation of the SKR 1.4
Turbo. Implement stall protection first. Bring up MMU monitoring in observation
mode through the custom OctoPrint plugin before allowing it to influence the feeder.

**Important** Critical Code & Documentation Rules

Strictly follow code rules defined in [Code Rules](docs/CODE_RULES.md)

## 1. Protect each feeder against stalls in both directions

Reuse the asynchronous TMC2209 driver UART in [tmc2209.c](src/hal/tmc2209.c)
and the live load diagnostic in [feeder_panel.c](src/menu/feeder_panel.c).
The diagnostic uses an exclusive bench waveform. For normal service, schedule
driver reads in the foreground while [stepper.c](src/hal/stepper.c) continues
to generate STEP pulses on Timer 0. Give driver setup a bounded service slot
and poll moving channels fairly. Associate each read with its socket, motion
generation, direction, applied rate and request time. Discard late results
after stop, reversal, reconfiguration or release. Give each active channel a
stall-monitoring deadline derived from the measured five-channel queue latency.
Expiration must stop that channel even if the foreground has stopped running.

StallGuard4 estimates motor load from motion. TMC2209 SG_RESULT updates on full
steps. Lower readings indicate greater load. StealthChop operating conditions,
speed, current, warm-up and acceleration affect usable readings. Poll SG_RESULT
through the existing driver UART initially. The diagnostic DIAG output and its
SGTHRS/TCOOLTHRS settings are an option only if polling cannot meet the stop
budget and the board routing is verified. TODO: verify on hardware the fitted
driver, microstep/current settings and usable speed range on every socket.
The existing LCD diagnostic threshold is a starting point for characterization.
[Analog Devices TMC2209 datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/tmc2209_datasheet_rev1.09.pdf)

| State | Behaviour |
| --- | --- |
| Stopped or settling | With fresh Hall feedback and a valid local request, enter the calibrated motion range under a bounded pulse/time allowance. Ignore readings during the characterized settling period. Stop when the allowance expires without fresh usable samples. |
| Moving | Evaluate fresh samples in the calibrated direction, rate and current range. Once calibrated consecutive readings cross the trip threshold, release STEP and ENABLE for that socket and reset the loop's integral and derivative history. Preserve peer streams. |
| Paused on stall | Inhibit feed and retract. Remember the failed direction and context. Wait for a calibrated cooldown and fresh local Hall readings in the safe travel range. Stay off if the demand disappears or the sensor, travel guard or operator stop inhibits movement. A stale SG_RESULT at standstill gives no clearance. |
| Recovery probe | With continuing valid local demand, allow a supervised, bounded motion burst in the newly demanded safe direction, at a verified measurable rate and current. Use a separate clearance threshold and consecutive fresh in-range readings before restoring normal operation. Stop immediately on a renewed trip or any expired limit. |
| Locked out | After the bounded retry count or a driver/sensor fault that prevents safe probing, release the driver and report the reason. Require local acknowledgement and fresh inputs before rearming. |

Calibrate per channel and direction with full and near-empty spools, representative
filaments, rate changes and reversals. Measure the lowest useful speed and
compare normal startup loads with controlled obstructions. Set trip and clearance
thresholds, sample age, stop latency, maximum extra STEP pulses, probe pulse and
time limits, cooldown and retry count from those results. If the servo demands
motion below the useful sensing range, validate a bounded pulse strategy or
inhibit that motion until a safe strategy is established. Do not interpret a high
Hall demand or a rate cap by itself as proof of a stall. Preserve the existing Hall
sample expiry, directional travel guards, current verification, ownership and
UART0 emergency stop. Emergency stop cancels pending probes and recovery.

## 2. Primary integration — custom OctoPrint plugin

The OctoPrint host runs two independent serial sessions. OctoPrint owns the
MK4S USB-C printer session and the plugin observes it through OctoPrint hooks.
A plugin worker owns a separate USB CDC session to the SKR and sends MMU
operational snapshots. The SKR retains real-time STEP generation, Hall
feedback, stall protection, channel ownership and local fail-safes. Either
serial connection can fail without becoming a motor timing dependency.

### Plugin structure and hooks

| Component | Responsibility |
| --- | --- |
| `octoprint_mmu_feeder/__init__.py` | Plugin entry point, hook registration, OctoPrint lifecycle events, settings and read-only status reporting. |
| `printer_parser.py` | Normalize and classify received text and sent commands into typed observations with monotonic timestamps. Separate released firmware profiles and test fixtures from inference rules. |
| `mmu_state.py` | Pure state reducer for printer session, print lifecycle, MMU operation, slots, direction, confidence and errors. Use one worker as the state owner. |
| `skr_protocol.py` and `skr_link.py` | Shared wire specification, bounded framing, serial worker, handshake, heartbeat, reconnection and SKR status. |
| `templates/` and `static/` | Settings and monitor status for the two links and the most recent MMU evidence. |
| `tests/` | Host unit tests, timestamped printer transcripts, fake OctoPrint hooks/events, serial transport simulation and shared wire vectors. |

Observe outgoing commands at `octoprint.comm.protocol.gcode.sent` with no
replacement return value. Register
`octoprint.comm.protocol.gcode.received` and return the original line
unchanged on every path, including errors. Subscribe to printer connect and
disconnect and to print lifecycle events through `EventHandlerPlugin`.
Hook callbacks only enqueue bounded observations and record lost input
without blocking. Perform parsing, serial I/O, logging and UI publication
off the printer communication path. A queue gap invalidates correlation
until fresh evidence establishes it again. The plugin does not rewrite,
suppress, inject or delay printer G-code or reopen OctoPrint's printer port.
[OctoPrint G-code hooks](https://docs.octoprint.org/en/main/plugins/hooks.html)
[OctoPrint events](https://docs.octoprint.org/en/main/events/index.html)

### Reference findings and licensing

The existing Prusa MMU plugin documents an incoming hook that detects
MK4-family firmware and classifies human-readable phase/error lines. Its
outgoing hook updates the displayed tool on `T#`. Its
`plugin_prusammu_mmu_changed` event publishes a deduplicated state, tool,
previousTool and response tuple, and `getmmu` returns a cached view with
the last line. It distinguishes final unload internally. Its tool value is
evidence of host intent when obtained from a sent command. Its documented
G-code remapping and prompting are outside this project's scope. The Python
source view was unavailable during review, so exact implementation details
remain to be checked against a pinned release if needed.
[OctoPrint Prusa MMU plugin](https://github.com/jukebox42/Octoprint-PrusaMMU)

Implement independently from OctoPrint's public hooks, Prusa documentation
and captured traffic. The reference repository declares AGPL-3.0. Track the
origin and licence of dependencies and fixtures. If reuse of reference code
or assets is ever proposed, review the applicable licence and source
distribution obligations before adoption. There is no runtime dependency on
the reference plugin.

### Configuration, status and diagnostics

Provide an enable switch, SKR port selector with a stable device identifier
where available, serial line coding, reconnect and heartbeat settings within
validated bounds, and physical slot-to-feeder mapping. Use OctoPrint's existing
printer connection settings for the MK4S. Validate settings before opening a
port, reject the printer's port even through a device alias, and keep SKR
ownership exclusive while connected. Close the current SKR port cleanly before
opening a replacement. Prefer explicit selection when more than one port
matches. SKR diagnostics that require an exclusive host connection can run
after releasing the plugin's port.

Display both connection states, negotiated protocol version, print and MMU
state, requested/current/previous slots with validity and age, direction intent,
and last fault. Provide connect/reconnect status and bounded diagnostic logs.
Log time, source and sequence for transitions, loss and stale evidence, plus
parser, queue, CRC and retry counters. Make raw serial tracing opt-in and
bounded. The UI offers monitoring and connection settings only.

### Printer parsing and state transitions

Parse exact tool tokens after removing only verified line-number/checksum
envelopes and comments. Validate slot range and track command origin and resend
identity where OctoPrint exposes them. A host-streamed `T0`–`T4` identifies a
logical request. Promote it to a physical requested slot only where mapping
is known or corroborated by printer replies. Manual/LCD and storage-initiated
operations can lack a sent hook. Parse confirmed slot-bearing reports if
present, otherwise leave identity unknown. Keep previous slot from the last
supported loaded evidence and scope all correlation to the current printer
session and operation generation. A printer `ok` alone never confirms loading.

| Candidate USB line | Proposed interpretation |
| --- | --- |
| `MMU2:Feeding to FINDA` | Feed intent toward the MMU filament sensor. A manual preload can stop there. |
| `MMU2:Feeding to extruder` | Feed intent toward the extruder. |
| `MMU2:Feeding to FSensor` | Feed intent toward the printer filament sensor. |
| `MMU2:Unloading to FINDA` | Retract intent for the old path, if its slot is known. |
| `MMU2:Retract from FINDA` | Final retract phase. Require separate evidence for clear path or print completion. |
| `MMU2:Disengaging idler` | Transition or completion candidate in context. Require corroboration before changing the loaded slot. |
| `MMU2:ERR Wait for User` | Awaiting intervention. Revoke direction advisory. |
| `MMU2:Command Error` | Generic MMU fault. Preserve text and any independently verified detail. |

Also capture the plugin's other documented error phrases (help filament, internal
error and TMC failure). Preserve unknown lines for diagnostics within a bounded
log. Extract a physical slot only from a validated slot-bearing message or
corroborated evidence. A direction line by itself can establish a phase while
leaving all slot fields unknown.

| Observation | Transition and slot handling |
| --- | --- |
| Connect, printer reset or uncertain replay position | Start a new printer session in synchronizing state. Clear pending association and current validity. Use fresh printer evidence to recover. Keep last known slots only in diagnostic history. |
| New sent or reported tool request | Start pending tool change, record physical requested slot if known and preserve the previous loaded slot for the unload phase. Deduplicate verified retransmissions. |
| Unload/final retract | Publish retract intent for the known unloading path. Invalidate definite load once movement can have displaced filament. Mark empty only with validated clear-path evidence. |
| Forward feed | Publish feed intent for the new path only if the slot can be associated. Distinguish manual preload from load to extruder. |
| Idler disengagement, progress completion or terminal report | Treat idler transition as contextual evidence. Commit a loaded slot only after correlated terminal and occupancy evidence establishes the path. Unknown or ambiguous success leaves the slot unknown. |
| Error, wait-for-user or retry | Publish error and revoke direction. Preserve the active context only while it remains valid. Use fresh correlated progress to identify retry or recovery, and retire it through verified success or reset. |
| Print started, paused, resumed | Track job lifecycle separately from MMU phase. Start a job generation without overwriting corroborated loaded state. System/manual pauses withdraw job-derived intent. Resume waits for fresh evidence before publishing direction. |
| Print done, cancelled or failed | Retire job-scoped requests and direction. Keep the printer observer running for final unload or manual operation and require fresh evidence for any new advisory. A print event does not confirm the filament path or the end of MMU motion. |
| Unknown message, lost input or printer disconnect | Record diagnostic evidence. Expire or invalidate affected fields, withdraw direction and require fresh correlation. Idle silence can be normal. |

Use actual MK4S transcripts to pin exact case, prefixes, message order,
firmware version and any observed slot-bearing or terminal lines. Keep
unverified lines diagnostic-only. Passively logged `M707` replies can be
evaluated as supplemental evidence during separate bench sessions. They are
not a required dependency and the plugin sends no polling G-code. Selector
position, FINDA and extruder sensor bits can corroborate occupancy in context
but do not independently identify the loaded slot.
[Prusa Buddy G-code reference](https://help.prusa3d.com/article/buddy-firmware-specific-g-code-commands_633112)
[Prusa MMU3 register map](https://help.prusa3d.com/article/registers-mmu-mmu3_511780)

### Plugin-to-SKR protocol and link recovery

Extend the [existing SKR USB CDC line protocol](README.md#usb-wire-format) with
reserved monitor record types that cannot be mistaken for the diagnostic
command or bench rate records. Proposed version 1 uses ASCII, one space
between fields, lowercase fixed-width hexadecimal, LF termination and a
128-byte maximum including LF. A USB packet can contain part of a record or
multiple records. CRC-16/CCITT-FALSE (polynomial 0x1021, seed 0xffff, no reflection
or final XOR) covers the ASCII bytes before the space preceding the CRC.
The CRC field is four hex digits. Discard malformed, oversized, unsupported
or CRC-failing input to LF. Publish no partial state. The CRC detects accidental
corruption and confers no control authority.

| Record and direction | Fields after record type, before CRC |
| --- | --- |
| `MH1` plugin → SKR | Plugin link session ID u32, fresh per open or renegotiation. |
| `MA1` SKR → plugin | Echoed plugin link session u32, SKR connection epoch u32, status u8. Accepted status establishes protocol v1 for this pair. A mismatch or missing reply leaves the advisory disabled. |
| `MS1` plugin → SKR | Plugin link session u32, SKR connection epoch u32, sequence u32, printer session u32, job generation u32, operation generation u32, validity flags u16, job state u8, MMU phase u8, direction u8, printer health u8, fault class u8, loaded slot u8, requested slot u8, previous slot u8, evidence age in milliseconds u16. Publish the full snapshot on changes and periodically as the heartbeat. |
| `MR1` SKR → plugin | Plugin link session u32, SKR connection epoch u32, last accepted sequence u32, status u8. Acknowledge latest applied snapshot asynchronously and report stale or rejected status when available. |

Reserve slot values 00–04 for physical slots, fe for corroborated empty
(loaded field only) and ff for unknown. Define explicit enumerations and reject
reserved flag bits and impossible slot/state combinations. Validate each
slot, phase, direction and error independently. Use the age of the oldest
evidence behind any advertised advisory, with ffff denoting unavailable or
saturated age. Use the local SKR receipt timestamp plus reported age for
expiry. Heartbeats repeat facts and their advancing age, so sending them
does not refresh evidence. Neither snapshot nor acknowledgement contains
actuator commands.

Require a fresh handshake after either peer reconnects or the SKR's CDC epoch
changes. Use increasing sequence numbers with wrap-safe comparison within a
session. Ignore duplicates and old-session records. On a sequence gap revoke
any transition-dependent advisory and recover from a fresh full snapshot with
valid evidence. Flush queued stale snapshots and coalesce updates to the
latest state when the sender falls behind. Use proposed development defaults
of 500 ms between snapshots and 1,500 ms for a link timeout. Derive the
independent direction expiry from measured buffer travel and advisory latency.
On missed acknowledgements, local disconnect or port errors, close and retry
with bounded backoff. A plugin restart clears cached current state. An SKR-only
reconnect can restore a still-valid snapshot from the live printer session.
Distinguish plugin link health, printer link health and evidence validity.

### SKR integration and validation

Service the new record family through the existing foreground USB scheduler.
Expose a hardware-independent monitor snapshot with the three slot identities,
job and MMU state, direction, error, link health, validity, generations and
SKR last-update timestamp. The five spool loops read the snapshot under the
policy in section 4. Limit receive and transmit work per pass, coalesce status
traffic, and preserve existing USB diagnostics, driver UART and Timer 0 STEP
timing. On timeout, malformed-stream loss, disconnect or reset, invalidate
advisories and retain normal local sensor-controlled operation and local stop
state. Avoid automatic rearming of stopped or stall-locked feeders.

- Unit-test pass-through hooks and queue saturation, sent commands with
  checksums/comments/resends, slot remaps, fragmented and unknown lines, manual
  operations, duplicate phases, errors, retries and all job lifecycle events.
  Simulate a complete A→B change, a missing-unload trace and a start while
  already loaded. Require zero unsupported loaded-slot promotions.
- Replay timestamped MK4S captures using mocked hooks and simulated printer
  serial. Exercise fake SKR ports and two-ended protocol fixtures for framing,
  CRC, range, version, sequence wrap, stale sessions, coalescing, timeout,
  restart and acknowledgement loss. Verify neither endpoint emits a motor
  command and plugin exceptions do not alter printer traffic.
- After review, capture an OctoPrint-streamed multi-tool job, followed by
  manual/LCD operations and a printer-storage print with OctoPrint attached.
  Record physical routes, mapping, LCD events and local sensor observations.
  Measure print/serial baseline with plugin disabled and compare with the
  plugin running, including backlog, printer reconnect, SKR unplug/replug
  and host restart. Record unsupported events and timing in
  [BENCH_TESTS.md](BENCH_TESTS.md).
- Begin hardware integration with SKR receive and diagnostics only, then test
  five simultaneous feeder loops under serial load. Require unchanged
  printer G-code, no missed STEP deadlines within the bench-approved envelope,
  and no wrong-channel advisories. Enable each advisory only with verified
  evidence and adequate end-to-end latency. Keep ambiguous phases diagnostic.

## 3. Deferred fallback approaches

Evaluate only if the primary plugin fails an agreed requirement in bench
validation and the failure cannot be addressed through its documented hooks,
parser or link. Example triggers include a required standalone workflow with
no usable printer output, or an unacceptable OctoPrint dependency for a
required deployment. First demonstrate that a candidate transport can supply
the missing evidence. A different USB host alone does not add missing printer
messages. Defer fallback wiring, experiments and implementation until that
decision. Consider the options in this order.

1. **Dedicated USB host-to-UART bridge.** An embedded USB CDC host observes
   MK4S serial and sends versioned observations to the SKR. Earlier candidate
   receive pin is UART3 P4.29, subject to Wi-Fi header and electrical checks.
2. **Direct SKR USB host.** Revisit LPC1769 host support, the fitted USB-B
   board circuitry, protected VBUS and preservation of SKR USB diagnostics.
3. **Passive internal UART.** Use the retained receive-only design below if
   the internal traffic gives the missing evidence.

### Retained physical UART design

The parser and state logic would publish through the common SKR monitor
snapshot. All electrical and protocol assumptions below remain unverified
on the fitted hardware.

#### Electrical interface and receive pins

Prusa documents J6 pin 1 as USART6 TX and pin 3 as USART6 RX, ground on
7/9/11, and a separate RS-485 pair on pins 2/4. The documented limits are
connector ratings. TODO: verify on hardware which contacts the fitted MK4S
xBuddy revision and Buddy MMU3 cable actually use, connector orientation,
continuity, reference ground, measured logic swing, idle polarity and bus
direction. If the active link is differential, use a high-impedance
receiver-only differential input with no added termination or bias. A shared
pair carries both directions together. Use independent logic-side tap points if
available and safe, otherwise require unambiguous direction tagging based on
verified transaction framing or an independently observed direction signal before
enabling any feeder policy. Ambiguous direction leaves the monitor diagnostic-only.
[Prusa connector pinout](https://help.prusa3d.com/article/accessory-connectors-mk4_622345)
[Prusa MMU3 cable compatibility](https://help.prusa3d.com/article/mmu3-compatibility_470808?product=mmu3)

For separate single-ended signals, propose an inline pass-through with two
short, high-impedance sense branches. Use unidirectional input buffering or
level translation with 3.3 V SKR-side outputs, input tolerance for measured
levels, power-off isolation, and series impedance and low-capacitance protection
sized from edge and load measurements. Check the ground reference and use
isolation if the supplies cannot share a safe reference. Power the monitor from
the feeder side. Leave printer-side power and reset contacts untapped. Omit TX,
hardware flow control and all other paths that can drive either line. Verify
leakage and bus loading through power sequencing, reset, firmware boot and faults.

| LPC1769 peripheral | Receive pin and board assignment |
| --- | --- |
| UART0 | P0.3 on TFT. Existing diagnostics and local stop use P0.2/P0.3. Keep reserved. |
| UART1 | Propose P0.16 / EXP2 pin 4 for printer → MMU. This is also SPI0 SSEL on the LCD connector. Firmware assigns display clock and MOSI there but uses a separate LCD chip select on EXP1. Verify the actual cable, panel and optional display SD circuitry leave P0.16 free before muxing it. Leave P0.15 as display clock. Alternate P2.1 is X ENABLE. |
| UART2 | P0.11 is E0 DIR and P2.9 is USB connect control. Keep reserved for those functions. |
| UART3 | Propose P4.29 on Wi-Fi header for MMU → printer with Wi-Fi module absent. Leave TX P4.28 unwired. Alternate P0.1 is I²C SCL for the ADC. |

TODO: verify the proposed SKR receive pins by schematic and powered-off
continuity, with the Mini 12864 and all current accessories fitted. Keep
onboard SD, USB CDC, Hall ADC, display and the five driver UART routes
available. If UART1 is unavailable, prefer a dual hardware UART FIFO bridge on
a verified spare SPI bus or another receive-only capture peripheral with two
independent queues. Verify pin and interrupt availability, drain latency and
buffer capacity before choosing it. Use a dual-channel logic analyzer for
development captures. Avoid per-bit GPIO interrupts and foreground bit-banging
during feeder operation.
[BTT hardware files](https://github.com/bigtreetech/BIGTREETECH-SKR-V1.3)
[BTT schematic](https://raw.githubusercontent.com/bigtreetech/BIGTREETECH-SKR-V1.3/master/BTT%20SKR%20V1.4/Hardware/BTT%20SKR%20V1.4-SCH.pdf)
[Local Turbo pin diagram](docs/SKRV1.4_TURBO_Colored_PIN_Diagram.pdf)
[Current board assignments](src/include/board_pins.h)

#### UART and application protocol

Pin the printer and MMU firmware versions before coding the decoder. The Buddy
source shows that tool handling can have printer-side extrusion stages. The MMU
protocol header defines the request/response fields and codec limits. The exact
Buddy UART setup and release-matched MMU encoder and CRC helper bodies could
not be verified from the available source views. Confirm the items marked
provisional against the installed release source and a two-direction capture.
[Prusa Buddy firmware](https://github.com/prusa3d/Prusa-Firmware-Buddy)
[Buddy tool handling source](https://github.com/prusa3d/Prusa-Firmware-Buddy/blob/master/lib/Marlin/Marlin/src/gcode/control/T.cpp)
[Prusa MMU firmware](https://github.com/prusa3d/Prusa-Firmware-MMU/tree/main/src/modules)
[MMU codec header](https://prusa3d.github.io/Prusa-Firmware-Doc/Prusa-Firmware-MMU/protocol_8h_source.html)

| Item | Design baseline |
| --- | --- |
| UART frame | Provisional 115200 baud, 8 data bits, no parity, one stop bit, idle high for single-ended UART. At that rate one character takes about 87 µs. TODO: verify on hardware. |
| ASCII framing | Case-sensitive command letter and hexadecimal argument, optional additional write value, then CRC after `*`. Response carries command identity, status and an optional hexadecimal value before its CRC. The header recognizes CR or LF and lowercase hex digits and gives maximum codec sizes of 13 request bytes and 14 reply bytes. Verify exact separators, digit widths, line endings and maximum on-wire length against the encoder and captures. |
| CRC | CRC-8/CCITT using initial zero and polynomial 0x07, MSB first, no reflection or final XOR. Feed decoded request opcode, uint8 argument, then uint16 write value (zero when absent). For a response, continue with the response status byte and uint16 value. Verify uint16 byte order, omitted response value handling and write-response reconstruction against the release helper and nonzero golden vectors. Compute over decoded fields. |
| Commands | Track tool `T`, load `L`, unload `U`, query `Q`, button `B`, reset `X`, version `S`, FINDA `P` and extruder filament sensor `f`. Recognize home/cut/eject and register reads/writes for context. Request `P` is a FINDA query, while response status `P` means processing. |
| Responses | Interpret accepted/rejected separately from processing, error, finished and button status. A query reply may name the operation being queried. Correlate poll, echoed operation identity and observed transaction generation. Deduplicate repeated finish and progress reports. |
| Timing | Prusa's shared firmware docs give 2 s link timeout and a 1 s heartbeat reference. Treat these as initial capture expectations only. Measure startup and reset negotiation, idle cadence, busy polling, gaps within frames, response turnaround, retry backoff and intentional silence on the installed versions. Set separate partial-frame, expected-response, link-age and operation-progress limits with measured margin. Quiet startup or a disabled MMU is unknown. Mark communication degraded when expected replies go missing. |

[Prusa shared protocol timing reference](https://prusa3d.github.io/Prusa-Firmware-Doc/Prusa-Firmware/namespaceMMU2.html)
[CRC helper reference](https://prusa3d.github.io/Prusa-Firmware-Doc/Prusa-Firmware-MMU/classmodules_1_1crc_1_1CRC8.html)
[Marlin MMU3 baud reference](https://github.com/MarlinFirmware/Configurations/blob/import-2.1.x/config/default/Configuration_adv.h)

#### Module boundaries and public interfaces

| Proposed module | Interface and ownership |
| --- | --- |
| Receive HAL | `mmu_rx_init()` and `mmu_rx_read(direction, out, limit)`. Own peripheral setup, fixed-size queues and error counters. Interrupts drain bounded FIFO batches and capture timestamps and line errors. No TX interface. |
| Protocol decoder | `mmu_decode_byte(direction, byte, timestamp, out_frame)`. Own independent parser state per direction. Validate framing, command-specific field widths and CRC before returning a typed frame. Discard malformed or overlong input to a verified frame boundary. |
| MMU monitor | `mmu_monitor_service(now, budget)` and `mmu_monitor_snapshot(out)`. Merge queues in capture order with a bounded budget. Own request correlation, deadlines, session and operation generations, and recent protocol evidence. Publish a versioned read-only snapshot and bounded transition events. |
| Feeder integration | Each existing feedback channel consumes the latest snapshot in its foreground service. It maps an MMU physical slot to a local feeder and checks snapshot confidence and age before using an advisory. The existing Hall loop owns rate, direction and actuator authorization. |

The snapshot includes link and operation status, event timestamp, confidence,
old/unloading slot, requested slot, loaded slot (unknown, confirmed empty or
inferred slot 0–4), direction intent (feed, retract, neutral or unknown), raw
progress/error, retry context and last completion. Retain last-known history
for diagnostics after invalidating current evidence. Use monotonic timestamps
and wrap-safe deadlines. If order between simultaneous queue entries cannot be
established, defer or drop the association without inventing a transaction.
Size queues from worst-case line rate and measured foreground latency. Give STEP
edge servicing and driver UART timing priority over capture and parsing.

#### Operation transitions and evidence

| Current state | Validated event | Next state and slot handling |
| --- | --- | --- |
| Unknown / synchronizing | Version/heartbeat or coherent bidirectional idle status | Link online. Enter idle only with supported idle evidence. Slot remains unknown until contextual evidence establishes it. |
| Idle / completed | New `T`, `L` or `U` request | Pending. Record command and requested slot when present. Snapshot prior loaded slot for unload association. |
| Pending | Matching acceptance or unambiguously associated progress | Active. Keep the previous loaded slot until verified unload evidence. Move into unloading, loading or direction unknown according to progress. |
| Pending | Matching rejection | Report rejection. Clear pending intent. Preserve prior slot only when prior evidence remains valid and no movement was observed. |
| Active tool change or unload | Confirmed unloading progress | Retract intent for the previous slot if known. Once movement can have displaced filament, mark loaded state transitional or unknown until the clear-path checkpoint. |
| Active tool change or load | Confirmed feeding progress for the requested slot | Feed intent for the target. Close out any old-slot advisory. If an unload phase was missed, do not reconstruct it from the target alone. |
| Active | Matched successful terminal result | Publish completion once. For a completed unload set empty only when the release semantics establish the monitored path is clear. For a successful tool load promote the requested slot only when terminal and sensor evidence support it. A load-to-MMU operation may only stage filament. |
| Active | Error, wait-for-user or recovery progress | Error / recovery. Retain raw code and context, revoke advisory and require correlated new progress before reinstating it. A button action is a retry candidate until movement progress confirms it. |
| Any | CRC error, framing fault, capture overflow, missing replies, reset or fresh startup handshake | Drop damaged frames. Revoke affected intent if correlation is lost. On overflow or reset invalidate the session and discard pending state. On timeout publish degraded or lost link. Resume from fresh evidence. |
| Sync or recovery | Orphan terminal reply, unsupported code, unknown direction or contradictory evidence | Preserve diagnostic evidence, keep affected slot/intent unknown and do not replay a completion or advisory. |

Use unloading-to-FINDA/pulley and feeding-to-FINDA/extruder progress as direction
evidence only in validated operation contexts. Selector and idler transitions
alone do not establish filament direction. FINDA senses filament at the MMU
and FSensor refers to the printer filament sensor. Passive register replies, if
already present on the wire, can corroborate evidence. Selector register
0x1b reports selector position and uses 5 for park. That position and sensor
bits alone cannot identify a loaded path. Build versioned progress/error maps
from the firmware enums, using the register article for reference because
some decimal and hex entries in its progress table disagree.
[Prusa progress reference](https://prusa3d.github.io/Prusa-Firmware-Doc/Prusa-Firmware-MMU/progress__codes_8h.html)
[Prusa MMU3 register and status reference](https://help.prusa3d.com/article/registers-mmu-mmu3_511780)

## 4. Five-channel integration and fail-safe behaviour

Verify physical MMU slots 0–4 against feeder indices 0–4 and SKR sockets
X/Y/Z/E0/E1. Display labels may be 1–5. Start with logging only. Later, allow
only bounded, explicitly enabled advisory policy for a fresh, correlated
phase on its mapped channel, with fresh local Hall demand. A tool-change unload
hint belongs to the old spool. A load hint belongs to the requested spool.
Use any approved advisory to constrain existing motion rather than to create
an independent motion request. Hall tension/compression is local demand
evidence. Actual displacement, speed and filament slip require direct
measurement where those facts matter. An idle MMU can coincide with the
Nextruder drawing filament during printing, so keep normal local feedback
available during idle, unknown, communication failure and observation-only mode.
Stall protection, travel limits, sensor freshness and emergency stop always
override an advisory. Communication loss revokes MMU-derived behaviour
without overriding a local stop or auto-rearming a locked-out feeder.

Expose rate-limited transition logs and counters through USB CDC, with a compact
LCD status if useful. Include direction, timestamp, session, operation,
requested/loaded slot with confidence, raw progress/error and timeout reason.
For stalls record socket, signed applied rate, load, sample age, trip reason,
probe count and recovery outcome. Count CRC, malformed frame, UART overrun,
capture queue and diagnostic log drops separately. Keep logging asynchronous,
bounded and lower priority than motion and receive servicing.

## Implementation order and acceptance

| Milestone | Acceptance |
| --- | --- |
| LCD Stall Detect diagnostic (complete) | Existing bench diagnostic with live load readout and separate feed and retract thresholds. Completion confirmed by the project owner. |
| Characterize local stall protection | Record fitted drivers, setup, current, safe ENABLE levels and the usable load window for both directions on every channel. Verify stall reaction time and maximum extra pulses with a controlled obstruction. Verify normal operation on full and light spools. |
| Implement stall guard | Host tests cover independent trips, stale and wrong-generation samples, reverse/settling, no clearance from standstill data, valid recovery, persistent stall, exhausted retries, driver read failure and local stop during probing. Bench-test one motor at a time, then all five, with no unintended peer stops or starts. |
| Confirm hooks and capture baseline | Pin supported OctoPrint and printer firmware versions. Record slot origin, lifecycle, phase and error evidence. Document support gaps for LCD and printer-storage operation. |
| Implement plugin monitor and status | Replay captured and simulated transcripts. Confirm outgoing and incoming G-code reach OctoPrint unmodified and no monitor work stalls the printer serial path. |
| Implement versioned SKR link | Pass shared wire fixtures, two-port identity checks, heartbeat, reconnect and resynchronisation tests. Prove that malformed or stale traffic cannot produce a fresh advisory. |
| Verify integration | Start with logging against the printer display and sensor observations. Exercise printing with the MMU idle, missing monitor traffic and ambiguous slot evidence. Check five simultaneous feeder streams with RX worst-case bursts, LCD, USB, SD, ADC and driver UART activity. Compare measured STEP width, period jitter, deadline latency, RX loss and stall response with the baseline and bench-approved budgets. Require no missed STEP deadlines or receive overruns within that validated envelope. |
| Complete release checks | Confirm boot, watchdog, fault and local-stop behaviour with motor enables and unused loads safe. Keep the documented Windows/Linux build and verify `make clean all` produces `build/mmu_feeder/btt_skr_1_4_turbo/firmware.bin`. Update README usage and record bench results and remaining unsupported situations. |

Primary open assumptions include installed MK4S message coverage, physical
slot evidence and tool remapping, print-event coverage for LCD/storage jobs,
SKR USB identity and CDC reopen behaviour, and measured advisory and
stall/recovery budgets. Keep advisories disabled until their evidence and timing
checks pass. A healthy serial session can still leave the loaded slot unknown.
