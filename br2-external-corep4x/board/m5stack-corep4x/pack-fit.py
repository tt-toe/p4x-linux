#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pack a standard fixed-position external-data FIT plus the SquashFS rootfs
into a compact CoreP4X flash image.
No IDF loader/app is installed. No flash device or network is accessed.

Layout: SPL 0x2000, FIT header 0xf0000, U-Boot 0x100000, DTB 0x1f0000,
XIP kernel 0x200000, then the rootfs on the next 64 KiB boundary after the
kernel. The rootfs offset is written into the packed DTB's rootfs MTD node,
and the image ends at the rootfs instead of being padded to 16 MiB.

M5Stack CoreP4X copy of esp32-s31-linux-main/.../esp32-p4/pack-fit.py.
ESP32-P4 v3.x moves the firmware SRAM window (U-Boot proper + SPL) from
0x4ff00000 to 0x4ff40000 because the v3 L2 cache sits at the bottom of HP
SRAM; --sram-base selects the window (default: v3.x).
"""

import argparse
import hashlib
import struct
import subprocess
import tempfile
from pathlib import Path


def run(*cmd):
    return subprocess.check_output([str(x) for x in cmd], text=True).strip()


p = argparse.ArgumentParser()
for key in ("spl", "uboot", "linux", "dtb", "out"):
    p.add_argument(key, type=Path)
p.add_argument("--mkimage", default="mkimage")
p.add_argument("--rootfs", required=True, type=Path)
p.add_argument("--sram-base", type=lambda s: int(s, 0), default=0x4FF40000,
               help="firmware SRAM window (0x4ff00000 rev1.x, 0x4ff40000 rev3.x)")
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
spl_base = a.sram_base + 0x2B000
fit_off = 0xF0000
flash_win = 0x40000000
# Offsets and limits must match board/espressif/esp32p4/psram-handoff.h.
devices = [
    ("uboot", a.uboot, "standalone", "u-boot", 0x100000, a.sram_base, 0x2B000),
    ("linux", a.linux, "kernel", "linux", 0x200000, 0x40200000, 0xA00000),
    ("dtb", a.dtb, "flat_dt", "linux", 0x1F0000, 0x401F0000, 0x10000),
]
spl = a.spl.read_bytes()
if not (
    32 < len(spl) <= fit_off - 0x2000
    and spl[:2] == b"\xe9\x01"
    and struct.unpack_from("<I", spl, 4)[0] == spl_base
    and struct.unpack_from("<H", spl, 12)[0] == 0x12
):
    p.error("expected direct ROM -> P4 U-Boot single-segment SPL")
addr, n = struct.unpack_from("<II", spl, 24)
if addr != spl_base or not 0 < n < 0xB000 or n > len(spl) - 33:
    p.error("SPL segment lies outside its reserved SRAM or ESP image")
# physmap rounds the MTD window down to a power of two, so the DT describes the
# smallest one that holds the image. The window must end before the writable
# last 4 MiB of the flash (mtd "config"), or that driver cannot claim them.
rootfs_node, rootfs_limit, config_off = "/rootfs@40c00000", 0x300000, 0xC00000
rootfs = a.rootfs.read_bytes()
rootfs_window = 1 << max(20, (len(rootfs) - 1).bit_length())
if (
    len(rootfs) < 96
    or len(rootfs) > rootfs_limit
    or rootfs[:4] != b"hsqs"
):
    p.error("expected a SquashFS image fitting the 3 MiB rootfs slot")
if not 96 <= struct.unpack_from("<Q", rootfs, 40)[0] <= len(rootfs):
    p.error("invalid SquashFS bytes-used field")
with tempfile.TemporaryDirectory(dir=out) as td:
    t = Path(td)
    nodes = []
    stored = {}
    for name, path, kind, osname, off, dest, limit in devices:
        payload = path.read_bytes()
        if name == "linux":
            if len(payload) < 64 or payload[56:60] != b"RSC\x05":
                p.error("expected a RISC-V Linux xipImage")
            if struct.unpack_from("<Q", payload, 16)[0] != len(payload):
                p.error("XIP Image header must describe the exact NOR payload")
        if not 64 <= len(payload) <= limit:
            p.error(
                f"{name} outside board slot "
                f"({len(payload)} bytes, limit {limit})"
            )
        if name == "linux":
            kernel_end = 0x200000 + len(payload)
            rootfs_off = (kernel_end + 0xFFFF) & ~0xFFFF
            if rootfs_off + rootfs_window > config_off:
                p.error(
                    f"rootfs window 0x{rootfs_off:x}+0x{rootfs_window:x} "
                    f"reaches the config partition at 0x{config_off:x}"
                )
        if name == "dtb":
            (t / "dtb.bin").write_bytes(payload)
            run("fdtput", "-t", "x", t / "dtb.bin", rootfs_node, "reg",
                f"{flash_win + rootfs_off:x}", f"{rootfs_window:x}")
            payload = (t / "dtb.bin").read_bytes()
            if not 64 <= len(payload) <= limit:
                p.error(f"patched dtb exceeds {limit} bytes")
        stored[name] = payload
        (t / (name + ".bin")).write_bytes(payload)
        entry = "" if name == "dtb" else f"entry = <0x{dest:x}>;"
        nodes.append(
            f'{name} {{ description = "{name}"; '
            f'data = /incbin/("{name}.bin");\n'
            f'            type = "{kind}"; arch = "riscv"; '
            f'os = "{osname}"; compression = "none";\n'
            f'            load = <0x{dest:x}>; {entry} '
            'hash-1 { algo = "sha256"; }; };'
        )

    its = t / "p4.its"
    its.write_text(
        '/dts-v1/; / { description = "ESP32-P4 native MMU Linux (M5Stack CoreP4X)"; '
        "#address-cells = <1>; images {\n"
        + "\n".join(nodes)
        + '\n}; configurations { default = "p4"; p4 { firmware = "uboot"; '
        'kernel = "linux"; fdt = "dtb"; }; }; };\n'
    )
    compact = t / "compact.itb"
    run(a.mkimage, "-f", its, "-E", "-p", "0x1000", compact)
    original = compact.read_bytes()
    hsize = struct.unpack_from(">I", original, 4)[0]
    hdr = t / "manifest.dtb"
    hdr.write_bytes(original[:hsize])
    for name, path, kind, osname, off, dest, limit in devices:
        node = "/images/" + name
        position = int(
            run("fdtget", "-t", "x", hdr, node, "data-position"), 16
        )
        size = int(run("fdtget", "-t", "x", hdr, node, "data-size"), 16)
        payload = stored[name]
        digest = hashlib.sha256(payload).digest()
        hashed = bytes(
            int(b, 16)
            for b in run(
                "fdtget", "-t", "bx", hdr, node + "/hash-1", "value"
            ).split()
        )
        if (
            hashed != digest
            or size != len(payload)
            or original[position : position + size] != payload
        ):
            raise ValueError(f"mkimage data/hash mismatch: {name}")
        run(
            "fdtput",
            "-t",
            "x",
            hdr,
            node,
            "data-position",
            f"{off - fit_off:x}",
        )
    header = hdr.read_bytes()
    if len(header) > 65536:
        raise ValueError("oversized FIT header")
    end = max(off + len(stored[name]) for name, _, _, _, off, _, _ in devices)
    fit = bytearray(b"\xff" * (end - fit_off))
    fit[: len(header)] = header
    image_end = rootfs_off + len(rootfs)
    image_end += -image_end % 0x1000
    if image_end > 0xC00000:  # the "config" MTD partition starts here
        raise ValueError(f"image end 0x{image_end:x} reaches the config area at 0xc00000")
    flash = bytearray(b"\xff" * image_end)
    flash[0x2000 : 0x2000 + len(spl)] = spl
    for name, _, _, _, off, _, _ in devices:
        payload = stored[name]
        fit[off - fit_off : off - fit_off + len(payload)] = payload
    flash[fit_off:end] = fit
    flash[rootfs_off : rootfs_off + len(rootfs)] = rootfs
    (out / "p4-fit-header.dtb").write_bytes(header)
    (out / "p4-fit-linux.bin").write_bytes(stored["linux"])
    (out / "p4.itb").write_bytes(fit)
    (out / "p4_full_flash.bin").write_bytes(flash)
    (out / "p4-layout.txt").write_text(
        f"rootfs 0x{rootfs_off:x}\nend 0x{image_end:x}\n"
    )
    print(
        f"kernel 0x200000..0x{kernel_end:x}, rootfs 0x{rootfs_off:x}, "
        f"image {image_end} bytes"
    )
