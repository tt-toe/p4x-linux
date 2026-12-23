#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

images="$1"
board_dir="$(cd "$(dirname "$0")" && pwd)"
# CoreP4X copy of esp32-p4/pack-fit.py: the firmware SRAM window moved to
# 0x4ff40000 on ESP32-P4 rev3.x (see board/m5stack-corep4x/firmware/).
pack_fit="${board_dir}/pack-fit.py"
dtb="${images}/esp32p4-m5stack-corep4x-mmu.dtb"
# ESP32-P4 rev3.x SPL/U-Boot (CoreP4X = ESP32-P4NRW32X v3.x). The released
# p4-firmware package binaries in ${images} are rev1.3-only and are not used.
spl="${board_dir}/firmware/spl-p4-200.bin"
uboot="${board_dir}/firmware/uboot-p4.bin"

for f in "${dtb}" "${spl}" "${uboot}"; do
	if [ ! -f "${f}" ]; then
		printf 'ERROR: CoreP4X boot input not found: %s\n' "${f}" >&2
		exit 1
	fi
done

for linux in "${BUILD_DIR}"/linux-*/vmlinux; do
	[ -f "${linux}" ] || continue
	python3 "${board_dir}/check-flash-ram.py" "$(ls "${HOST_DIR}"/bin/riscv32*-objdump | head -n 1)" \
		"${linux}" "${linux%/vmlinux}/System.map"
done

out="${images}/fit-200/corep4x"
python3 "${pack_fit}" --mkimage "${HOST_DIR}/bin/mkimage" \
	--rootfs "${images}/rootfs.squashfs" \
	--sram-base 0x4ff40000 \
	"${spl}" "${uboot}" \
	"${images}/xipImage" "${dtb}" "${out}"

mv "${out}/p4_full_flash.bin" "${images}/p4-corep4x_full_flash.bin"
printf 'Built CoreP4X full flash image: %s/p4-corep4x_full_flash.bin\n' "${images}"
