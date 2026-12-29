#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Pre-fetch the pinned Linux kernel source into BR2_DL_DIR/linux/<sha>.tar.gz
# using shallow git fetch + git archive.
#
# Why: Buildroot's BR2_LINUX_KERNEL_CUSTOM_TARBALL downloads the ~256 MiB
# tarball from GitHub's codeload.github.com, which aggressively returns HTTP
# 429 Too Many Requests for anonymous archive requests. Buildroot's
# BR2_LINUX_KERNEL_CUSTOM_GIT avoids codeload, but clones the entire multi-GB
# kernel history. Shallow `git fetch --depth 1` + `git archive` uses GitHub's
# git smart-HTTP endpoint while keeping the download size ~250 MiB and
# remaining 100% compatible with BR2_LINUX_KERNEL_CUSTOM_TARBALL caches.
set -eu

SRC_ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DL_DIR="${1:-${BR2_DL_DIR:-${SRC_ROOT}/cache/downloads/buildroot}}"
DEFCONFIG="${SRC_ROOT}/configs/corep4x_defconfig"

URL="$(sed -n 's/^BR2_LINUX_KERNEL_CUSTOM_TARBALL_LOCATION="\(.*\)"$/\1/p' "${DEFCONFIG}" | head -n 1)"
if [ -z "${URL}" ]; then
	printf 'fetch-linux: BR2_LINUX_KERNEL_CUSTOM_TARBALL_LOCATION not found in %s\n' "${DEFCONFIG}" >&2
	exit 1
fi

case "${URL}" in
	https://github.com/*/*/archive/*.tar.gz) ;;
	*)
		printf 'fetch-linux: non-GitHub-archive URL (%s), leaving download to Buildroot\n' "${URL}"
		exit 0
		;;
esac

REPO_BASE="${URL%/archive/*}"
REPO_NAME="${REPO_BASE##*/}"
TARBALL="${URL##*/}"
SHA="${TARBALL%.tar.gz}"
OUT_DIR="${DL_DIR}/linux"
OUT_FILE="${OUT_DIR}/${TARBALL}"

if [ -s "${OUT_FILE}" ]; then
	printf 'Linux kernel tarball already cached at %s\n' "${OUT_FILE}"
	exit 0
fi

mkdir -p "${OUT_DIR}"
TMP_DIR="$(mktemp -d "${OUT_DIR}/.fetch-linux.XXXXXX")"
cleanup() {
	rm -rf "${TMP_DIR}"
}
trap cleanup EXIT INT TERM

mkdir -p "${TMP_DIR}/repo"
git -C "${TMP_DIR}/repo" init -q
git -C "${TMP_DIR}/repo" remote add origin "${REPO_BASE}.git"

printf 'Pre-fetching Linux kernel (%s) via shallow git into %s...\n' "${SHA}" "${OUT_FILE}"
attempt=1
max_attempts=3
while :; do
	if git -C "${TMP_DIR}/repo" fetch --depth 1 origin "${SHA}"; then
		break
	fi
	if [ "${attempt}" -ge "${max_attempts}" ]; then
		printf 'fetch-linux: git fetch failed after %d attempts\n' "${max_attempts}" >&2
		exit 1
	fi
	delay=$((attempt * 15))
	printf 'fetch-linux: attempt %d failed, retrying in %ds...\n' "${attempt}" "${delay}" >&2
	sleep "${delay}"
	attempt=$((attempt + 1))
done

git -C "${TMP_DIR}/repo" archive \
	--format=tar.gz \
	--prefix="${REPO_NAME}-${SHA}/" \
	-o "${TMP_DIR}/${TARBALL}" \
	FETCH_HEAD

mv -f "${TMP_DIR}/${TARBALL}" "${OUT_FILE}"
printf 'Linux kernel tarball ready at %s\n' "${OUT_FILE}"
