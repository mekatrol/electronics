"""Control feeder selection and settings over the SKR native USB serial port."""

import argparse
import json
import math
import os
import random
import re
import sys
import time
from pathlib import Path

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
CONTROL_HELP = ("Commands: status, reset, on 1–5, off 1–5, version, "
                "config, config read FILE, config write FILE, help, quit")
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


# K1 requests and L1 replies share the control sequence space. The image
# matches the structured FEEDER.CFG bytes stored by feeder_settings.c.
CONFIG_PREFIX = "K1"
CONFIG_ACK = re.compile(b"L1" + WORD + FLAG + rb"(?: (.+))?")
CONFIG_CHUNK = re.compile(rb"([0-9a-f]{2}) ([0-9a-f]+)")
CONFIG_RELEASE = re.compile(rb"[0-9]+\.[0-9]+\.[0-9]+")
CONFIG_LEGACY_HEADER = b"MMU\x0d"  # Version 13 stores only current in each motor byte.
CONFIG_HEADER = b"MMU\x0e"  # Version 14 adds the drive flag without growing the image.
DRIVE_REVERSED_BIT = 1 << 7  # High bit of the motor current byte in version 14.
DRIVE_CURRENT_MASK = DRIVE_REVERSED_BIT - 1  # Low bits hold the encoded current.
DRIVE_FIELD = "drive_reversed"  # JSON uses a separate 0/1 integer for motor direction.
CURRENT_FIELD = "current_32nds"  # JSON current, expressed in units of 1/32.
CONFIG_BYTES = 83  # Length through CRC, excluding SD sector padding.
CONFIG_CHUNK_BYTES = 20  # Maximum settings bytes carried by one L1 record.
CRC_POLYNOMIAL = 0x07  # Low terms of x^8 + x^2 + x + 1.
BYTE_BITS = 8  # Bits per on-wire settings byte.
BYTE_MASK = (1 << BYTE_BITS) - 1
ADC_BIAS = 2048  # ADC counts use unsigned little-endian values biased by 2048.
CONFIG_VERSION_OP = "V"  # Request the firmware release.
CONFIG_READ_OP = "R"  # Capture a complete settings snapshot.
CONFIG_WRITE_OP = "W"  # Apply all encoded fields in one transaction.
CONFIG_HEX_DIGITS_PER_BYTE = 2  # Each settings byte occupies two ASCII digits.
# Settings offsets and strides match feeder_settings.c. Each channel
# field is listed as (base offset, stride in bytes), least significant first.
PANEL_FIELDS = (
    ("backlight", (19,)),  # Color enum after all filament records.
    ("brightness_percent", (35,)),  # Percent following the motor idle timeouts.
    ("status_seconds", (36,)),  # Whole seconds of LCD status display.
)
CHANNEL_FIELDS = (
    ("presence", ((4, 3),), 0),  # First byte of each filament record.
    ("material", ((5, 3),), 0),  # Second byte of each filament record.
    ("color", ((6, 3),), 0),  # Third byte of each filament record.
    (CURRENT_FIELD, ((20, 2),), 0),  # Current and direction share the first motor byte.
    ("jog_100_pulses", ((21, 2), (37, 1)), 0),  # Split low and high jog bytes.
    ("idle_seconds", ((30, 1),), 0),  # One timeout byte per motor.
    ("feed_rate_100_pps", ((42, 1),), 0),  # One rate byte per motor.
    ("sensor_low", ((47, 7), (48, 7)), ADC_BIAS),  # First 16-bit ADC code.
    ("sensor_midpoint", ((49, 7), (50, 7)), ADC_BIAS),  # Second 16-bit ADC code.
    ("sensor_high", ((51, 7), (52, 7)), ADC_BIAS),  # Third 16-bit ADC code.
    ("sensor_reversed", ((53, 7),), 0),  # Direction flag after the ADC codes.
)
CONFIG_RESULTS = {
    4: "Invalid configuration command or image",
    7: "Configuration busy. For writes, return the LCD to Home and stop all feeders",
}


class ConfigError(ValueError):
    """Report a rejected command, malformed reply or invalid settings file."""


def config_crc(data):
    """Compute the CRC-8 used by the SD record over the supplied bytes."""
    # Fold each byte into the high end before advancing the polynomial.
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(BYTE_BITS):
            outgoing = crc & (1 << (BYTE_BITS - 1))
            crc = ((crc << 1) & BYTE_MASK) ^ (CRC_POLYNOMIAL if outgoing else 0)
    return crc


