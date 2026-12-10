#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit test runner for M5Stack Faces Keyboard3 (faces3-kbd.c).

Mirrors m5stack-tab5-linux/linux/tests/test-tab5-kbd.py:
- Compiles src/drivers/input/keyboard/faces3-kbd.c against a model of the
  Faces Keyboard3 (A003-V3, FW v03) MCU at HZ=100, 250, and 1000.
- Also verifies that br2-external-corep4x's 0003-input-keyboard-faces3-kbd.patch
  contains the exact same driver source when present.
"""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
DRIVER_SRC = ROOT / "src" / "drivers" / "input" / "keyboard" / "faces3-kbd.c"
PATCH_PATH = (
    ROOT
    / "br2-external-corep4x"
    / "board"
    / "m5stack-corep4x"
    / "patches"
    / "linux"
    / "0003-input-keyboard-faces3-kbd.patch"
)
STUB_DIR = ROOT / "tests" / "faces3-kbd"
HEADERS = ("bits", "i2c", "input", "interrupt", "jiffies", "module", "of", "workqueue")
TICK_RATES = (100, 250, 1000)


def extract_driver_from_patch(patch_path: Path) -> str:
    lines = patch_path.read_text(encoding="utf-8").split("\n")
    marker = "+++ b/drivers/input/keyboard/faces3-kbd.c"
    start = lines.index(marker)
    hunk = lines[start + 1]
    if not hunk.startswith("@@ -0,0 +1,"):
        sys.exit(f"FAIL: unexpected hunk header: {hunk}")
    count = int(hunk.split("+1,")[1].split(" ")[0])
    body = lines[start + 2 : start + 2 + count]
    if len(body) != count or any(not line.startswith("+") for line in body):
        sys.exit("FAIL: invalid added hunk in faces3-kbd patch")
    return "\n".join(line[1:] for line in body) + "\n"


def find_compiler() -> str | None:
    for candidate in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if candidate and shutil.which(candidate):
            return shutil.which(candidate)
    return None


def main() -> int:
    source = DRIVER_SRC.read_text(encoding="utf-8")
    if PATCH_PATH.is_file():
        patched = extract_driver_from_patch(PATCH_PATH)
        if patched != source:
            sys.exit(
                "FAIL: 0003-input-keyboard-faces3-kbd.patch differs from "
                "src/drivers/input/keyboard/faces3-kbd.c (run 'make sync')"
            )

    cc = find_compiler()
    if not cc:
        print("SKIP: no C compiler found on host (install gcc/clang or run under WSL)")
        return 0

    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        inc_linux = tmp / "linux"
        inc_linux.mkdir()
        for hdr in HEADERS:
            (inc_linux / f"{hdr}.h").write_text('#include "kstub.h"\n', encoding="utf-8")
        (tmp / "faces3-kbd.c").write_text(source, encoding="utf-8")

        for hz in TICK_RATES:
            exe = tmp / f"harness-{hz}"
            if os.name == "nt":
                exe = exe.with_suffix(".exe")
            cmd = [
                cc,
                "-Wall",
                "-Wextra",
                "-Wno-unused-parameter",
                "-Werror",
                f"-DTEST_HZ={hz}",
                f"-I{tmp}",
                f"-I{STUB_DIR}",
                str(STUB_DIR / "harness.c"),
                "-o",
                str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                print(res.stdout, end="")
                print(res.stderr, end="", file=sys.stderr)
                return res.returncode

            run_res = subprocess.run([str(exe)], capture_output=True, text=True)
            print(run_res.stdout, end="")
            if run_res.returncode != 0:
                print(run_res.stderr, end="", file=sys.stderr)
                return run_res.returncode

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
