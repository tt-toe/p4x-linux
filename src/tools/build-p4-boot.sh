#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build ESP32-P4 SPL + U-Boot proper (CoreP4X / rev v3.x port) with the
# Buildroot CoreP4X toolchain, and produce ROM-bootable spl-p4-200.bin.
# Incremental developer build of the tree prepared by
# board/m5stack-corep4x/firmware/build-firmware.sh (run that once first; it
# resets the tree, so do not rerun it while you have unsaved U-Boot edits).
set -eu
SRC=$(cd "$(dirname "$0")/.." && pwd)
WORK="${WORK:-$SRC/cache/p4-firmware-src}"
UB="$WORK/u-boot-esp32-s31"
VENV="$WORK/venv"
OUT="${OUT:-$WORK/build-dev}"
CROSS="${CROSS:-$SRC/out-corep4x/host/bin/riscv32-esp-linux-musl-}"
[ -d "$UB/.git" ] || { echo "ERROR: $UB missing; run board/m5stack-corep4x/firmware/build-firmware.sh first" >&2; exit 1; }
MINREV="${MINREV:-300}"
MAXREV="${MAXREV:-399}"
JOBS=$(nproc)
export PATH="$VENV/bin:$PATH"
mkdir -p "$OUT"
# Reproducible version strings: no build-host time or timezone in the binaries.
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$UB" log -1 --format=%ct HEAD)}"
export TZ=UTC
if [ ! -f "$OUT/.config" ] || [ "$UB/configs/espressif_esp32p4_defconfig" -nt "$OUT/.config" ] || [ "$UB/board/espressif/esp32p4/rev3.config" -nt "$OUT/.config" ]; then
	make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" espressif_esp32p4_defconfig
	"$UB/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" \
		"$UB/board/espressif/esp32p4/psram200.config" \
		"$UB/board/espressif/esp32p4/rev3.config" >/dev/null
	make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" olddefconfig
fi
make -s -C "$UB" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" PYTHON="$VENV/bin/python3" PYTHON3="$VENV/bin/python3" -j"$JOBS"
ENTRY=$("${CROSS}nm" "$OUT/spl/u-boot-spl" | awk '$3 == "_start" {print "0x" $1}')
"${CROSS}objcopy" -I binary -O elf32-littleriscv -B riscv \
	"$OUT/spl/u-boot-spl-dtb.bin" "$OUT/p4-spl-payload.elf"
"${CROSS}objcopy" --change-section-address ".data=$ENTRY" \
	--set-start "$ENTRY" "$OUT/p4-spl-payload.elf" "$OUT/p4-spl-rom.elf"
esptool --chip esp32p4 elf2image --flash-mode dio --flash-freq 40m \
	--flash-size 16MB --min-rev-full "$MINREV" --max-rev-full "$MAXREV" \
	--output "$OUT/spl-p4-200.bin" "$OUT/p4-spl-rom.elf" >/dev/null
ls -l "$OUT/spl-p4-200.bin" "$OUT/u-boot.bin"