def config_fields():
    """Yield field names, byte offsets in little-endian order, and storage bias."""
    # Expand the shared panel offsets and each channel's strided fields
    # into the absolute offsets used by both encoding and decoding.
    for name, offsets in PANEL_FIELDS:
        yield ("panel", name), offsets, 0
    for index, feeder in enumerate(CONTROL_FEEDERS):
        for name, locations, bias in CHANNEL_FIELDS:
            yield (feeder, name), tuple(base + index * stride for base, stride in locations), bias


def decode_config(image):
    """Convert a validated settings image to editable JSON-compatible values."""
    # Versions 13 and 14 have identical framing. Only version 14 assigns
    # a direction flag to the motor byte.
    has_drive_direction = image.startswith(CONFIG_HEADER)
    if (len(image) != CONFIG_BYTES or not image.startswith((CONFIG_HEADER, CONFIG_LEGACY_HEADER))
            or config_crc(image[:-1]) != image[-1]):
        raise ConfigError("Unexpected configuration image format or CRC")
    settings = {}
    for (group, name), offsets, bias in config_fields():
        # Extract even split fields in least-significant-byte order.
        value = int.from_bytes(bytes(image[offset] for offset in offsets), "little")
        fields = settings.setdefault(group, {})
        # Expose motor polarity separately from the current limit. Legacy
        # images retain the original direction and their full current byte.
        if name == CURRENT_FIELD:
            fields[DRIVE_FIELD] = int(has_drive_direction and bool(value & DRIVE_REVERSED_BIT))
            if has_drive_direction:
                value &= DRIVE_CURRENT_MASK
        fields[name] = value - bias
    return settings


def encode_config(settings):
    """Encode all fields and CRC before sending a single settings transaction."""
    # Reject missing, extra, or mistyped fields locally. Firmware checks the
    # allowed domain of each value before changing the live controller.
    image = bytearray(CONFIG_BYTES)
    image[:len(CONFIG_HEADER)] = CONFIG_HEADER
    expected = {}
    for (group, name), offsets, bias in config_fields():
        expected.setdefault(group, set()).add(name)
        try:
            value = settings[group][name]
            if type(value) is not int:
                raise TypeError
            # Old JSON exports omit drive polarity. Default them to the
            # original mapping and reserve the high bit for an explicit 0/1.
            if name == CURRENT_FIELD:
                feeder_settings = settings[group]
                if DRIVE_FIELD in feeder_settings:
                    expected[group].add(DRIVE_FIELD)
                drive = feeder_settings.get(DRIVE_FIELD, 0)
                if type(drive) is not int or not 0 <= drive <= 1:
                    raise ConfigError(f"Invalid integer field {group}.{DRIVE_FIELD}")
                if not 0 <= value <= DRIVE_CURRENT_MASK:
                    raise OverflowError
                value |= drive * DRIVE_REVERSED_BIT
            encoded = (value + bias).to_bytes(len(offsets), "little")
        except (KeyError, TypeError, OverflowError) as error:
            raise ConfigError(f"Missing or invalid integer field {group}.{name}") from error
        for offset, byte in zip(offsets, encoded):
            image[offset] = byte
    if set(settings) != set(expected) or any(set(settings[group]) != fields
                                             for group, fields in expected.items()):
        raise ConfigError("Unexpected configuration fields")
    image[-1] = config_crc(image[:-1])
    return image


