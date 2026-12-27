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

# The microsd service mounts the card here; the SquashFS root is read-only at runtime.
mkdir -p "${target_dir}/mnt/sd"

chmod 0755 "${target_dir}/usr/bin/startx-corep4x"
chmod 0755 "${target_dir}/usr/sbin/corep4x-data-setup" "${target_dir}/usr/sbin/corep4x-flash"

# OpenRC replaces the BusyBox rcS/rcK scripts (docs/08). These are the
# defaults; rc-update on the board stores changes on the flash. "x11" is stacked on "default".
rm -f "${target_dir}"/etc/init.d/S[0-9][0-9]* "${target_dir}/etc/init.d/rcS" \
	"${target_dir}/etc/init.d/rcK"
rm -rf "${target_dir}/etc/runlevels"
runlevel() {
	level="${target_dir}/etc/runlevels/$1"
	shift
	mkdir -p "${level}"
	for svc in "$@"; do
		if [ ! -f "${target_dir}/etc/init.d/${svc}" ]; then
			echo "ERROR: no init script for service ${svc}" >&2
			exit 1
		fi
		chmod 0755 "${target_dir}/etc/init.d/${svc}"
		ln -s "/etc/init.d/${svc}" "${level}/${svc}"
	done
}
runlevel sysinit
runlevel boot hostname corep4x
runlevel default syslogd microsd data wifi sleepd sshd
[ -L "${target_dir}/etc/dropbear" ] && rm -f "${target_dir}/etc/dropbear"
mkdir -p "${target_dir}/data" "${target_dir}/flash" "${target_dir}/home" \
	"${target_dir}/etc/dropbear"
chmod 0700 "${target_dir}/etc/dropbear"
for b in sftp amixer aplay arecord; do
	ln -sf "/mnt/sd/usr/bin/${b}" "${target_dir}/usr/bin/${b}"
done
mkdir -p "${target_dir}/usr/share"
ln -sf /mnt/sd/usr/share/alsa "${target_dir}/usr/share/alsa"
runlevel x11 x11
runlevel shutdown killprocs
ln -s ../default "${target_dir}/etc/runlevels/x11/default"

# ALSA: keep only aplay/arecord/amixer in the 3 MiB SquashFS slot. Each ALSA
# tool is a static-pie copy of alsa-lib; drop the network server, the ncurses
# mixer and speaker-test with its sample WAVs (also when left over in target/).
rm -f "${target_dir}/usr/bin/aserver" "${target_dir}/usr/bin/alsamixer" \
	"${target_dir}/usr/bin/speaker-test"
rm -rf "${target_dir}/usr/share/sounds/alsa"
