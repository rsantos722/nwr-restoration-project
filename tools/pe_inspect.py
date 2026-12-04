#!/usr/bin/env python3
"""Inspect PE headers, sections, imports and exports.

The game DLLs are PE32/i386 images with no COFF symbols, so function and
symbol extraction is done by the Ghidra script in tools/ghidra/ instead.

Requires pefile: python3 -m pip install pefile
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import sys
from pathlib import Path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="PE file to inspect")
    parser.add_argument("--json", type=Path, metavar="PATH",
                        help="write the full summary as JSON")
    parser.add_argument("--no-imports", action="store_true",
                        help="omit the import table")
    parser.add_argument("--no-exports", action="store_true",
                        help="omit the export table")
    return parser.parse_args()


def inspect(image: Path) -> dict:
    import pefile

    pe = pefile.PE(str(image))
    opt = pe.OPTIONAL_HEADER
    header = pe.FILE_HEADER
    summary = {
        "path": str(image),
        "sha256": hashlib.sha256(image.read_bytes()).hexdigest(),
        "machine": hex(header.Machine),
        "machine_name": {0x14C: "i386", 0x8664: "amd64"}.get(
            header.Machine, "unknown"),
        "pe32_plus": bool(opt.Magic == 0x20B),
        "timestamp": header.TimeDateStamp,
        "timestamp_utc": dt.datetime.fromtimestamp(
            header.TimeDateStamp, dt.timezone.utc).isoformat(),
        "characteristics": hex(header.Characteristics),
        "image_base": hex(opt.ImageBase),
        "entry_point": hex(opt.AddressOfEntryPoint),
        "size_of_image": opt.SizeOfImage,
        "size_of_headers": opt.SizeOfHeaders,
        "subsystem": opt.Subsystem,
        "subsystem_name": {2: "WINDOWS_GUI", 3: "WINDOWS_CUI"}.get(
            opt.Subsystem, "unknown"),
        "dll_characteristics": hex(opt.DllCharacteristics),
        "sections": [
            {
                "name": s.Name.rstrip(b"\0").decode("latin-1"),
                "virtual_address": hex(s.VirtualAddress),
                "virtual_size": s.Misc_VirtualSize,
                "raw_pointer": hex(s.PointerToRawData),
                "raw_size": s.SizeOfRawData,
                "characteristics": hex(s.Characteristics),
                "entropy": round(s.get_entropy(), 4),
            }
            for s in pe.sections
        ],
        "imports": [],
        "exports": [],
    }
    if hasattr(pe, "DIRECTORY_ENTRY_IMPORT"):
        for entry in pe.DIRECTORY_ENTRY_IMPORT:
            summary["imports"].append({
                "library": entry.dll.decode("latin-1"),
                "functions": [
                    (imp.name.decode("latin-1") if imp.name else f"Ordinal_{imp.ordinal}")
                    for imp in entry.imports
                ],
            })
    if hasattr(pe, "DIRECTORY_ENTRY_EXPORT"):
        for exp in pe.DIRECTORY_ENTRY_EXPORT.symbols:
            summary["exports"].append({
                "name": exp.name.decode("latin-1") if exp.name else "",
                "ordinal": exp.ordinal,
                "rva": hex(exp.address),
            })
    return summary


def print_summary(data: dict, show_imports: bool, show_exports: bool) -> None:
    print(f"{data['path']}")
    print(f"  sha256       {data['sha256']}")
    print(f"  machine      {data['machine']} ({data['machine_name']})  "
          f"PE32+={data['pe32_plus']}")
    print(f"  built        {data['timestamp_utc']} (0x{data['timestamp']:08x})")
    print(f"  image base   {data['image_base']}")
    print(f"  entry point  {data['entry_point']}")
    print(f"  image size   0x{data['size_of_image']:x}")
    print(f"  subsystem    {data['subsystem_name']}")
    print(f"  DLL chars    {data['dll_characteristics']}")
    print("  sections")
    for s in data["sections"]:
        print(f"    {s['name']:<10} va={s['virtual_address']:<10} "
              f"vsize=0x{s['virtual_size']:<7x} raw=0x{s['raw_size']:<7x} "
              f"entropy={s['entropy']:.3f}")
    if show_imports:
        print("  imports")
        for entry in data["imports"]:
            print(f"    {entry['library']}: {len(entry['functions'])} symbols")
    if show_exports:
        print("  exports")
        for exp in data["exports"]:
            print(f"    {exp['rva']:<12} {exp['ordinal']:>4} {exp['name']}")


def main() -> int:
    args = parse_args()
    try:
        data = inspect(args.image)
    except ImportError:
        print("error: pefile is required (python3 -m pip install pefile)",
              file=sys.stderr)
        return 2
    print_summary(data, not args.no_imports, not args.no_exports)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(data, indent=2) + "\n")
        print(f"wrote {args.json}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
