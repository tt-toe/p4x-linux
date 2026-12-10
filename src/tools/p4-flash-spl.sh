#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Flash only the SPL (offset 0x2000) and capture the boot log.
set -eu
ROOT=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$ROOT/.." && pwd)
PORT=${PORT:-/dev/ttyACM0}
esptool --chip esp32p4 --port "$PORT" --baud 115200 --no-stub --after no-reset \
	write-flash 0x2000 "${1:-$SRC/cache/p4-firmware-src/build-dev/spl-p4-200.bin}" >/dev/null
python3 "$ROOT/p4-capture.py" "$PORT" "${SECS:-8}"
