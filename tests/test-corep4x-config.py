#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for corep4x-config (config-tui, cfg_helper, wifi_client, sys_config, sleepd)."""

from __future__ import annotations

import fcntl
import os
from pathlib import Path
import pty
import re
import select
import socket
import struct
import subprocess
import tempfile
import termios
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
PKG = ROOT / "src" / "package" / "corep4x-config"
ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")


def strip_ansi(text: str) -> str:
    return ANSI_RE.sub("", text)


class MockWifid(threading.Thread):
    def __init__(self, sock_name: str) -> None:
        super().__init__(daemon=True)
        self.sock_name = sock_name
        self.received: list[str] = []
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind("\0" + sock_name)
        self.srv.listen(4)
        self.stop_ev = threading.Event()

    def run(self) -> None:
        self.srv.settimeout(0.2)
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with conn:
                conn.settimeout(0.2)
                buf = b""
                while not self.stop_ev.is_set():
                    try:
                        d = conn.recv(1024)
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    if not d:
                        break
                    buf += d
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        cmd = line.decode("utf-8", "replace")
                        self.received.append(cmd)
                        if cmd == "status":
                            conn.sendall(b"state\tconnected\tHomeNet\t192.168.1.42\t-55\t\n")
                        elif cmd in ("results", "scan"):
                            conn.sendall(
                                b"scan-begin\n"
                                b"ap\tHomeNet\t-55\t3\t6\t1\n"
                                b"ap\tGuest%20WiFi\t-72\t0\t1\t0\n"
                                b"scan-end\n"
                            )

    def close(self) -> None:
        self.stop_ev.set()
        try:
            self.srv.close()
        except OSError:
            pass


def setup_mock_root(tmp: Path) -> None:
    (tmp / "etc" / "conf.d").mkdir(parents=True)
    (tmp / "etc" / "init.d").mkdir(parents=True)
    (tmp / "etc" / "runlevels" / "default").mkdir(parents=True)
    (tmp / "etc" / "runlevels" / "x11").mkdir(parents=True)
    (tmp / "run" / "openrc" / "started").mkdir(parents=True)
    (tmp / "sys" / "class" / "backlight" / "backlight").mkdir(parents=True)
    (tmp / "sys" / "bus" / "i2c" / "devices" / "1-006e").mkdir(parents=True)
    (tmp / "proc").mkdir(parents=True)
    (tmp / "data").mkdir(parents=True)
    (tmp / "flash").mkdir(parents=True)

    (tmp / "etc" / "hostname").write_text("corep4x\n")
    (tmp / "etc" / "TZ").write_text("UTC\n")
    (tmp / "etc" / "conf.d" / "x11").write_text("X_USER=user\n")
    (tmp / "etc" / "conf.d" / "corep4x").write_text(
        "BACKLIGHT_PCT=50\nSLEEP1_SEC=120\nSLEEP2_SEC=600\nSLEEP_ON_USB=0\nWAKE_RTC_MIN=0\n"
    )
    for svc in ("wifi", "sleepd", "x11", "syslogd"):
        (tmp / "etc" / "init.d" / svc).write_text("#!/sbin/openrc-run\n")
    (tmp / "etc" / "runlevels" / "default" / "wifi").symlink_to("/etc/init.d/wifi")
    (tmp / "etc" / "runlevels" / "x11" / "x11").symlink_to("/etc/init.d/x11")
    (tmp / "run" / "openrc" / "started" / "wifi").write_text("")

    bl = tmp / "sys" / "class" / "backlight" / "backlight"
    (bl / "max_brightness").write_text("100\n")
    (bl / "brightness").write_text("50\n")

    pm = tmp / "sys" / "bus" / "i2c" / "devices" / "1-006e"
    (pm / "pwr_src").write_text("0\n")
    (pm / "vbat_mv").write_text("4120\n")
    (pm / "vin_mv").write_text("5040\n")
    (pm / "v5inout_mv").write_text("5010\n")

    (tmp / "proc" / "meminfo").write_text("MemTotal: 32768 kB\nMemAvailable: 12345 kB\n")
    (tmp / "proc" / "uptime").write_text("3661.5 100.0\n")


