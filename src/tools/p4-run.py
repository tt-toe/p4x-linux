#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run commands on the CoreP4X console, waiting for each to finish (marker based)."""
import os, sys, time, serial
s = serial.Serial("/dev/ttyACM0", 115200, timeout=0.2)
tmo = float(os.environ.get("TMO", "120"))
def until(tok, t):
    end = time.time() + t; b = b""
    while time.time() < end:
        b += s.read(4096)
        if tok in b:
            return b, True
    return b, False
s.write(b"\x03\n"); b, _ = until(b"# ", 3)
if b"login:" in b:
    s.write(b"root\n"); until(b"# ", 5)
s.write(b"dmesg -n 1\n"); until(b"# ", 3)
for i, cmd in enumerate(sys.argv[1:]):
    mark = f"@@END{i}@@"
    s.write(f"{cmd}; echo @@END''{i}@@\n".encode())
    out, ok = until(mark.encode(), tmo)
    txt = out.decode("utf-8", "replace").replace("\r", "")
    print(f"$ {cmd}\n" + "\n".join(l for l in txt.splitlines()[1:]
                                   if mark not in l and not l.startswith("Nov ")))
    if not ok:
        print(f"[timeout after {tmo}s]")
