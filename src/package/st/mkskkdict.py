#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Convert SKK-JISYO.* to the block-indexed UTF-8 file that skk.c reads.

usage: iconv -f EUC-JISX0213 -t UTF-8 SKK-JISYO.L > IN; mkskkdict.py IN OUTPUT
(the host Python of Buildroot has no Japanese codecs)

A lookup reads the index and one block of about 16 KiB, so the file can stay on
the microSD card. Annotations, numeric (#) entries and Lisp candidates are dropped.
"""

import sys

BLOCK = 16 * 1024


def convert(raw: bytes) -> bytes:
    entries: dict[bytes, list[str]] = {}
    for line in raw.decode().splitlines():
        if line.startswith(";") or " /" not in line:
            continue
        key, rest = line.split(" /", 1)
        if "#" in key or " " in key:
            continue
        words = entries.setdefault(key.encode(), [])
        for word in rest.split("/"):
            word = word.split(";", 1)[0]
            if word and word[0] not in "([]" and word not in words:
                words.append(word)

    blocks: list[tuple[bytes, bytearray]] = []
    for key in sorted(entries):
        if not entries[key]:
            continue
        line = key + b" /" + "/".join(entries[key]).encode() + b"/\n"
        if not blocks or len(blocks[-1][1]) + len(line) > BLOCK:
            blocks.append((key, bytearray()))
        blocks[-1][1].extend(line)

    # The offsets are part of the index: repeat until its length settles.
    size = 0
    while True:
        head = b"SKKIDX1 %d\n" % size
        pos = len(head) + size
        index = bytearray()
        for key, data in blocks:
            index += b"%d %s\n" % (pos, key)
            pos += len(data)
        index += b"%d\n" % pos
        if len(index) == size:
            return head + bytes(index) + b"".join(bytes(d) for _, d in blocks)
        size = len(index)


def main() -> None:
    with open(sys.argv[1], "rb") as f:
        data = convert(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(data)


if __name__ == "__main__":
    main()
