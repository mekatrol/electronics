"""Run the MMU feeder's native USB host tools from a single entry point.

The read-only status probe checks the current experiment protocol before
the host starts logging. Timing commands are an explicit bench mode. Keep the VS Code launch pointed at this
file as the protocol and experiment workflow evolve.
"""

import argparse
import csv
from dataclasses import dataclass
from datetime import datetime, timezone
import math
import os
from pathlib import Path
import re
import random
import sys
import time

BAUD_RATE = 115200  # CDC line-coding metadata in bits per second.
TIMEOUT_SECONDS = 2.0  # Upper bound for the read-only status probe.
PROBE_BYTES = 64  # Max device record size, including its newline.
STATUS_QUERY = b"C1 00000000 00000000 00000000 Q 0000\n"  # Read-only timing status.
STATUS_ACK = re.compile(
    rb"A1 00000000 00000000 0 [0-9a-f]{8} [0-9a-f]{8} [0-9a-f]{4}\n"
)  # A successful version 1 ACK with the probe's session and sequence.



WORD_MASK = 0xFFFFFFFF  # Wrap modulus minus one for firmware ticks and sample IDs.
WORD_SIGN = 0x80000000  # Half the sequence space, used to detect backwards jumps.
RATE_MASK = 0xFFFF  # Version 1 signed 16-bit field.
RATE_SIGN = 0x8000  # Sign bit in the two's-complement field.
RATE_LIMIT = 2000  # Dry-run firmware rate bound in STEP pulses per second.
READ_TIMEOUT = 0.002  # Seconds, a fraction of the shortest 10 ms test period.
WRITE_TIMEOUT = 0.05  # Seconds before treating backpressure as a link failure.
ACK_TIMEOUT = 1.0  # Seconds to classify an unanswered request as missing.
RETRY_SECONDS = 0.25  # Reopen interval after a transport failure.
LINK_TIMEOUT = 2.0  # Seconds without a valid record before attempting recovery.
LINE_LIMIT = 64  # Firmware sends one record per full-speed USB bulk packet.
READ_LIMIT = 256  # Upper bound on USB bytes consumed in one host iteration.
DEFAULT_HZ = 50  # Initial target command cadence in hertz.
DEFAULT_SECONDS = 60.0  # Collect one minute of data including recovery time.
WORD = rb" ([0-9a-f]{8})"  # Session, sequence or wrapping millisecond field.
HALF = rb" ([0-9a-f]{4})"  # Signed raw ADC counts or rate.
FLAG = rb" ([0-9a-f])"  # Validity, state, fault or result.
TELEMETRY = re.compile(b"T1" + WORD * 2 + HALF + FLAG + WORD + FLAG + HALF * 2 + FLAG)
ACK = re.compile(b"A1" + WORD * 2 + FLAG + WORD * 2 + HALF)
MONITOR_QUERY = b"C1 00000000 00000001 00000000 M 0000\n"  # Read-only F1 subscription.
PROPORTIONAL = re.compile(b"F1 ([1-5])" + WORD * 3 + HALF * 6 + FLAG)
PROPORTIONAL_FAULTS = {
    0: "OK",
    1: "waiting",
    2: "ADC error",
    3: "stale",
    4: "board fault",
}  # F1 controller health codes.
NO_SAMPLE_AGE = WORD_MASK  # F1 sentinel before the first successful conversion.
CSV_FIELDS = (
    "utc", "elapsed_s", "event", "session", "command", "operation",
    "sample", "acquired_ms", "counts", "valid", "age_ms", "armed",
    "requested_pps", "applied_pps", "fault", "result", "accepted_ms",
    "backend_ms", "shadow_pps", "latency_ms", "sample_gap",
    "sample_interval_ms", "missed_deadlines", "detail",
)


def check_status(port):
    """Require a successful status ACK from the current timing protocol."""
    # Clear queued telemetry, then send a newline to end any partial command
    # left from an earlier connection.
    port.reset_input_buffer()
    payload = b"\n" + STATUS_QUERY
    if port.write(payload) != len(payload):
        raise OSError("Short write during firmware status probe")

    # The timing firmware may send telemetry before the status ACK. Bound
    # the entire probe by the selected timeout even while data is streaming.
    timeout = port.timeout
    deadline = time.monotonic() + timeout
    try:
        while (remaining := deadline - time.monotonic()) > 0:
            port.timeout = remaining
            reply = port.read_until(size=PROBE_BYTES)
            if STATUS_ACK.fullmatch(reply):
                return
    finally:
        port.timeout = timeout
    raise OSError("Timed out waiting for a status acknowledgment from the current firmware")


