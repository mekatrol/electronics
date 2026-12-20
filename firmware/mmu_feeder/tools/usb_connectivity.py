"""Exercise feeder selection over the SKR's native USB serial port."""

import argparse
import math
import os
import random
import re
import sys
import time

BAUD_RATE = 115200  # USB CDC line coding in bits per second.
TIMEOUT_SECONDS = 2.0  # Bound each write and the full acknowledgment wait.
WORD_MASK = 0xFFFFFFFF  # Maximum u32 value, used to wrap correlation IDs.
LINE_LIMIT = 64  # Maximum firmware record length in bytes, including LF.
READ_LIMIT = 256  # Bound each host read even if diagnostic traffic is queued.
WORD = rb" ([0-9a-f]{8})"  # Echoed u32 command identity.
HALF = rb" ([0-9a-f]{4})"  # U16 feeder selection mask.
FLAG = rb" ([0-9a-f])"  # One-digit command result.
SYNC_LINE = b"\n"  # Terminate a partial input record before the initial query.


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


# U1 requests and V1 acknowledgments use a wrapping u32 correlation ID.
# The reply mask has one bit per feeder, ordered from feeder 1 at bit zero.
CONTROL_ACK = re.compile(b"V1" + WORD + FLAG + HALF)
CONTROL_PREFIX = "U1"  # Feeder selection request kind and version.
CONTROL_OPERATIONS = {
    "status": "Q",
    "reset": "R",
    "on": "N",
    "off": "F",
}  # Exact terminal command names and their firmware opcodes.
CONTROL_GLOBAL = "0"  # Channel field reserved for status and reset.
CONTROL_FEEDERS = "12345"  # LCD feeder numbers, also the wire digits.
CONTROL_HELP = "Commands: status, reset, on 1–5, off 1–5, help, quit"
# V1 result digits match the firmware's command result enum. Earlier
# firmware also used 5 for an unloaded feeder, with no way to distinguish
# that case from a latched fault in the reply.
CONTROL_RESULTS = {
    0: "Accepted",
    4: "Rejected: invalid command",
    5: ("Rejected: board fault latch is set, or an earlier firmware build reported "
        "an unloaded feeder using the same code. Check the feeder's LCD status"),
    6: "Rejected: feeder is not marked loaded. Use Load on the feeder's LCD menu",
}


def run_control(port):
    """Drive the existing local controller through explicit terminal requests."""
    # Keep framing state across commands so unrelated telemetry and partial
    # reads cannot be confused with the reply to the current request.
    stream = records(port)
    sequence = random.getrandbits(WORD_MASK.bit_length())
    timeout = port.timeout

    def exchange(command, feeder=CONTROL_GLOBAL):
        nonlocal sequence
        # Add a fresh correlation ID for each exchange. Never automatically
        # repeat a write whose result is unknown.
        sequence = (sequence + 1) & WORD_MASK
        operation = CONTROL_OPERATIONS[command]
        payload = f"{CONTROL_PREFIX} {sequence:08x} {operation} {feeder}\n".encode("ascii")
        if port.write(payload) != len(payload):
            raise OSError("Short write; the feeder selection could not be confirmed")

        # Skip telemetry and unmatched responses. Cap the entire reply wait
        # even if the device keeps streaming data.
        deadline = time.monotonic() + timeout
        try:
            while (remaining := deadline - time.monotonic()) > 0:
                port.timeout = remaining
                record = next(stream)
                match = CONTROL_ACK.fullmatch(record) if record is not None else None
                if match and int(match[1], 16) == sequence:
                    result, mask = (int(field, 16) for field in match.groups()[1:])
                    active = ", ".join(number for bit, number in enumerate(CONTROL_FEEDERS)
                                       if mask & (1 << bit))
                    # Show the affected feeder and flush before prompting again.
                    target = f"Feeder {feeder}: " if feeder != CONTROL_GLOBAL else ""
                    print(f"{target}{CONTROL_RESULTS.get(result, f'Result {result}')}. "
                          f"Selected feeders: {active or 'none'}", flush=True)
                    return
        finally:
            port.timeout = timeout
        raise OSError("No feeder command acknowledgment; selection could not be confirmed")

    # Confirm control support before prompting. Opening or closing the
    # terminal issues no writes that change the feeder selection.
    port.reset_input_buffer()
    if port.write(SYNC_LINE) != len(SYNC_LINE):
        raise OSError("Short write while synchronizing the serial stream")
    exchange("status")
    print(CONTROL_HELP)
    while True:
        # Validate the full line before sending a request so typos cannot
        # turn into valid commands addressed to the wrong feeder.
        try:
            words = input("feeder> ").lower().split()
        except EOFError:
            return
        if not words:
            continue
        command, *args = words
        if command == "quit" and not args:
            return
        if command == "help" and not args:
            print(CONTROL_HELP)
        elif command in ("status", "reset") and not args:
            exchange(command)
        elif (command in ("on", "off") and len(args) == 1
              and len(args[0]) == 1 and args[0] in CONTROL_FEEDERS):
            exchange(command, args[0])
        else:
            print(CONTROL_HELP)


def main():
    """List ports or open the interactive mock on the specified SKR port."""
    # Require explicit port selection to avoid sending probes to unrelated
    # serial devices. Listing is useful even when the board fails enumeration.
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--list", action="store_true", help="list serial ports")
    target.add_argument("--port", help="feeder port, e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--timeout", type=float, default=TIMEOUT_SECONDS,
                        help="per-read and per-write timeout in seconds")
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be positive and finite")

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

    # Own one serial connection for the entire visit and release it on exit.
    try:
        with serial.Serial(port_name, BAUD_RATE, timeout=args.timeout,
                           write_timeout=args.timeout) as port:
            run_control(port)
        return 0
    except KeyboardInterrupt:
        # Closing the port releases the connection when the terminal user presses Ctrl+C.
        return 0
    except OSError as error:
        print(f"FAIL {port_name}: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    # The VS Code launch reports expected USB failures in the terminal.
    # Returning normally there keeps debugpy from pausing on SystemExit.
    # Direct CLI calls still expose the status to shells and automation.
    result = main()
    if os.environ.get("MMU_FEEDER_VSCODE") != "1" and sys.gettrace() is None:
        sys.exit(result)
