"""Exercise the feeder's native USB serial byte stream from Windows or Linux.

Keep the serial exchange callable so future controller experiments can reuse
the port setup and bounded I/O without going through the command-line parser.
"""

import argparse
import math
import os
import sys
import time

# USB full-speed bulk packets carry up to 64 bytes. Exercise both sides of
# that boundary and a longer stream that crosses several USB packets.
ECHO_SIZES = (1, 63, 64, 65, 256, 1024)
BAUD_RATE = 115200  # CDC line-coding metadata in bits per second.
TIMEOUT_SECONDS = 2.0  # Upper bound for each read or write.
DEFAULT_ROUNDS = 3  # Repeat with fresh data to detect stale replies.


def exchange(port, payload):
    """Write one byte sequence and return the same number of received bytes."""
    # The caller sets finite serial timeouts. Check for short transfers
    # explicitly so a timeout tells the caller which direction failed.
    count = port.write(payload)
    if count != len(payload):
        raise OSError(f"Short write ({count}/{len(payload)} bytes)")

    reply = port.read(len(payload))
    if len(reply) != len(payload):
        raise OSError(f"Read timed out ({len(reply)}/{len(payload)} bytes)")
    return reply


def check_echo(port, rounds):
    """Verify byte-for-byte integrity and return the number of echoed bytes."""
    # Clear bytes left by an earlier terminal session before starting probes.
    port.reset_input_buffer()
    total = 0
    for round_number in range(1, rounds + 1):
        for size in ECHO_SIZES:
            # Vary the byte content on every exchange to detect a previous
            # reply being returned as if it were the current one.
            payload = os.urandom(size)
            try:
                reply = exchange(port, payload)
            except OSError as error:
                raise OSError(
                    f"Round {round_number}, {size}-byte probe: {error}"
                ) from error
            if reply != payload:
                raise OSError(
                    f"Round {round_number}, {size}-byte probe: echo differs"
                )
            total += size
    return total


def main():
    """List serial devices or verify a selected feeder port."""
    # Require explicit port selection to avoid sending probes to unrelated
    # serial devices. Listing is useful even when the board fails enumeration.
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--list", action="store_true", help="list serial ports")
    target.add_argument("--port", help="feeder port, e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--rounds", type=int, default=DEFAULT_ROUNDS)
    parser.add_argument("--timeout", type=float, default=TIMEOUT_SECONDS,
                        help="per-read and per-write timeout in seconds")
    args = parser.parse_args()
    if args.rounds < 1 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--rounds and --timeout must be positive and finite")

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

    # Close the port on success or failure so reconnects and repeated debug
    # sessions can reopen it. The elapsed time is for the whole echo suite.
    try:
        with serial.Serial(args.port, BAUD_RATE, timeout=args.timeout,
                           write_timeout=args.timeout) as port:
            started = time.monotonic()
            total = check_echo(port, args.rounds)
            elapsed = time.monotonic() - started
    except OSError as error:
        print(f"FAIL {args.port}: {error}", file=sys.stderr)
        return 1
    print(f"PASS {args.port}: echoed {total} bytes in {elapsed:.3f} s")
    return 0


if __name__ == "__main__":
    # Return a process status suitable for VS Code or automated bench runs.
    sys.exit(main())