@dataclass
class Sample:
    """One Feeder 2 conversion snapshot from the firmware."""

    sequence: int  # Wrapping successful conversion counter.
    acquired_ms: int  # Wrapping firmware tick at result read.
    counts: int  # Signed raw ADS1015 converter counts.
    valid: int  # One if the result is current and the firmware reports no fault.
    age_ms: int  # Firmware age in milliseconds at serialization.
    armed: int  # One while the firmware's dry-run session is armed.
    requested_pps: int  # Signed timing rate in STEP pulses per second.
    applied_pps: int  # Actual pulses per second, always zero in timing firmware.
    fault: int  # Version 1 ADC or board status code.


@dataclass
class Request:
    """Host bookkeeping retained until the corresponding ACK or timeout."""

    operation: str  # Version 1 command opcode.
    sample: Sample | None  # Referenced snapshot, if the command needs one.
    sent: float  # Host monotonic timestamp in seconds just before write.


def signed(value):
    """Decode the sign bit from a version 1 halfword."""
    return value - (RATE_MASK + 1) if value & RATE_SIGN else value


def records(port):
    """Yield complete records, or None after each bounded read pass."""
    # Buffer across USB packets. Once a line exceeds the device maximum,
    # discard its tail through LF, then resume with a new record.
    line = bytearray()
    discard = False
    while True:
        for byte in port.read(min(READ_LIMIT, port.in_waiting or 1)):
            if byte == ord("\n"):
                if not discard:
                    yield bytes(line)
                line.clear()
                discard = False
            elif len(line) == LINE_LIMIT - 1:
                discard = True
            elif not discard:
                line.append(byte)
        yield None


def run_proportional(port, seconds, timeout):
    """Subscribe and display each feeder snapshot as it arrives."""
    # Keep the runtime bounded even if USB is idle. A dedicated sequence
    # distinguishes the subscription result from the preceding status probe.
    port.timeout = min(timeout, READ_TIMEOUT)
    if port.write(MONITOR_QUERY) != len(MONITOR_QUERY):
        raise OSError("Short write during proportional feedback subscription")

    start = time.monotonic()
    # The first snapshot must arrive within the connection timeout. Once
    # streaming, the debugger can keep the monitor open until manually stopped.
    end = start + seconds if seconds is not None else math.inf
    deadline = min(start + timeout, end)
    subscribed = False
    received = False
    for line in records(port):
        # Poll the deadline even when the record iterator has no bytes.
        if time.monotonic() >= deadline:
            break
        if line is None:
            continue

        # On older firmware an ACK can reject the monitor opcode explicitly.
        ack = ACK.fullmatch(line)
        if ack and tuple(int(field, 16) for field in ack.groups()[:2]) == (0, 1):
            if int(ack[3], 16):
                raise OSError("Firmware rejected the proportional feedback subscription")
            if not subscribed:
                subscribed = True
                print("Live feeder feedback | Req and Out in STEP pulses/s", flush=True)
            continue

        # Keep the first three firmware clock/counter fields unsigned and
        # decode counts, error, and both rates as signed wire halfwords.
        match = PROPORTIONAL.fullmatch(line)
        if not subscribed or not match:
            continue
        feeder, sample, tick, age, counts, target, error, gain, request, applied, fault = (
            int(field, 16) for field in match.groups()
        )
        # F1 carries Kp. The local PID build settings supply Ki and Kd, so
        # the host prints only the gain the firmware actually reports.
        # Flush each line so the Debug Console displays feedback as it arrives.
        age_text = "n/a" if age == NO_SAMPLE_AGE else f"{age} ms"
        health = PROPORTIONAL_FAULTS.get(fault, f"fault {fault}")
        print(f"Feeder {feeder} | sample {sample} @ {tick} ms | age {age_text} | {health} | "
              f"ADC {signed(counts)} | SP {signed(target)} | Err {signed(error):+d} | "
              f"Kp {gain / 100:.2f} | Req {signed(request):+d} | Out {signed(applied):+d}",
              flush=True)
        received = True
        deadline = end

    # Surface a missing subscription or an empty run as a transport failure.
    if not received:
        raise OSError("No proportional feedback received")


def percentile(values, fraction):
    """Use the nearest-rank percentile, preserving the firmware's ms units."""
    return sorted(values)[math.ceil(len(values) * fraction) - 1] if values else None


