#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

target_dir="$1"

# Delegate base ESP32-P4 rootfs cleanup to upstream post-build script.
if [ -n "${BR2_EXTERNAL_ESP32_S31_PATH:-}" ] && \
   [ -x "${BR2_EXTERNAL_ESP32_S31_PATH}/board/esp32-p4/post-build.sh" ]; then
	sh "${BR2_EXTERNAL_ESP32_S31_PATH}/board/esp32-p4/post-build.sh" "${target_dir}"
else
	rm -f "${target_dir}/etc/init.d/S40network" "${target_dir}/etc/init.d/S01seedrng"
	rm -rf "${target_dir}/tmp" "${target_dir}/run" "${target_dir}/var/log" "${target_dir}/var/tmp"
	mkdir -m 1777 "${target_dir}/tmp"
	mkdir -m 0755 "${target_dir}/run" "${target_dir}/var/log"
	ln -s /tmp "${target_dir}/var/tmp"
fi

chmod 0755 "${target_dir}/etc/init.d/S10corep4x" "${target_dir}/etc/init.d/S20microsd" \
	"${target_dir}/usr/bin/startx-corep4x" 2>/dev/null || true

# ALSA: keep only aplay/arecord/amixer in the 3 MiB SquashFS slot. Each ALSA
# tool is a static-pie copy of alsa-lib; drop the network server, the ncurses
# mixer and speaker-test with its sample WAVs (also when left over in target/).
rm -f "${target_dir}/usr/bin/aserver" "${target_dir}/usr/bin/alsamixer" \
	"${target_dir}/usr/bin/speaker-test"
rm -rf "${target_dir}/usr/share/sounds/alsa"
