#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Fetch the build inputs that are not redistributed in this repository:
#   1. Buildroot at the commit pinned by GrieferPig/esp32-s31-linux.
#   2. GrieferPig/esp32-s31-linux itself (the base BR2_EXTERNAL tree). That
#      repository has no license file, so this project does not ship a copy;
#      it is fetched from upstream at the tested commit instead.
set -eu

SRC_ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DEST="${1:-${SRC_ROOT}/buildroot}"
UPSTREAM_DEST="${2:-${SRC_ROOT}/../esp32-s31-linux-main}"
DL_DIR="${3:-${BR2_DL_DIR:-${SRC_ROOT}/cache/downloads/buildroot}}"
UPSTREAM_REPO="${UPSTREAM_REPO:-https://github.com/GrieferPig/esp32-s31-linux.git}"
UPSTREAM_REF="${UPSTREAM_REF:-de3b7536e83051db76c3de0bf18adc7009cf40b8}"
BUILDROOT_REPO="${BUILDROOT_REPO:-https://github.com/buildroot/buildroot.git}"
# Exact Buildroot commit pinned by GrieferPig/esp32-s31-linux (supports Linux 6.18 headers & GCC 15)
BUILDROOT_REF="${BUILDROOT_REF:-cb857ba4c87a93e5265a9e4a3f32071abf39e14a}"

fetch_ref() { # <dest> <repo> <ref>
	mkdir -p "$1"
	git -C "$1" init -q
	git -C "$1" remote add origin "$2"
	git -C "$1" fetch --depth 1 origin "$3"
	git -C "$1" checkout -q FETCH_HEAD
}

if [ -d "${UPSTREAM_DEST}/buildroot-external" ]; then
	printf 'esp32-s31-linux already present at %s\n' "${UPSTREAM_DEST}"
else
	printf 'Fetching esp32-s31-linux (%s) into %s...\n' "${UPSTREAM_REF}" "${UPSTREAM_DEST}"
	fetch_ref "${UPSTREAM_DEST}" "${UPSTREAM_REPO}" "${UPSTREAM_REF}"
fi

if [ -f "${DEST}/Makefile" ]; then
	printf 'Buildroot already present at %s\n' "${DEST}"
else
	printf 'Fetching Buildroot (%s) into %s...\n' "${BUILDROOT_REF}" "${DEST}"
	fetch_ref "${DEST}" "${BUILDROOT_REPO}" "${BUILDROOT_REF}"
	printf 'Buildroot ready at %s\n' "${DEST}"
fi

if [ "${SKIP_LINUX_FETCH:-0}" != "1" ]; then
	sh "${SRC_ROOT}/scripts/fetch-linux.sh" "${DL_DIR}"
fi
