#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run shell commands on the CoreP4X serial console (ttyGS0) and print output."""
import sys, time, serial
port = "/dev/ttyACM0"
s = serial.Serial(port, 115200, timeout=0.2)
def rd(t):
    end = time.time() + t; b = b""
    while time.time() < end:
        d = s.read(4096)
        if d: b += d; end = max(end, time.time() + 0.6)
    return b.decode("utf-8", "replace").replace("\r", "")
s.write(b"\n"); out = rd(1.5)
if "login:" in out:
    s.write(b"root\n"); out += rd(2)
for cmd in sys.argv[1:]:
    s.write(cmd.encode() + b"\n"); out += rd(float(__import__('os').environ.get('WAIT', '3')))
print(out)
