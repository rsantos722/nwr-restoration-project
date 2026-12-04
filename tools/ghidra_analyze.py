#!/usr/bin/env python3
"""Run Ghidra headless analysis and export functions, symbols and strings.

Outputs go under <out>/ghidra (export CSVs, decompiled C, analyze.log) and the
Ghidra project lives in <out>/ghidra/project.  Both are inside the repository's
ignored out/ directory by default.

Examples:
  tools/ghidra_analyze.py unpacked/.../eanascrx.dll out
  tools/ghidra_analyze.py unpacked/.../eanascrx.dll out --reuse \
      --decompile out/ghidra/targets.txt
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


def find_headless(explicit: Path | None) -> Path:
    candidates: list[Path] = []
    if explicit:
        candidates += [explicit / "support" / "analyzeHeadless",
                       explicit / "libexec" / "support" / "analyzeHeadless"]
    if os.environ.get("GHIDRA_HOME"):
        root = Path(os.environ["GHIDRA_HOME"])
        candidates += [root / "support" / "analyzeHeadless",
                       root / "libexec" / "support" / "analyzeHeadless"]
    found = shutil.which("analyzeHeadless")
    if found:
        candidates.append(Path(found))
    ghidra_run = shutil.which("ghidraRun")
    if ghidra_run:
        root = Path(os.path.realpath(ghidra_run)).parent.parent
        candidates += [root / "support" / "analyzeHeadless",
                       root / "libexec" / "support" / "analyzeHeadless"]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    raise SystemExit("error: analyzeHeadless not found; set GHIDRA_HOME or "
                     "pass --ghidra-home")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="PE file to analyze")
    parser.add_argument("out", type=Path, nargs="?", default=Path("out"),
                        help="output root (default: out)")
    parser.add_argument("--ghidra-home", type=Path,
                        help="Ghidra installation directory")
    parser.add_argument("--decompile", type=Path, metavar="TARGETS",
                        help="text file of function addresses or names to decompile")
    parser.add_argument("--reuse", action="store_true",
                        help="process the existing project instead of re-importing")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    image = args.image.resolve()
    if not image.is_file():
        raise SystemExit(f"error: not a file: {image}")
    headless = find_headless(args.ghidra_home)
    out = args.out.resolve()
    ghidra_out = out / "ghidra"
    project = ghidra_out / "project"
    export = ghidra_out / "export"
    log = ghidra_out / "analyze.log"
    script_path = Path(__file__).resolve().parent / "ghidra"
    project_name = image.stem

    ghidra_out.mkdir(parents=True, exist_ok=True)
    if args.reuse:
        if not project.is_dir():
            raise SystemExit(f"error: no project to reuse: {project}")
    else:
        if project.exists():
            shutil.rmtree(project)
        project.mkdir(parents=True)

    command = [str(headless), str(project), project_name]
    if args.reuse:
        command += ["-process", image.name, "-noanalysis"]
    else:
        command += ["-import", str(image), "-overwrite",
                    "-analysisTimeoutPerFile", "900"]
    command += ["-scriptPath", str(script_path), "-log", str(log),
                "-postScript", "ExportAnalysis.java", str(export)]
    if args.decompile:
        command.append(str(args.decompile.resolve()))

    print(" ".join(command))
    return subprocess.call(command)


if __name__ == "__main__":
    raise SystemExit(main())
