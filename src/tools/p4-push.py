#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Copy a local file to the CoreP4X over the serial console (chunked base64)."""
import base64, sys, time, serial, hashlib
src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
s = serial.Serial("/dev/ttyACM0", 115200, timeout=0.05)

def until(token, t=10.0):
    end = time.time() + t; b = b""
    while time.time() < end:
        b += s.read(4096)
        if token in b:
            return b
    return b

s.write(b"\x03\n"); out = until(b"# ", 3)
if b"login:" in out:
    s.write(b"root\n"); until(b"# ", 5)
s.write(b"stty -echo; PS1='@@ '; rm -f /dev/.push.b64\n"); until(b"@@ ", 5)
enc = base64.b64encode(data).decode()
step = 900
for i in range(0, len(enc), step):
    s.write(f"echo {enc[i:i+step]} >> /dev/.push.b64\n".encode())
    r = until(b"@@ ", 10)
    if b"@@ " not in r:
        sys.exit(f"timeout at chunk {i // step}: {r[-200:]!r}")
s.write(f"base64 -d /dev/.push.b64 > {dst} && chmod +x {dst}; rm -f /dev/.push.b64; md5sum {dst}; stty echo; PS1='\\w # '\n".encode())
print(until(b"# ", 10).decode("utf-8", "replace").strip())
print("local", hashlib.md5(data).hexdigest())
