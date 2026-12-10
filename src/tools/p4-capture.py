#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Hard-reset the ESP32-P4 over USB-Serial-JTAG and capture console output."""
import sys, time, serial

port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 8.0
noreset = len(sys.argv) > 3 and sys.argv[3] == "noreset"

def open_port():
    for _ in range(50):
        try:
            return serial.Serial(port, 115200, timeout=0.1)
        except (serial.SerialException, OSError):
            time.sleep(0.1)
    raise SystemExit("cannot open " + port)

s = open_port()
if not noreset:
    # esptool HardReset for USB-Serial-JTAG: RTS asserts chip reset.
    s.dtr = False
    s.rts = True
    time.sleep(0.2)
    s.rts = False
end = time.time() + secs
buf = b""
while time.time() < end:
    try:
        d = s.read(4096)
    except (serial.SerialException, OSError):
        s.close(); time.sleep(0.2); s = open_port(); continue
    if d:
        buf += d
sys.stdout.write(buf.decode("utf-8", "replace").replace("\r", ""))