class FeederClient:
    """Own the framing and correlation state for one open serial connection."""

    def __init__(self, port):
        # Keep one parser across operations because USB packets and lines
        # have independent boundaries. Synchronize before sending requests.
        self.port = port
        self.stream = records(port)
        self.sequence = random.getrandbits(WORD_MASK.bit_length())
        port.reset_input_buffer()
        if port.write(SYNC_LINE) != len(SYNC_LINE):
            raise OSError("Short write while synchronizing the serial stream")

    def _exchange(self, prefix, command, pattern, replies=1):
        # Use a fresh ID and never retry automatically after an unknown
        # write outcome. One deadline applies to the entire reply sequence.
        self.sequence = (self.sequence + 1) & WORD_MASK
        request = f"{prefix} {self.sequence:08x} {command}\n".encode("ascii")
        if self.port.write(request) != len(request):
            raise OSError("Short write. The command outcome could not be confirmed")
        timeout = self.port.timeout
        deadline = time.monotonic() + timeout
        matched = []
        try:
            while (remaining := deadline - time.monotonic()) > 0:
                self.port.timeout = remaining
                record = next(self.stream)
                match = pattern.fullmatch(record) if record is not None else None
                if match and int(match[1], 16) == self.sequence:
                    # Configuration errors terminate the exchange immediately,
                    # even if a successful command would span several records.
                    if prefix == CONFIG_PREFIX and (result := int(match[2], 16)):
                        raise ConfigError(CONFIG_RESULTS.get(result, f"Result {result}"))
                    matched.append(match)
                    if len(matched) == replies:
                        return matched
        finally:
            self.port.timeout = timeout
        raise OSError("No complete reply. The command outcome could not be confirmed")

    def selection(self, command, feeder=CONTROL_GLOBAL):
        """Return the existing selection result digit and feeder mask."""
        match, = self._exchange(CONTROL_PREFIX, f"{CONTROL_OPERATIONS[command]} {feeder}",
                                CONTROL_ACK)
        return int(match[2], 16), int(match[3], 16)

    def read_version(self):
        """Return the firmware release string."""
        match, = self._exchange(CONFIG_PREFIX, CONFIG_VERSION_OP, CONFIG_ACK)
        # A write-style acknowledgment has no valid version payload.
        if not CONFIG_RELEASE.fullmatch(match[3] or b""):
            raise ConfigError("Malformed firmware version reply")
        return match[3].decode("ascii")

    def read_config(self):
        """Return all committed settings as a JSON-compatible dictionary."""
        count = (CONFIG_BYTES + CONFIG_CHUNK_BYTES - 1) // CONFIG_CHUNK_BYTES
        image = bytearray()
        for reply in self._exchange(CONFIG_PREFIX, CONFIG_READ_OP, CONFIG_ACK, count):
            # Enforce contiguous offsets and the exact size of each chunk.
            chunk = CONFIG_CHUNK.fullmatch(reply[3] or b"")
            expected = min(CONFIG_CHUNK_BYTES, CONFIG_BYTES - len(image))
            if (not chunk or int(chunk[1], 16) != len(image)
                    or len(chunk[2]) != CONFIG_HEX_DIGITS_PER_BYTE * expected):
                raise ConfigError("Malformed configuration chunk")
            image.extend(bytes.fromhex(chunk[2].decode("ascii")))
        return decode_config(image)

    def write_config(self, settings):
        """Apply all settings and queue an SD save."""
        command = f"{CONFIG_WRITE_OP} {encode_config(settings).hex()}"
        match, = self._exchange(CONFIG_PREFIX, command, CONFIG_ACK)
        # Success confirms the RAM update and queueing of the save.
        if match[3] is not None:
            raise ConfigError("Malformed configuration write acknowledgment")


def run_control(port):
    """Drive the existing local controller through explicit terminal requests."""
    client = FeederClient(port)

    def exchange(command, feeder=CONTROL_GLOBAL):
        # Preserve the selection result and full mask shown by the terminal.
        result, mask = client.selection(command, feeder)
        active = ", ".join(number for bit, number in enumerate(CONTROL_FEEDERS)
                           if mask & (1 << bit))
        target = f"Feeder {feeder}: " if feeder != CONTROL_GLOBAL else ""
        print(f"{target}{CONTROL_RESULTS.get(result, f'Result {result}')}. "
              f"Selected feeders: {active or 'none'}", flush=True)

    # Opening the terminal initially queries selection without changing it.
    exchange("status")
    print(CONTROL_HELP)
    while True:
        # Validate the full line before sending a request so typos cannot
        # turn into valid commands addressed to the wrong feeder.
        try:
            words = input("feeder> ").strip().split(maxsplit=2)
        except EOFError:
            return
        if not words:
            continue
        command, *args = words
        command = command.lower()
        if command == "quit" and not args:
            return
        if command == "help" and not args:
            print(CONTROL_HELP)
        elif command in ("version", "config"):
            # Retain the path's original case and spaces. Handle invalid
            # files or board rejections so the operator can correct them.
            try:
                if command == "version" and not args:
                    print(client.read_version())
                elif command == "config" and not args:
                    print(json.dumps(client.read_config(), indent=2))
                elif command == "config" and len(args) == 2 and args[0].lower() == "read":
                    output = json.dumps(client.read_config(), indent=2)
                    with Path(args[1]).open("x", encoding="utf-8") as file:
                        file.write(output + "\n")
                elif command == "config" and len(args) == 2 and args[0].lower() == "write":
                    settings = json.loads(Path(args[1]).read_text(encoding="utf-8"))
                    client.write_config(settings)
                    print("Configuration applied. SD save queued.")
                else:
                    print(CONTROL_HELP)
            except (OSError, ValueError) as error:
                print(f"FAIL: {error}", file=sys.stderr)
        elif command in ("status", "reset") and not args:
            exchange(command)
        elif (command in ("on", "off") and len(args) == 1
              and len(args[0]) == 1 and args[0] in CONTROL_FEEDERS):
            exchange(command, args[0])
        else:
            print(CONTROL_HELP)


def main():
    """List ports or open the interactive client on the specified SKR port."""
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
