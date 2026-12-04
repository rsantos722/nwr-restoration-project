#!/usr/bin/env python3
"""Synthetic tests for tools/extract_disc.py; no game assets required."""

from __future__ import annotations

import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[1] / "tools"
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOOLS_DIR))

import extract_disc  # noqa: E402

SECTOR_DATA_SIZE = extract_disc.SECTOR_DATA_SIZE

CAB_PAYLOADS = {
    "data1.cab": bytes(range(256)) * 20,  # 5120 bytes: spans three sectors
    "data1.hdr": b"header" * 50,
    "data2.cab": b"second cabinet" * 300,
}


def _dir_record(name: bytes, lba: int, size: int, *, directory: bool = False) -> bytes:
    """Build one ISO 9660 directory record (both-endian fields included)."""
    record = bytearray(33 + len(name))
    struct.pack_into("<I", record, 2, lba)
    struct.pack_into(">I", record, 6, lba)
    struct.pack_into("<I", record, 10, size)
    struct.pack_into(">I", record, 14, size)
    record[25] = 0x02 if directory else 0
    struct.pack_into("<H", record, 28, 1)
    record[32] = len(name)
    record[33:] = name
    if len(record) % 2:
        record.append(0)
    record[0] = len(record)
    return bytes(record)


def _root_directory(files: dict[str, bytes], lbas: dict[str, int]) -> bytes:
    records = [
        _dir_record(b"\x00", 0, 0, directory=True),
        _dir_record(b"\x01", 0, 0, directory=True),
    ]
    records += [
        _dir_record((name.upper() + ";1").encode(), lbas[name], len(payload))
        for name, payload in files.items()
    ]
    directory = bytearray()
    for record in records:
        offset = len(directory) % SECTOR_DATA_SIZE
        if offset and offset + len(record) > SECTOR_DATA_SIZE:
            directory.extend(b"\x00" * (SECTOR_DATA_SIZE - offset))
        directory.extend(record)
    return bytes(directory)


