#!/usr/bin/env python3
"""Write the LPC17xx vector-table checksum into a raw firmware image."""

import struct
import sys


def main() -> None:
    # Make passes the raw binary path. Open it for in-place editing so its
    # length and addresses remain the same.
    image_path = sys.argv[1]
    with open(image_path, "r+b") as image:
        # The first 32 bytes are eight unsigned little-endian words. Compute
        # the additive inverse of the first seven so the sum including word
        # eight is zero modulo 2**32.
        vectors = struct.unpack("<8I", image.read(32))
        checksum = (-sum(vectors[:7])) & 0xFFFFFFFF
        # The checksum occupies word eight, starting at byte 28. Overwrite
        # only that word.
        image.seek(28)
        image.write(struct.pack("<I", checksum))


# Run the command-line entry point when this helper is executed directly.
if __name__ == "__main__":
    main()
