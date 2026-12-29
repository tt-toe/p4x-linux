#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

images="$1"
ext4="${images}/rootfs.ext4"
img="${images}/p4-corep4x_microsd.img"

if [ ! -f "${ext4}" ]; then
	printf 'ERROR: rootfs.ext4 not found: %s\n' "${ext4}" >&2
	exit 1
fi

python3 - "${ext4}" "${img}" <<'PY'
import os
import struct
import sys

ext4_path, img_path = sys.argv[1], sys.argv[2]
sector_size = 512
part_start_lba = 2048  # 1 MiB aligned
ext4_size = os.path.getsize(ext4_path)
part_sectors = (ext4_size + sector_size - 1) // sector_size
total_bytes = (part_start_lba + part_sectors) * sector_size

mbr = bytearray(sector_size)
# Partition 1: active=0x00, CHS=dummy, type=0x83 (Linux), start LBA, sector count
struct.pack_into(
    "<BBBBBBBBII",
    mbr,
    446,
    0x00, 0xFE, 0xFF, 0xFF,
    0x83, 0xFE, 0xFF, 0xFF,
    part_start_lba,
    part_sectors,
)
mbr[510] = 0x55
mbr[511] = 0xAA

with open(img_path, "wb") as out:
    out.write(mbr)
    out.seek(part_start_lba * sector_size)
    with open(ext4_path, "rb") as src:
        while True:
            chunk = src.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
    out.truncate(total_bytes)

print(f"Built CoreP4X MicroSD image: {img_path} ({total_bytes // (1024 * 1024)} MiB)")
PY