def read_pty(fd: int, timeout: float = 0.5) -> str:
    out = bytearray()
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], max(0.01, end - time.time()))
        if not r:
            break
        try:
            d = os.read(fd, 4096)
        except OSError:
            break
        if not d:
            break
        out.extend(d)
    return out.decode("utf-8", "replace")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="corep4x-cfg-test-") as td:
        tmp = Path(td)
        tui_bin = tmp / "config-tui"
        helper_bin = tmp / "corep4x-cfg-helper"
        sleepd_bin = tmp / "corep4x-sleepd"

        # 1. Compile all host-buildable binaries with -Wall -Wextra -Werror
        subprocess.run(
            [
                "cc", "-Wall", "-Wextra", "-Werror", "-O2",
                "-o", str(tui_bin),
                str(PKG / "config_tui.c"),
                str(PKG / "wifi_client.c"),
                str(PKG / "sys_config.c"),
            ],
            check=True,
        )
        subprocess.run(
            [
                "cc", "-Wall", "-Wextra", "-Werror", "-O2",
                "-o", str(helper_bin),
                str(PKG / "cfg_helper.c"),
            ],
            check=True,
        )
        subprocess.run(
            [
                "cc", "-Wall", "-Wextra", "-Werror", "-O2",
                "-o", str(sleepd_bin),
                str(PKG / "sleepd.c"),
            ],
            check=True,
        )

        # 2. Setup mock rootfs & mock wifid
        root = tmp / "root"
        setup_mock_root(root)
        sock_name = f"corep4x-wifi-test-{os.getpid()}"
        wifid = MockWifid(sock_name)
        wifid.start()

        env = os.environ.copy()
        env["COREP4X_CFG_ROOT"] = str(root)
        env["COREP4X_CFG_HELPER"] = str(helper_bin)
        env["COREP4X_WIFI_SOCK"] = sock_name

        # 3. Direct helper tests (hostname, TZ, conf.d sleep settings, svc-boot, validation)
        subprocess.run([str(helper_bin), "set-hostname", "p4x-box"], env=env, check=True)
        assert (root / "etc" / "hostname").read_text().strip() == "p4x-box"
        subprocess.run([str(helper_bin), "set-tz", "JST-9"], env=env, check=True)
        assert (root / "etc" / "TZ").read_text().strip() == "JST-9"
        subprocess.run([str(helper_bin), "set-conf", "corep4x", "SLEEP1_SEC", "60"], env=env, check=True)
        subprocess.run([str(helper_bin), "set-conf", "corep4x", "SLEEP2_SEC", "300"], env=env, check=True)
        subprocess.run([str(helper_bin), "set-conf", "corep4x", "SLEEP_ON_USB", "1"], env=env, check=True)
        subprocess.run([str(helper_bin), "set-conf", "corep4x", "WAKE_RTC_MIN", "15"], env=env, check=True)
        conf_txt = (root / "etc" / "conf.d" / "corep4x").read_text()
        assert "SLEEP1_SEC=60" in conf_txt
        assert "SLEEP2_SEC=300" in conf_txt
        assert "SLEEP_ON_USB=1" in conf_txt
        assert "WAKE_RTC_MIN=15" in conf_txt
        subprocess.run([str(helper_bin), "svc-boot", "sleepd", "on"], env=env, check=True)
        assert (root / "etc" / "runlevels" / "default" / "sleepd").is_symlink()
        subprocess.run([str(helper_bin), "init-audio", "179", "10", "10"], env=env, check=True)
        bad_audio = subprocess.run([str(helper_bin), "init-audio", "999", "10", "10"], env=env)
        assert bad_audio.returncode != 0
        # Reject invalid input
        bad = subprocess.run([str(helper_bin), "set-hostname", "bad;rm -rf"], env=env)
        assert bad.returncode != 0

        # 4. Run config-tui inside a 52x24 PTY (matches 480x480 st terminal!)
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 52, 0, 0))
        proc = subprocess.Popen(
            [str(tui_bin)],
            stdin=slave,
            stdout=slave,
            stderr=slave,
            env=env,
            close_fds=True,
        )
        os.close(slave)

        try:
            raw1 = read_pty(master, 0.6)
            frames = [strip_ansi(f) for f in raw1.split("\x1b[H") if f.strip()]
            screen1 = frames[-1]
            assert "CoreP4X Config" in screen1, screen1
            assert "HomeNet" in screen1, screen1
            assert "Guest WiFi" in screen1, screen1
            for ln in screen1.splitlines():
                assert len(ln) <= 52, f"Line overflow ({len(ln)} > 52): {ln!r}"

            # Switch to Bluetooth (key '2'), check hci0 status & BLE scan
            os.write(master, b"2")
            scr_bt = strip_ansi(read_pty(master, 0.3))
            assert "Bluetooth hci0" in scr_bt, scr_bt
            assert "Scan BLE" in scr_bt, scr_bt
            os.write(master, b"s")
            scr_bt2 = strip_ansi(read_pty(master, 0.5))
            assert "CoreP4X-BLE-Test" in scr_bt2, scr_bt2

            # Switch to Display (key '3'), raise backlight (+10% -> 60%)
            os.write(master, b"3")
            scr_disp = strip_ansi(read_pty(master, 0.3))
            assert "Backlight" in scr_disp, scr_disp
            os.write(master, b"l")
            read_pty(master, 0.3)
            assert (root / "sys/class/backlight/backlight/brightness").read_text().strip() == "60"

            # Switch to Power (key '7'), check M5PM1 telemetry & sleep items
            os.write(master, b"7")
            scr_pwr = strip_ansi(read_pty(master, 0.3))
            assert "VBAT:4120mV" in scr_pwr, scr_pwr
            assert "Light Sleep" in scr_pwr, scr_pwr
            assert "Deep Sleep" in scr_pwr, scr_pwr
            assert "Deep Sleep Now" in scr_pwr, scr_pwr
            assert "RTC Wake Timer" in scr_pwr, scr_pwr

            # Quit cleanly
            os.write(master, b"q")
            proc.wait(timeout=3)
            assert proc.returncode == 0
        finally:
            os.close(master)
            if proc.poll() is None:
                proc.kill()
            wifid.close()

    print("PASS: corep4x-config host tests (helper, wifi_client, sys_config, 52x24 TUI, 2-stage sleep)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
