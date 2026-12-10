#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Repack the CoreP4X flash image from the bundled SPL/U-Boot + src/out-corep4x images,
# flash only the changed slices and capture the boot log.
#   KERNEL=1  also flash the xipImage slot (0x200000..0xB00000)
#   ROOTFS=1  also flash the rootfs slot (0xC00000..0xF00000)
#   DTB=path  override the DTB, XIP=path override the kernel
set -eu
ROOT=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$ROOT/.." && pwd)
I=$SRC/out-corep4x/images
F=$SRC/board/m5stack-corep4x/firmware
T=$SRC/out-corep4x/p4-flash
PORT=${PORT:-/dev/ttyACM0}
mkdir -p "$T"
PATH="$SRC/out-corep4x/host/bin:$PATH" python3 "$SRC/board/m5stack-corep4x/pack-fit.py" \
	--mkimage "$SRC/out-corep4x/host/bin/mkimage" --rootfs "$I/rootfs.squashfs" \
	"$F/spl-p4-200.bin" "$F/uboot-p4.bin" "${XIP:-$I/xipImage}" "${DTB:-$I/esp32p4-m5stack-corep4x-mmu.dtb}" "$T"
python3 - "$T" "${KERNEL:-0}" "${ROOTFS:-0}" <<'PY'
import sys
t, kernel, rootfs = sys.argv[1], sys.argv[2] == "1", sys.argv[3] == "1"
d = open(t + "/p4_full_flash.bin", "rb").read()
sl = [(0x2000, 0xF0000), (0xF0000, 0x200000), (0xB00000, 0xB10000)]
if kernel: sl.append((0x200000, 0xB00000))
if rootfs: sl.append((0xC00000, 0xF00000))
with open(t + "/slices.txt", "w") as f:
    for a, b in sl:
        n = f"{t}/slice-{a:06x}.bin"
        chunk = d[a:b].rstrip(b"\xff")
        chunk += b"\xff" * (-len(chunk) % 4096)
        open(n, "wb").write(chunk or b"\xff" * 4096)
        f.write(f"0x{a:x} {n}\n")
PY
esptool --chip esp32p4 --port "$PORT" --baud 115200 --no-stub --after no-reset \
	write-flash $(cat "$T/slices.txt") >/dev/null
python3 "$ROOT/p4-capture.py" "$PORT" "${SECS:-15}"
