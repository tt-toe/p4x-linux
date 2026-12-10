#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Reset the ESP32-P4 and boot with nobody reading USB-Serial-JTAG.

With /dev/ttyACMx closed the host never drains the IN endpoint, which is
the same condition as a battery boot without a USB cable.  After SECS
seconds the port is reopened and the board is queried for boot progress.
"""
import sys, time, serial

port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 90.0

s = serial.Serial(port, 115200, timeout=0.1)
s.dtr = False
s.rts = True
time.sleep(0.2)
s.rts = False
s.close()
print(f"reset; port closed for {secs:.0f}s", flush=True)
time.sleep(secs)

for _ in range(100):
    try:
        s = serial.Serial(port, 115200, timeout=0.2)
        break
    except (serial.SerialException, OSError):
        time.sleep(0.2)
else:
    raise SystemExit("cannot reopen " + port)

time.sleep(1.0)
s.reset_input_buffer()
cmd = (b"\r\necho @@; cat /proc/uptime; ps | grep -c getty; "
       b"ps | grep 'tty1' | grep -v grep; "
       b"dmesg | grep -c -i 'esp32s3-acm\\|ttyGS'; echo @@END\r\n")
s.write(cmd)
buf = b""
end = time.time() + 20
while time.time() < end and b"@@END\r\n" not in buf.split(b"echo @@END")[-1]:
    buf += s.read(4096)
sys.stdout.write(buf.decode("utf-8", "replace").replace("\r", ""))
