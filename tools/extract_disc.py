#!/usr/bin/env python3
"""Extract NASCAR Web Racing files from the EA.com Classics disc image (.bin/.iso)
or an already-extracted InstallShield cabinet directory.

Requires `unshield` on PATH (`brew install unshield` on macOS).
"""

from __future__ import annotations

import argparse
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

CAB_FILES = ("data1.cab", "data1.hdr", "data2.cab")
NASCAR_GROUPS = ("NASCAR", "Registered NASCAR", "GTShare", "MatchMaker")
SECTOR_DATA_SIZE = 2048

# (sector_size, user_data_offset) candidates for ISO 9660 / CD-ROM images.
SECTOR_LAYOUTS = (
    (2048, 0),    # plain .iso
    (2336, 8),    # raw CD-ROM MODE2/2336 (.bin)
    (2352, 16),   # raw CD-ROM MODE1/2352 (.bin)
    (2352, 24),   # raw CD-ROM MODE2/2352 Form 1 (.bin)
)


def resolve_cue(path: Path) -> Path:
    text = path.read_text(encoding="latin-1")
    m = re.search(r'^\s*FILE\s+"([^"]+)"', text, re.MULTILINE | re.IGNORECASE)
    if not m:
        raise RuntimeError(f"could not find FILE entry in {path}")
    target = path.parent / m.group(1)
    if not target.is_file():
        raise RuntimeError(f"referenced image not found: {target}")
    return target


def detect_layout(f) -> tuple[int, int]:
    for sector_size, data_offset in SECTOR_LAYOUTS:
        f.seek(16 * sector_size + data_offset)
        pvd = f.read(8)
        if len(pvd) == 8 and pvd[0] == 1 and pvd[1:6] == b"CD001":
            return sector_size, data_offset
    raise RuntimeError("unrecognized disc image (no ISO 9660 primary volume descriptor at sector 16)")


def read_sectors(f, lba: int, byte_len: int, sector_size: int, data_offset: int) -> bytes:
    out = bytearray()
    remaining = byte_len
    sector = lba
    while remaining > 0:
        f.seek(sector * sector_size + data_offset)
        chunk = f.read(min(SECTOR_DATA_SIZE, remaining))
        if not chunk:
            raise RuntimeError(f"unexpected EOF reading sector {sector}")
        out.extend(chunk)
        remaining -= len(chunk)
        sector += 1
    return bytes(out)


def extract_cabs_from_image(image_path: Path, dst_dir: Path) -> Path:
    with image_path.open("rb") as f:
        sector_size, data_offset = detect_layout(f)
        pvd = read_sectors(f, 16, SECTOR_DATA_SIZE, sector_size, data_offset)
        root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
        root_len = struct.unpack_from("<I", pvd, 156 + 10)[0]
        root_dir = read_sectors(f, root_lba, root_len, sector_size, data_offset)

        entries: dict[str, tuple[int, int]] = {}
        pos = 0
        while pos < len(root_dir):
            rec_len = root_dir[pos]
            if rec_len == 0:
                pos = ((pos // SECTOR_DATA_SIZE) + 1) * SECTOR_DATA_SIZE
                continue
            flags = root_dir[pos + 25]
            if not (flags & 2):  # regular file
                lba = struct.unpack_from("<I", root_dir, pos + 2)[0]
                size = struct.unpack_from("<I", root_dir, pos + 10)[0]
                name_len = root_dir[pos + 32]
                name = root_dir[pos + 33 : pos + 33 + name_len].decode("latin-1")
                name = name.split(";", 1)[0].lower()
                entries[name] = (lba, size)
            pos += rec_len

        missing = [name for name in CAB_FILES if name not in entries]
        if missing:
            raise RuntimeError(f"disc image is missing expected InstallShield files: {', '.join(missing)}")

        for name in CAB_FILES:
            lba, size = entries[name]
            out_path = dst_dir / name
            remaining = size
            sector = lba
            with out_path.open("wb") as out:
                while remaining > 0:
                    f.seek(sector * sector_size + data_offset)
                    chunk = f.read(min(SECTOR_DATA_SIZE, remaining))
                    if not chunk:
                        raise RuntimeError(f"unexpected EOF extracting {name}")
                    out.write(chunk)
                    remaining -= len(chunk)
                    sector += 1

    return dst_dir / "data1.cab"


def find_cab_in_dir(src_dir: Path) -> Path:
    by_lower = {p.name.lower(): p for p in src_dir.iterdir() if p.is_file()}
    missing = [name for name in CAB_FILES if name not in by_lower]
    if missing:
        raise RuntimeError(f"{src_dir} is missing: {', '.join(missing)}")
    return by_lower["data1.cab"]


def run_unshield(unshield: str, cab: Path, out_dir: Path, extract_all: bool) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    if extract_all:
        cmd = [unshield, "-d", str(out_dir), "x", str(cab)]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        return
    for group in NASCAR_GROUPS:
        cmd = [unshield, "-d", str(out_dir), "-g", group, "x", str(cab)]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(
        description="Extract NASCAR Web Racing files from a disc image (.bin/.cue/.iso) or cabinet directory."
    )
    parser.add_argument("source", type=Path, help="Path to .bin, .cue, .iso, or directory containing data1.cab")
    parser.add_argument(
        "-o",
        "--out",
        type=Path,
        default=repo_root / "unpacked",
        help="Output directory (default: %(default)s)",
    )
    parser.add_argument(
        "--all",
        action="store_true",
        help="Extract all InstallShield groups instead of only NASCAR-related ones",
    )
    args = parser.parse_args()

    unshield = shutil.which("unshield")
    if not unshield:
        print("error: `unshield` not found on PATH (install with `brew install unshield` or your package manager)", file=sys.stderr)
        return 1

    src = args.source.expanduser().resolve()
    if not src.exists():
        print(f"error: source not found: {src}", file=sys.stderr)
        return 1

    try:
        if src.is_dir():
            cab = find_cab_in_dir(src)
            run_unshield(unshield, cab, args.out, args.all)
        else:
            if src.suffix.lower() == ".cue":
                src = resolve_cue(src)
            with tempfile.TemporaryDirectory(prefix="nwr-cab-") as tmp:
                cab = extract_cabs_from_image(src, Path(tmp))
                run_unshield(unshield, cab, args.out, args.all)
    except (RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    data_dir = args.out / "NASCAR" / "NASCARHiQ" / "data"
    engine_dll = args.out / "Registered_NASCAR" / "NASCARHiQ" / "eanascrx.dll"
    if not data_dir.is_dir() or not engine_dll.is_file():
        print(f"error: extraction finished but expected files were not found under {args.out}", file=sys.stderr)
        return 1

    print(f"Extracted to {args.out}")
    print(f"  data:   {data_dir}")
    print(f"  engine: {engine_dll}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