def build_image(path: Path, files: dict[str, bytes], layout: tuple[int, int] = (2048, 0)) -> None:
    """Write a minimal ISO 9660 image containing the given root-level files."""
    sector_size, data_offset = layout
    root_lba = 20
    placeholder = dict.fromkeys(files, 0)
    root_size = len(_root_directory(files, placeholder))
    next_lba = root_lba + (root_size + SECTOR_DATA_SIZE - 1) // SECTOR_DATA_SIZE

    lbas: dict[str, int] = {}
    for name, payload in files.items():
        lbas[name] = next_lba
        next_lba += max(1, (len(payload) + SECTOR_DATA_SIZE - 1) // SECTOR_DATA_SIZE)
    root = _root_directory(files, lbas)

    image = bytearray(next_lba * sector_size)
    pvd = bytearray(SECTOR_DATA_SIZE)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    root_record = _dir_record(b"\x00", root_lba, len(root), directory=True)
    pvd[156 : 156 + len(root_record)] = root_record

    def put(lba: int, data: bytes) -> None:
        for index in range(0, len(data), SECTOR_DATA_SIZE):
            start = (lba + index // SECTOR_DATA_SIZE) * sector_size + data_offset
            chunk = data[index : index + SECTOR_DATA_SIZE]
            image[start : start + len(chunk)] = chunk

    put(16, pvd)
    put(root_lba, root)
    for name, payload in files.items():
        put(lbas[name], payload)
    path.write_bytes(image)


class SyntheticDiscTests(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def test_extracts_cabinets_from_each_sector_layout(self) -> None:
        layouts = ((2048, 0), (2336, 8), (2352, 16), (2352, 24))
        for layout in layouts:
            with self.subTest(layout=layout):
                image = self.tmp / f"disc-{layout[0]}-{layout[1]}.bin"
                build_image(image, CAB_PAYLOADS, layout)
                out = self.tmp / f"out-{layout[0]}-{layout[1]}"
                out.mkdir()

                cab = extract_disc.extract_cabs_from_image(image, out)

                self.assertEqual(cab, out / "data1.cab")
                self.assertEqual(sorted(p.name for p in out.iterdir()), sorted(CAB_PAYLOADS))
                for name, payload in CAB_PAYLOADS.items():
                    self.assertEqual((out / name).read_bytes(), payload, name)

    def test_finds_files_after_a_directory_sector_boundary(self) -> None:
        files = {f"filler-{index:02d}.txt": b"x" for index in range(40)}
        files.update(CAB_PAYLOADS)
        image = self.tmp / "disc.bin"
        build_image(image, files)
        out = self.tmp / "out"
        out.mkdir()

        extract_disc.extract_cabs_from_image(image, out)

        for name, payload in CAB_PAYLOADS.items():
            self.assertEqual((out / name).read_bytes(), payload, name)

    def test_rejects_non_iso_image(self) -> None:
        image = self.tmp / "not-a-disc.bin"
        image.write_bytes(b"\x00" * (SECTOR_DATA_SIZE * 20))
        with self.assertRaisesRegex(RuntimeError, "unrecognized disc image"):
            extract_disc.extract_cabs_from_image(image, self.tmp)

    def test_reports_missing_cabinet_set_members(self) -> None:
        image = self.tmp / "disc.iso"
        build_image(image, {"data1.cab": b"cab", "data1.hdr": b"hdr"})
        with self.assertRaisesRegex(RuntimeError, "missing expected InstallShield files: data2.cab"):
            extract_disc.extract_cabs_from_image(image, self.tmp)

    def test_reports_truncated_cabinet(self) -> None:
        image = self.tmp / "disc.iso"
        build_image(image, CAB_PAYLOADS)
        raw = image.read_bytes()
        image.write_bytes(raw[: 21 * SECTOR_DATA_SIZE + 100])
        out = self.tmp / "out"
        out.mkdir()
        with self.assertRaisesRegex(RuntimeError, "unexpected EOF extracting data1.cab"):
            extract_disc.extract_cabs_from_image(image, out)

    def test_resolve_cue(self) -> None:
        image = self.tmp / "disc.bin"
        image.write_bytes(b"placeholder")
        cue = self.tmp / "disc.cue"
        cue.write_text('FILE "disc.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
        self.assertEqual(extract_disc.resolve_cue(cue), image)

        cue.write_text('FILE "missing.bin" BINARY\n')
        with self.assertRaisesRegex(RuntimeError, "referenced image not found"):
            extract_disc.resolve_cue(cue)

        cue.write_text("REM no file entry\n")
        with self.assertRaisesRegex(RuntimeError, "could not find FILE entry"):
            extract_disc.resolve_cue(cue)

    def test_find_cab_in_dir_is_case_insensitive(self) -> None:
        cabinet_dir = self.tmp / "cabs"
        cabinet_dir.mkdir()
        for name in CAB_PAYLOADS:
            (cabinet_dir / name.upper()).write_bytes(b"x")
        self.assertEqual(extract_disc.find_cab_in_dir(cabinet_dir).name, "DATA1.CAB")

        (cabinet_dir / "DATA2.CAB").unlink()
        with self.assertRaisesRegex(RuntimeError, "missing: data2.cab"):
            extract_disc.find_cab_in_dir(cabinet_dir)

    def test_unshield_commands(self) -> None:
        cab = self.tmp / "data1.cab"
        out = self.tmp / "out"
        with mock.patch("extract_disc.subprocess.run") as run:
            extract_disc.run_unshield("/usr/bin/unshield", cab, out, extract_all=True)
        run.assert_called_once_with(
            ["/usr/bin/unshield", "-d", str(out), "x", str(cab)],
            check=True,
            stdout=subprocess.DEVNULL,
        )

        with mock.patch("extract_disc.subprocess.run") as run:
            extract_disc.run_unshield("/usr/bin/unshield", cab, out, extract_all=False)
        self.assertEqual(
            run.call_args_list,
            [
                mock.call(
                    ["/usr/bin/unshield", "-d", str(out), "-g", group, "x", str(cab)],
                    check=True,
                    stdout=subprocess.DEVNULL,
                )
                for group in extract_disc.NASCAR_GROUPS
            ],
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
