#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for wifid/wifictl (src/package/wifid) against a simulated C6."""

from __future__ import annotations

import os
from pathlib import Path
import pty
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import tty

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src" / "package" / "wifid" / "wifid.c"

GOOD_PASS = "p%ss word\u3042"
CAFE = "caf\u00e9 5%"


def varint(v: int) -> bytes:
    v &= (1 << 64) - 1  # negative int32: ten bytes
    out = bytearray()
    while v > 127:
        out.append(v & 127 | 128)
        v >>= 7
    out.append(v)
    return bytes(out)


def fi(field: int, v: int) -> bytes:
    return varint(field << 3) + varint(v)


def fb(field: int, d: bytes) -> bytes:
    return varint(field << 3 | 2) + varint(len(d)) + d


def parse(d: bytes) -> dict:
    out: dict = {}
    p = 0

    def rd() -> int:
        nonlocal p
        v = shift = 0
        while True:
            b = d[p]
            p += 1
            v |= (b & 127) << shift
            shift += 7
            if b < 128:
                return v

    while p < len(d):
        t = rd()
        v = rd()
        if t & 7 == 2:
            v, p = d[p:p + v], p + v
        out[t >> 3] = v
    return out


class C6(threading.Thread):
    """Answers like the coprocessor: TLV frames on a raw pty."""

    def __init__(self) -> None:
        super().__init__(daemon=True)
        self.fd, self.slave = pty.openpty()
        tty.setraw(self.slave)
        tty.setraw(self.fd)
        self.path = os.ttyname(self.slave)
        self.requests: list[int] = []
        self.config: dict = {}
        self.garbage = False

    def send(self, name: bytes, msg: bytes) -> None:
        frame = b"\x01\x06\x00" + name + b"\x02" + len(msg).to_bytes(2, "little") + msg
        if self.garbage:  # as after an overrun of the kernel buffer
            frame = b"\x99\x01\x06junk" + frame
        os.write(self.fd, frame)

    def event(self, i: int, body: bytes) -> None:
        self.send(b"RPCEvt", fi(1, 3) + fi(2, i) + fb(i, body))

    def ap(self, ssid: str, rssi: int, auth: int, ch: int) -> bytes:
        return fb(1, b"\1\2\3\4\5\6") + fb(2, ssid.encode().ljust(33, b"\0")) + \
            fi(3, ch) + fi(5, rssi) + fi(6, auth) + fb(11, fb(1, b"JP\0"))

    def disconnect(self, reason: int) -> None:
        self.event(776, fi(1, 0) + fb(2, fb(1, b"x") + fi(4, reason)))

    def run(self) -> None:
        buf = b""
        while True:
            try:
                buf += os.read(self.fd, 4096)
            except OSError:
                return
            while len(buf) >= 12:
                n = int.from_bytes(buf[10:12], "little")
                if len(buf) < 12 + n:
                    break
                assert buf[:10] == b"\x01\x06\x00RPCRsp\x02", buf
                self.handle(parse(buf[12:12 + n]))
                buf = buf[12 + n:]

    def handle(self, m: dict) -> None:
        i = m[2]
        assert m[1] == 1 and i in m
        self.requests.append(i)
        body = b""
        if i == 257:
            body = fb(1, bytes.fromhex("02aabbccddee"))
        elif i == 289:
            for a in (("weak", -90, 3, 1), (CAFE, -50, 3, 6), (CAFE, -70, 3, 11),
                      ("", -40, 0, 1), ("open", -60, 0, 3)):
                body += fb(3, self.ap(*a))
        elif i == 294:
            body = fb(2, self.ap(CAFE, -51, 3, 6))
        elif i == 284:
            self.config = parse(parse(m[i])[2])
            self.config = parse(self.config[2])
        if i == 282:  # an event may overtake the response
            ok = (self.config[1], self.config[2]) in (
                (CAFE.encode(), GOOD_PASS.encode()), (b"open", b""))
            if ok:
                self.event(775, fb(2, fb(1, self.config[1])))
        self.send(b"RPCRsp", fi(1, 2) + fi(2, i + 256) + fi(3, m[3]) + fb(i + 256, body))
        if i == 286:
            self.event(774, fb(2, fi(2, 5)))
        elif i == 282 and not ok:
            self.disconnect(15)
        elif i == 283:
            self.disconnect(8)


