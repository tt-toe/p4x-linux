#!/usr/bin/env python3
"""Check that p4_flash_ram() (esp32p4-flash.c) never leaves PSRAM.

It runs while the flash is busy: one call or constant in flash hangs the board.
usage: check-flash-ram.py OBJDUMP VMLINUX SYSTEM_MAP
"""
import re
import subprocess
import sys

objdump, vmlinux, system_map = sys.argv[1:]
syms = [(int(a, 16), n) for a, _, n in (l.split() for l in open(system_map))]
start = next((a for a, n in syms if n == "p4_flash_ram"), None)
if start is None:
    sys.exit("check-flash-ram: p4_flash_ram not found")
if not 0x48000000 <= start < 0x4A000000:
    sys.exit(f"check-flash-ram: p4_flash_ram is at {start:#x}, not in PSRAM")
end = min(a for a, _ in syms if a > start)
text = subprocess.run(
    [objdump, "-D", "-z", "-M", "no-aliases", "-j", ".data", f"--start-address={start:#x}",
     f"--stop-address={end:#x}", vmlinux],
    check=True, capture_output=True, text=True).stdout

count, bad, returns = 0, [], 0
padding, padded = 0, False  # a return may only follow the 128-byte gap
for line in text.splitlines():
    m = re.match(r"\s*([0-9a-f]+):\s+[0-9a-f]+\s+(\S+)\s*(.*)", line)
    if not m:
        continue
    count += 1
    op, args = m[2], m[3]
    if op in ("c.unimp", "unimp") or "0000 " in line.split(":", 1)[1][:9]:
        padding += 2
        continue
    if op == "fence.i":
        padded = padding >= 128
    elif op[0] in "bj" or op.startswith(("c.b", "c.j")) and op != "c.jr":
        padded = False
    padding = 0
    if op == "c.jr" and args.startswith("ra"):
        returns += 1
        if not padded:
            bad.append(line)
    elif op in ("auipc", "jalr", "c.jalr", "c.jr", "c.jal", "ecall", "ebreak", "c.ebreak"):
        bad.append(line)
    elif op in ("jal", "c.j") or op.startswith(("b", "c.b")):
        t = re.search(r"([0-9a-f]{8})\b(?: <|$)", args)
        if not t or not start <= int(t[1], 16) < end or args.startswith("ra,"):
            bad.append(line)
    elif op == "lui":
        value = int(args.split(",")[1].split()[0], 16) << 12
        if 0x40200000 <= value < 0x41000000:
            bad.append(line)
if count < 50 or not returns or bad:
    print("\n".join(bad), file=sys.stderr)
    sys.exit(f"check-flash-ram: FAILED ({count} instructions, {returns} returns)")
print(f"check-flash-ram: OK, {count} instructions at {start:#x}")

# Also verify esp32p4_lpram_sleep_stub (copied to LP SRAM 0x50109000) is
# completely position-independent with zero Flash/PSRAM/stack references.
pm_start = next((a for a, n in syms if n == "esp32p4_lpram_sleep_stub"), None)
pm_end = next((a for a, n in syms if n == "esp32p4_lpram_sleep_stub_end"), None)
if pm_start is not None:
    if pm_end is None or pm_end <= pm_start or pm_end - pm_start > 1024:
        sys.exit("check-flash-ram: invalid esp32p4_lpram_sleep_stub bounds")
    pm_text = subprocess.run(
        [objdump, "-D", "-z", "-M", "no-aliases", "-j", ".text",
         f"--start-address={pm_start:#x}", f"--stop-address={pm_end:#x}", vmlinux],
        check=True, capture_output=True, text=True).stdout
    pm_bad, pm_cnt = [], 0
    for line in pm_text.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\s+[0-9a-f]+\s+(\S+)\s*(.*)", line)
        if not m:
            continue
        pm_cnt += 1
        op, args = m[2], m[3]
        if op == "c.jr" and args.startswith("ra"):
            continue
        if op in ("auipc", "jalr", "c.jalr", "c.jr", "c.jal", "ecall", "ebreak", "c.ebreak"):
            pm_bad.append(line)
        elif op in ("jal", "c.j") or op.startswith(("b", "c.b")):
            t = re.search(r"([0-9a-f]{8})\b(?: <|$)", args)
            if not t or not pm_start <= int(t[1], 16) < pm_end or args.startswith("ra,"):
                pm_bad.append(line)
        elif op == "lui":
            val = int(args.split(",")[1].split()[0], 16) << 12
            if 0x40000000 <= val < 0x4c000000:
                pm_bad.append(line)
        elif "sp)" in args:
            pm_bad.append(line)
    if pm_cnt < 10 or pm_bad:
        print("\n".join(pm_bad), file=sys.stderr)
        sys.exit(f"check-flash-ram: esp32p4_lpram_sleep_stub FAILED ({pm_cnt} insns)")
    print(f"check-flash-ram: esp32p4_lpram_sleep_stub OK, {pm_cnt} insns ({pm_end - pm_start} bytes)")