class Experiment:
    """Log transactions and accumulate run statistics across reconnects."""

    def __init__(self, stream, hz, rate, timing):
        # Keep firmware-time measurements separate from host scheduling and
        # wall time. A serial reconnect starts a new sequence domain.
        self.started = time.monotonic()
        self.csv = csv.DictWriter(stream, fieldnames=CSV_FIELDS)
        self.csv.writeheader()
        self.timing = timing
        self.period = 1.0 / hz
        self.rate = rate
        self.latencies = []
        self.intervals = []
        self.fresh = self.dropped = self.missing = self.rejected = self.missed = 0
        self.missing_rate = 0
        self.status_changes = 0

    def log(self, event, **fields):
        """Write one sparse CSV event with host wall and monotonic time."""
        self.csv.writerow(
            dict(utc=datetime.now(timezone.utc).isoformat(),
                 elapsed_s=f"{time.monotonic() - self.started:.6f}",
                 event=event, **fields)
        )

    def connected(self, port, end):
        """Run one USB session until its time budget ends or the link fails."""
        # Use a new nonzero identity on each open. Correlation survives
        # retransmitted device records and old ACKs buffered by the host.
        session = random.randrange(1, WORD_MASK + 1)
        sequence = 0
        sample = None
        previous_status = None
        last_sent = None
        armed = False
        pending = {}
        next_slot = last_record = time.monotonic()
        shutdown_deadline = None

        def send(operation, reference=None, rate=0):
            # Store before writing so an interrupted write still appears in
            # the CSV as an unacknowledged attempt when the link closes.
            nonlocal sequence
            sequence += 1
            sample_id = reference.sequence if reference else 0
            payload = (f"C1 {session:08x} {sequence:08x} {sample_id:08x} "
                       f"{operation} {rate & RATE_MASK:04x}\n").encode("ascii")
            pending[sequence] = Request(operation, reference, time.monotonic())
            self.log("send", session=session, command=sequence, operation=operation,
                     sample=sample_id, requested_pps=rate)
            if port.write(payload) != len(payload):
                raise OSError("Short serial write")

        def missing(command, detail):
            # Keep per-command losses separate from elapsed control slots
            # when no new valid reading was available to command at all.
            request = pending.pop(command)
            self.missing += 1
            self.missing_rate += request.operation == "R"
            self.log("missing_ack", session=session, command=command,
                     operation=request.operation, detail=detail)

        self.log("connect", session=session, detail=port.port)
        try:
            # Synchronize after opening and request a status record. Streaming
            # then reports new conversions and health changes automatically.
            port.reset_input_buffer()
            send("Q")
            for record in records(port):
                now = time.monotonic()
                if record is not None:
                    telemetry = TELEMETRY.fullmatch(record)
                    ack = ACK.fullmatch(record)
                    if telemetry:
                        fields = [int(value, 16) for value in telemetry.groups()]
                        for index in (2, 6, 7):
                            fields[index] = signed(fields[index])
                        current = Sample(*fields)
                        gap = interval = None
                        # A conversion owns one sample row. Age alone does
                        # not justify another row, but state changes do.
                        measured = current.age_ms != WORD_MASK
                        fresh = measured and (sample is None or current.sequence != sample.sequence)
                        status = (current.valid, current.fault, current.armed,
                                  current.requested_pps, current.applied_pps)
                        changed = status != previous_status
                        if fresh:
                            self.fresh += 1
                            if sample is not None:
                                delta = (current.sequence - sample.sequence) & WORD_MASK
                                if delta >= WORD_SIGN:
                                    raise OSError("Firmware sample sequence restarted")
                                gap = delta - 1
                                interval = (current.acquired_ms - sample.acquired_ms) & WORD_MASK
                                self.dropped += gap
                                self.intervals.append(interval)
                        if measured:
                            sample = current
                        if changed:
                            self.status_changes += 1
                        if fresh or changed:
                            self.log("sample" if fresh else "status", session=session,
                                     sample=current.sequence if measured else None,
                                     acquired_ms=current.acquired_ms if measured else None,
                                     counts=current.counts if measured else None,
                                     valid=current.valid, age_ms=current.age_ms if measured else None,
                                     armed=current.armed, requested_pps=current.requested_pps,
                                     applied_pps=current.applied_pps, fault=current.fault,
                                     sample_gap=gap, sample_interval_ms=interval)
                        previous_status = status
                        last_record = now
                    elif ack:
                        owner, command, result, received, applied, shadow = (
                            int(value, 16) for value in ack.groups()
                        )
                        last_record = now
                        request = pending.pop(command, None) if owner == session else None
                        if request is None:
                            self.log("unmatched_ack", session=owner, command=command, result=result)
                            continue

                        # The latency is a subtraction on the SKR tick alone.
                        # Failed rate commands count as missed applications.
                        latency = None
                        if request.operation == "R" and result == 0:
                            latency = (applied - request.sample.acquired_ms) & WORD_MASK
                            self.latencies.append(latency)
                        if result != 0:
                            self.rejected += 1
                            self.missing_rate += request.operation == "R"
                        if request.operation == "A" and result == 0:
                            armed = True
                        self.log("ack", session=session, command=command, operation=request.operation,
                                 sample=request.sample.sequence if request.sample else None,
                                 result=result, accepted_ms=received, backend_ms=applied,
                                 shadow_pps=signed(shadow), latency_ms=latency)
                        if request.operation == "D":
                            armed = False
                        if result == 1:
                            raise OSError("Firmware session lost or already owned")
                    else:
                        self.log("invalid_record", detail=repr(record))
                    continue

                # Use the end of each bounded read pass to expire pending
                # commands and maintain a fixed host cadence without catch-up bursts.
                if now >= end:
                    # Stop issuing rate requests and drain outstanding ACKs.
                    # A normal close sends disarm if the dry-run session armed.
                    if shutdown_deadline is None:
                        shutdown_deadline = now + ACK_TIMEOUT
                        if armed:
                            send("D")
                    if not pending or now >= shutdown_deadline:
                        break
                    continue
                if now - last_record >= LINK_TIMEOUT:
                    raise OSError("No timing records received")
                for command, request in list(pending.items()):
                    if now - request.sent >= ACK_TIMEOUT:
                        missing(command, "timeout")
                        if request.operation == "A":
                            raise OSError("Arm acknowledgment timed out")
                # Passive diagnostics never arm or issue STEP-rate requests.
                if not self.timing or now < next_slot:
                    continue
                slots = 1 + int((now - next_slot) / self.period)
                next_slot += slots * self.period
                if sample is not None and sample.valid and sample.sequence != last_sent:
                    if armed:
                        send("R", sample, self.rate)
                        slots -= 1
                        last_sent = sample.sequence
                    elif not any(request.operation == "A" for request in pending.values()):
                        send("A", sample)
                        last_sent = sample.sequence
                # Count empty slots without writing another row for every
                # tick when the ADC has no new conversion.
                self.missed += slots

        finally:
            # Requests left pending are observable even on a cable pull.
            for command in list(pending):
                missing(command, "session ended")
            self.log("close", session=session)

    def report(self):
        """Print distribution, loss and deadline counts for the full run."""
        print(f"Fresh samples {self.fresh}, sequence gaps {self.dropped}, "
              f"status changes {self.status_changes}, missing ACKs {self.missing}, "
              f"rejected commands {self.rejected}")
        distributions = [("Observed acquisition intervals", self.intervals)]
        if self.timing:
            deadline_ms = 1000 * self.period
            late = sum(value > deadline_ms for value in self.latencies)
            self.log("timing_summary", missed_deadlines=self.missed)
            print(f"Missed host slots {self.missed}, rate applications over "
                  f"{deadline_ms:g} ms {late}, rejected or unacknowledged rates {self.missing_rate}")
            distributions.append(("Sample-to-backend latency", self.latencies))
        for label, values in distributions:
            if values:
                ordered = sorted(values)
                middle = len(ordered) // 2
                median = (ordered[(len(ordered) - 1) // 2] + ordered[middle]) / 2
                print(f"{label} (ms), n={len(values)}, median={median:g}, "
                      f"p95={percentile(ordered, 0.95)}, p99={percentile(ordered, 0.99)}, "
                      f"max={ordered[-1]}")
            else:
                print(f"{label}: no measurements")


def run_diagnostics(port_name, csv_path, hz, rate, seconds, serial, timing):
    """Log diagnostic telemetry and retry a disconnected port within the run."""
    # Use a fresh timestamped output for the editor launch. A caller can
    # supply a specific path for bench comparisons or automated runs.
    if csv_path is None:
        directory = Path("build")
        directory.mkdir(exist_ok=True)
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S-%f")
        mode = "timing" if timing else "diagnostics"
        csv_path = directory / f"feeder-{mode}-{stamp}.csv"
    with open(csv_path, "x", newline="", encoding="utf-8", buffering=1) as stream:
        print(f"Diagnostic log: {csv_path}", flush=True)
        experiment = Experiment(stream, hz, rate, timing)
        end = experiment.started + seconds
        try:
            while time.monotonic() < end:
                try:
                    with serial.Serial(port_name, BAUD_RATE, timeout=READ_TIMEOUT,
                                       write_timeout=WRITE_TIMEOUT) as port:
                        experiment.connected(port, end)
                except OSError as error:
                    experiment.log("link_error", detail=str(error))
                    print(error, file=sys.stderr)
                    time.sleep(max(0, min(RETRY_SECONDS, end - time.monotonic())))
        except KeyboardInterrupt:
            experiment.log("interrupted")
        experiment.report()
        if not experiment.status_changes:
            print(f"FAIL {port_name}: no telemetry received. See link events in {csv_path}.",
                  file=sys.stderr)
            return 1
        if timing and not experiment.latencies:
            print(f"FAIL {port_name}: no rate command was acknowledged successfully. "
                  f"See sample, ACK and link events in {csv_path}.", file=sys.stderr)
            return 1
        return 0


def main():
    """List ports, verify connectivity or log the current firmware diagnostics."""
    # Require explicit port selection to avoid sending probes to unrelated
    # serial devices. Listing is useful even when the board fails enumeration.
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--list", action="store_true", help="list serial ports")
    target.add_argument("--port", help="feeder port, e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--timeout", type=float, default=TIMEOUT_SECONDS,
                        help="per-read and per-write timeout in seconds")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--status", action="store_true",
                        help="check the current firmware without running the timing experiment")
    mode.add_argument("--timing", action="store_true",
                        help="explicitly run the motor-disabled rate timing test")
    mode.add_argument("--proportional", action="store_true",
                      help="show live controller feedback for all five feeders until stopped")
    parser.add_argument("--csv", help="new CSV path for Feeder 2 diagnostics or timing")
    parser.add_argument("--hz", type=int, choices=(50, 100), default=DEFAULT_HZ)
    parser.add_argument("--seconds", type=float,
                        help="run duration (diagnostics default to 60 seconds)")
    parser.add_argument("--rate", type=int, default=0, help="dry-run signed STEP pulses/s")
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be positive and finite")

    if ((args.seconds is not None and (not math.isfinite(args.seconds) or args.seconds <= 0))
            or abs(args.rate) > RATE_LIMIT):
        parser.error("Use positive finite seconds and a rate from -2000 to 2000")

    if args.proportional and args.csv:
        parser.error("--csv is for Feeder 2 diagnostics or timing")

    if args.rate and not args.timing:
        parser.error("--rate requires --timing")

    # Defer the dependency import so --help also works before installation.
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print("Install pySerial with python -m pip install pyserial", file=sys.stderr)
        return 1

    # Display the port name and USB identity when the OS supplies one.
    if args.list:
        ports = sorted(list_ports.comports())
        for port in ports:
            print(f"{port.device}\t{port.description}\t{port.hwid}")
        if not ports:
            print("No serial ports found.")
        return 0

    # The VS Code prompt preserves pasted whitespace. Trim the edges so a
    # leading space cannot become part of the serial device name.
    port_name = args.port.strip()
    if not port_name:
        print("FAIL: Enter a serial port name, or run with --list.", file=sys.stderr)
        return 1

    # Distinguish a missing or inaccessible device from a board that opens
    # successfully but fails the current protocol status check.
    try:
        port = serial.Serial(port_name, BAUD_RATE, timeout=args.timeout,
                             write_timeout=args.timeout)
    except OSError as error:
        print(f"FAIL {port_name}: {error}", file=sys.stderr)
        print("Run this script with --list to find the enumerated port.", file=sys.stderr)
        return 1

    # Release the probe port before the timing workflow opens it. A
    # protocol mismatch exits here without issuing control commands.
    try:
        with port:
            check_status(port)
            if args.proportional:
                run_proportional(port, args.seconds, args.timeout)
                return 0
        print(f"PASS {port_name}: timing firmware acknowledged the USB status query")
        if args.status:
            return 0
        return run_diagnostics(port_name, args.csv, args.hz, args.rate,
                               args.seconds or DEFAULT_SECONDS, serial, args.timing)
    except KeyboardInterrupt:
        # Closing the port exits the subscription when a terminal user presses Ctrl+C.
        return 0
    except OSError as error:
        print(f"FAIL {port_name}: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    # The VS Code launch reports expected USB failures in the Debug Console.
    # Returning normally there keeps debugpy from pausing on SystemExit.
    # Direct CLI calls still expose the status to shells and automation.
    result = main()
    if os.environ.get("MMU_FEEDER_VSCODE") != "1" and sys.gettrace() is None:
        sys.exit(result)