def main() -> int:
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
    if not cc:
        print("SKIP: no host C compiler")
        return 0
    with tempfile.TemporaryDirectory() as td:
        d = Path(td)
        exe = d / "wifid"
        subprocess.run([cc, "-Wall", "-Wextra", "-Werror", "-Wno-format-truncation", "-O1", "-g",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-o", str(exe), str(SOURCE)], check=True)
        ctl = d / "wifictl"
        ctl.symlink_to(exe)
        conf = d / "wifi.conf"
        env = dict(os.environ, WIFID_SOCKET=f"wifid-test-{os.getpid()}")
        c6 = C6()
        c6.start()

        def start() -> subprocess.Popen:
            c6.requests.clear()
            return subprocess.Popen([exe, "-t", "-d", c6.path, "-c", conf], env=env,
                                    stderr=(d / "log").open("a"))

        def run(*a: str, rc: int = 0, stdin: str = "") -> str:
            r = subprocess.run([ctl, *a], env=env, capture_output=True, text=True,
                               timeout=30, input=stdin)
            assert r.returncode == rc, (a, r, (d / "log").read_text())
            return r.stdout + r.stderr

        def until(want: str) -> str:
            end = time.time() + 15
            while time.time() < end:
                s = run()
                if s.startswith(want):
                    return s
                time.sleep(0.1)
            raise AssertionError((want, s, (d / "log").read_text()))

        p = start()
        try:
            for _ in range(50):
                if subprocess.run([ctl], env=env, capture_output=True).returncode == 0:
                    break
                time.sleep(0.1)
            until("idle")
            assert c6.requests[:2] == [278, 313], c6.requests

            # sorted, one line per network, no hidden ones
            lines = run("scan").splitlines()
            assert [l.split(None, 5)[-1] for l in lines] == [CAFE, "open", "weak"], lines
            assert " -50 dBm  ch 6 " in lines[0], lines
            # the same with noise between the frames
            c6.garbage = True
            assert run("scan").splitlines() == lines
            c6.garbage = False

            assert "too short" in run("connect", CAFE, "1234567", rc=1)
            assert "wrong password?" in run("connect", CAFE, "bad-password", rc=1)
            assert not conf.exists(), "a wrong password must not be saved"

            out = run("connect", CAFE, GOOD_PASS)
            assert f'connected "{CAFE}" 192.0.2.1 -51 dBm' in out, out
            assert conf.stat().st_mode & 0o777 == 0o600
            assert run("scan").startswith("* "), "marked as saved"

            # the password must never come back to a client
            s = socket.socket(socket.AF_UNIX)
            s.connect("\0" + env["WIFID_SOCKET"])
            s.sendall(b"status\nresults\nconnect\n" + b"x" * 100 + b"\n")
            got = b""
            while select.select([s], [], [], 0.5)[0]:
                got += s.recv(4096)
            assert b"ss%20word" not in got and got.count(b"error\tbad%20command") == 2, got
            s.sendall(b"y" * 2000)  # too long: dropped, wifid survives
            s.close()

            # lost link: comes back by itself
            n = c6.requests.count(282)
            c6.disconnect(200)
            until("connected")
            time.sleep(0.1)
            deadline = time.time() + 10
            while c6.requests.count(282) == n and time.time() < deadline:
                time.sleep(0.1)
            assert c6.requests.count(282) == n + 1
            until("connected")

            # the C6 was restarted: set up again, connect to the saved network
            c6.requests.clear()
            c6.event(769, b"")
            deadline = time.time() + 10
            while 282 not in c6.requests and time.time() < deadline:
                time.sleep(0.1)
            assert 278 in c6.requests and 282 in c6.requests, c6.requests
            until("connected")

            # restart of the daemon: automatic connection
            p.terminate()
            assert p.wait(10) == 0
            assert c6.requests[-1] == 283
            p = start()
            time.sleep(0.5)
            until("connected")

            # an open network, then back with the saved password
            assert 'connected "open"' in run("connect", "open")
            assert f'connected "{CAFE}"' in run("connect", CAFE)
            assert run("disconnect") == "idle\n"
            time.sleep(1.5)
            assert run() == "idle\n", "must stay disconnected"
            run("forget", CAFE)
            assert "caf" not in conf.read_text() and "open" in conf.read_text()

            p.terminate()
            assert p.wait(10) == 0
            log = (d / "log").read_text()
            assert "ERROR" not in log and GOOD_PASS not in log, log
        finally:
            if p.poll() is None:
                p.kill()
    print("wifid tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
