#!/usr/bin/env python3
"""Display-list golden regression for quirewise-pdf-render.

Runs pdfrenderdump on every fixture in the data directory and compares the
canonical digest with tests/golden/<fixture>.txt. Set QW_UPDATE_GOLDEN=1 to
regenerate the files after an intentional format change.
"""

from __future__ import annotations

import difflib
import os
import pathlib
import subprocess
import sys


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: pdf_render_golden.py <pdfrenderdump> <data_dir> <golden_dir>",
              file=sys.stderr)
        return 2
    tool = pathlib.Path(sys.argv[1])
    data_dir = pathlib.Path(sys.argv[2])
    golden_dir = pathlib.Path(sys.argv[3])
    update = os.environ.get("QW_UPDATE_GOLDEN") == "1"
    golden_dir.mkdir(parents=True, exist_ok=True)
    failures = 0
    fixtures = sorted(p for p in data_dir.glob("*.pdf")
                      if "encrypted" not in p.stem)
    if not fixtures:
        print("no fixtures found", file=sys.stderr)
        return 1
    for fixture in fixtures:
        result = subprocess.run([str(tool), str(fixture)],
                                capture_output=True, text=True)
        if result.returncode != 0:
            print(f"FAIL {fixture.name}: dump exited {result.returncode}",
                  file=sys.stderr)
            failures += 1
            continue
        golden_path = golden_dir / (fixture.stem + ".txt")
        if update:
            golden_path.write_text(result.stdout, encoding="utf-8")
            print(f"updated {golden_path.name}")
            continue
        if not golden_path.is_file():
            print(f"FAIL {fixture.name}: missing {golden_path.name}",
                  file=sys.stderr)
            failures += 1
            continue
        expected = golden_path.read_text(encoding="utf-8")
        if expected != result.stdout:
            diff = difflib.unified_diff(
                expected.splitlines(), result.stdout.splitlines(),
                fromfile=golden_path.name, tofile=fixture.name, lineterm="")
            print(f"FAIL {fixture.name}: digest differs", file=sys.stderr)
            for line in list(diff)[:24]:
                print(line, file=sys.stderr)
            failures += 1
    if failures:
        print(f"golden: {failures} fixture(s) failed", file=sys.stderr)
        return 1
    print(f"golden: {len(fixtures)} fixture(s) match")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
