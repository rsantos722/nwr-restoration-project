#!/usr/bin/env python3
"""Decode NASCAR Web Racing scrambled text (.rbn, drivers.bin, setups/*_cs.bin).

File layout, little endian:

    u32 word_count; u32 tail_count;
    tail_count encoded bytes;
    word_count * 4 encoded bytes;
    tail_count trailing bytes (duplicate of the first tail, ignored by the
    original loader; accepted here for provenance).

Decoding rotates every 32-bit word left by one bit and every tail byte left
by one bit, then emits the rotated words followed by the rotated tail. This is
the algorithm in eanascrx.dll at 0x10012ddb.
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path


class FormatError(ValueError):
    pass


def decode(data: bytes) -> bytes:
    if len(data) < 8:
        raise FormatError("file is shorter than the 8-byte header")
    word_count, tail_count = struct.unpack_from("<II", data)
    body_offset = 8 + tail_count
    body_end = body_offset + word_count * 4
    if body_end > len(data):
        raise FormatError(
            f"truncated payload: need {body_end} bytes, have {len(data)}")
    trailing = len(data) - body_end
    if trailing not in (0, tail_count):
        raise FormatError(
            f"unexpected {trailing} trailing bytes (header says {tail_count})")

    tail = data[8:body_offset]
    body = data[body_offset:body_end]
    output = bytearray()
    for (word,) in struct.iter_unpack("<I", body):
        word = ((word << 1) | (word >> 31)) & 0xFFFFFFFF
        output += struct.pack("<I", word)
    output += bytes(((byte << 1) | (byte >> 7)) & 0xFF for byte in tail)
    return bytes(output)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path,
                        help="encoded .rbn, drivers.bin or *_cs.bin files")
    parser.add_argument("-o", "--out-dir", type=Path, default=Path("out/decoded"),
                        help="output directory (default: out/decoded)")
    parser.add_argument("--stdout", action="store_true",
                        help="write decoded bytes to stdout (single input only)")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    if args.stdout and len(args.files) != 1:
        print("error: --stdout requires exactly one input", file=sys.stderr)
        return 2
    for path in args.files:
        try:
            decoded = decode(path.read_bytes())
        except (OSError, FormatError) as exc:
            print(f"error: {path}: {exc}", file=sys.stderr)
            return 1
        if args.stdout:
            sys.stdout.buffer.write(decoded)
            continue
        args.out_dir.mkdir(parents=True, exist_ok=True)
        destination = args.out_dir / path.name
        destination.write_bytes(decoded)
        print(f"{path} -> {destination} ({len(decoded)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
