#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Rebuild the ESP32-P4 rev3.x SPL + U-Boot proper used by M5Stack CoreP4X.
#
# The released esp32-s31-linux-firmware P4 boot binaries (fw-v0.3.2) only
# support ESP32-P4 rev1.3 (elf2image --min/max-rev-full 103). CoreP4X ships
# ESP32-P4NRW32X rev v3.x, so the SPL is rebuilt from the same pinned U-Boot
# with 0001-esp32p4-rev3-corep4x.patch applied:
#   - accept wafer major 3 instead of hard-rejecting non-1.3 silicon
#   - v3 HP SRAM layout: L2 cache (256 KiB) at the bottom of HP SRAM, firmware
#     window moved to 0x4ff40000 (U-Boot proper) / 0x4ff6b000 (SPL)
#   - SPL/U-Boot console mirrored to USB-Serial-JTAG (CoreP4X USB-C)
#
# Usage: build-firmware.sh [workdir]
#   Outputs spl-p4-200.bin and uboot-p4.bin next to this script.
# Environment: CROSS (riscv32 toolchain prefix), JOBS
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
SRC_DIR=$(cd "$HERE/../../.." && pwd)
WORK=${1:-$SRC_DIR/cache/p4-firmware-src}
UBOOT_URL=https://github.com/GrieferPig/u-boot-esp32-s31.git
# u-boot-esp32-s31 commit pinned by esp32-s31-linux-firmware b0bc965 (fw-v0.3.2)
UBOOT_REV=23252746481dff36c9943a8fb114f082e69e3566
CROSS=${CROSS:-$SRC_DIR/out-corep4x/host/bin/riscv32-esp-linux-musl-}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}
UB=$WORK/u-boot-esp32-s31
OUT=$WORK/build
VENV=$WORK/venv

command -v "${CROSS}gcc" >/dev/null || {
	echo "ERROR: ${CROSS}gcc not found; build the Buildroot toolchain first (make -C src image)" >&2
	exit 1
}
command -v esptool >/dev/null || { echo "ERROR: esptool not found" >&2; exit 1; }

mkdir -p "$WORK"
if [ ! -d "$UB/.git" ]; then
	git init -q "$UB"
	git -C "$UB" remote add origin "$UBOOT_URL"
fi
git -C "$UB" fetch -q --depth 1 origin "$UBOOT_REV"
git -C "$UB" checkout -q -f "$UBOOT_REV"
git -C "$UB" clean -q -fdx
git -C "$UB" apply "$HERE/0001-esp32p4-rev3-corep4x.patch"

# binman needs pylibfdt; SWIG >= 4.3 breaks this U-Boot's libfdt.i.
# Reproducible version strings: no build-host time or timezone in the binaries.
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$UB" log -1 --format=%ct HEAD)}"
export TZ=UTC
if [ ! -x "$VENV/bin/swig" ]; then
	python3 -m venv "$VENV"
	"$VENV/bin/pip" install -q --only-binary=:all: "swig==4.2.1"
	"$VENV/bin/pip" install -q "setuptools<81"
fi
export PATH="$VENV/bin:$PATH"

rm -rf "$OUT"
mkdir -p "$OUT"
make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" espressif_esp32p4_defconfig
"$UB/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" \
	"$UB/board/espressif/esp32p4/psram200.config" \
	"$UB/board/espressif/esp32p4/rev3.config" >/dev/null
make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" olddefconfig
make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" \
	PYTHON="$VENV/bin/python3" PYTHON3="$VENV/bin/python3" -j"$JOBS"

entry=$("${CROSS}nm" "$OUT/spl/u-boot-spl" | awk '$3 == "_start" {print "0x" $1}')
proper=$("${CROSS}nm" "$OUT/u-boot" | awk '$3 == "_start" {print "0x" $1}')
[ "$entry" = 0x4ff6b000 ] || { echo "ERROR: SPL _start $entry != 0x4ff6b000" >&2; exit 1; }
[ "$proper" = 0x4ff40000 ] || { echo "ERROR: U-Boot _start $proper != 0x4ff40000" >&2; exit 1; }

"${CROSS}objcopy" -I binary -O elf32-littleriscv -B riscv \
	"$OUT/spl/u-boot-spl-dtb.bin" "$OUT/p4-spl-payload.elf"
"${CROSS}objcopy" --change-section-address ".data=$entry" \
	--set-start "$entry" "$OUT/p4-spl-payload.elf" "$OUT/p4-spl-rom.elf"
# ESP32-P4 v3.x only (ECO5+ mask ROM, v3 SRAM layout).
esptool --chip esp32p4 elf2image --flash-mode dio --flash-freq 40m \
	--flash-size 16MB --min-rev-full 300 --max-rev-full 399 \
	--output "$OUT/spl-p4-200.bin" "$OUT/p4-spl-rom.elf" >/dev/null

cp "$OUT/spl-p4-200.bin" "$HERE/spl-p4-200.bin"
cp "$OUT/u-boot.bin" "$HERE/uboot-p4.bin"
ls -l "$HERE/spl-p4-200.bin" "$HERE/uboot-p4.bin"
