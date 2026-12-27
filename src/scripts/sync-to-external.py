#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synchronize raw sources in src/ into patch-based br2-external-corep4x/.

Usage:
  python3 src/scripts/sync-to-external.py          # write/update br2-external-corep4x/
  python3 src/scripts/sync-to-external.py --check  # verify exact byte-for-byte sync
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"
EXT = ROOT / "br2-external-corep4x"


@dataclass(frozen=True)
class PatchSpec:
    patch_name: str
    subject: str
    description: str
    new_files: tuple[tuple[str, str], ...]  # (src_rel_path, kernel_rel_path)
    kconfig_path: str | None = None
    kconfig_anchor: str | None = None
    kconfig_addition: str | None = None
    makefile_path: str | None = None
    makefile_addition: str | None = None


PATCH_SPECS: tuple[PatchSpec, ...] = (
    PatchSpec(
        patch_name="0001-gpio-pwm-m5ioe1.patch",
        subject="gpio/pwm: add M5Stack M5IOE1 (PY32) I2C expander driver",
        description=(
            "Add Linux 6.18 GPIO + PWM driver for the M5Stack M5IOE1 (PY32L020)\n"
            "I2C expander used on CoreP4X for LCD power/reset/backlight PWM,\n"
            "touch reset, audio/speaker power, USB host VBUS, and L3B rail control.\n"
        ),
        new_files=(("drivers/gpio/gpio-m5ioe1.c", "drivers/gpio/gpio-m5ioe1.c"),),
        kconfig_path="drivers/gpio/Kconfig",
        kconfig_anchor="endmenu",
        kconfig_addition=(
            'config GPIO_M5IOE1\n'
            '\ttristate "M5Stack M5IOE1 (PY32) I2C GPIO and PWM expander"\n'
            '\tdepends on I2C\n'
            '\tselect PWM\n'
            '\thelp\n'
            '\t  Support for the M5Stack M5IOE1 I2C GPIO/PWM expander found on\n'
            '\t  M5Stack CoreP4X.\n'
        ),
        makefile_path="drivers/gpio/Makefile",
        makefile_addition="obj-$(CONFIG_GPIO_M5IOE1)\t\t+= gpio-m5ioe1.o\n",
    ),
    PatchSpec(
        patch_name="0002-mfd-poweroff-m5pm1.patch",
        subject="mfd: add M5Stack M5PM1 PMIC and sys-off driver",
        description=(
            "Add Linux 6.18 I2C driver for the M5Stack M5PM1 PMIC at 0x6e on\n"
            "CoreP4X, providing safe shutdown/reboot handlers via SYS_CMD (0x0c)\n"
            "and battery/VIN voltage reporting.\n"
        ),
        new_files=(("drivers/mfd/m5pm1-pmic.c", "drivers/mfd/m5pm1-pmic.c"),),
        kconfig_path="drivers/mfd/Kconfig",
        kconfig_anchor="endmenu",
        kconfig_addition=(
            'config MFD_M5PM1\n'
            '\ttristate "M5Stack M5PM1 PMIC support"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for the M5Stack M5PM1 power management controller on\n'
            '\t  M5Stack CoreP4X.\n'
        ),
        makefile_path="drivers/mfd/Makefile",
        makefile_addition="obj-$(CONFIG_MFD_M5PM1)\t\t+= m5pm1-pmic.o\n",
    ),
    PatchSpec(
        patch_name="0003-input-keyboard-faces3-kbd.patch",
        subject="input: keyboard: add M5Stack Faces Keyboard3 (A003-V3) Direct-mode driver",
        description=(
            "Add Linux 6.18 I2C keyboard driver for M5Stack Faces Keyboard3\n"
            "(SKU A003-V3, FW v03, I2C 0x08) connected via Faces Bottom3 on\n"
            "CoreP4X M5-Bus. Adapted from m5stack-tab5-linux tab5-kbd.c to use\n"
            "Direct-mode 10-byte raw matrix packets with hotplug, modifier state\n"
            "machine, LED feedback, and IRQ/polling support.\n"
        ),
        new_files=(("drivers/input/keyboard/faces3-kbd.c", "drivers/input/keyboard/faces3-kbd.c"),),
        kconfig_path="drivers/input/keyboard/Kconfig",
        kconfig_anchor="endif",
        kconfig_addition=(
            'config KEYBOARD_FACES3\n'
            '\ttristate "M5Stack Faces Keyboard3 (A003-V3) I2C keyboard"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for the M5Stack Faces Keyboard3 (A003-V3) STM32 I2C\n'
            '\t  keyboard module in Direct raw-matrix mode.\n'
        ),
        makefile_path="drivers/input/keyboard/Makefile",
        makefile_addition="obj-$(CONFIG_KEYBOARD_FACES3)\t\t+= faces3-kbd.o\n",
    ),
    PatchSpec(
        patch_name="0004-video-fbdev-esp32p4-st7102.patch",
        subject="video: fbdev: add CoreP4X ST7102 480x480 MIPI-DSI panel profile",
        description=(
            "Add the ST7102 480x480 2-lane MIPI-DSI panel initialization table\n"
            "and timing profile header for M5Stack CoreP4X, along with dcache\n"
            "writeback helper definitions adapted from m5stack-tab5-linux.\n"
        ),
        new_files=(("drivers/video/fbdev/esp32p4-dsi-st7102.h", "drivers/video/fbdev/esp32p4-dsi-st7102.h"),),
    ),
    PatchSpec(
        patch_name="0005-input-touchscreen-cst3530.patch",
        subject="input: touchscreen: add Hynitron CST3530 I2C multitouch driver",
        description=(
            "Add Linux 6.18 I2C multitouch driver for the CST3530 controller\n"
            "(0x58, 480x480, up to 5 points) on M5Stack CoreP4X, adapted from\n"
            "m5stack-tab5-linux touchscreen driver structure.\n"
        ),
        new_files=(("drivers/input/touchscreen/cst3530.c", "drivers/input/touchscreen/cst3530.c"),),
        kconfig_path="drivers/input/touchscreen/Kconfig",
        kconfig_anchor="endif",
        kconfig_addition=(
            'config TOUCHSCREEN_CST3530\n'
            '\ttristate "Hynitron CST3530 I2C touchscreen"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for the Hynitron CST3530 capacitive touchscreen on\n'
            '\t  M5Stack CoreP4X.\n'
        ),
        makefile_path="drivers/input/touchscreen/Makefile",
        makefile_addition="obj-$(CONFIG_TOUCHSCREEN_CST3530)\t+= cst3530.o\n",
    ),
    PatchSpec(
        patch_name="0006-spi-esp32p4-fastbb.patch",
        subject="spi: add ESP32-P4 fast GPIO bit-bang SPI host for microSD",
        description=(
            "Port m5stack-tab5-linux spi-esp32p4-fastbb to Linux 6.18 MMU\n"
            "(using devm_platform_ioremap_resource and devm_spi_alloc_host)\n"
            "for CoreP4X microSD over SPI.\n"
        ),
        new_files=(("drivers/spi/spi-esp32p4-fastbb.c", "drivers/spi/spi-esp32p4-fastbb.c"),),
        kconfig_path="drivers/spi/Kconfig",
        kconfig_anchor="endif",
        kconfig_addition=(
            'config SPI_ESP32P4_FASTBB\n'
            '\ttristate "ESP32-P4 fast MMIO bit-bang SPI host"\n'
            '\tdepends on ARCH_ESPRESSIF || COMPILE_TEST\n'
            '\thelp\n'
            '\t  Fast direct-MMIO GPIO bit-bang SPI controller for ESP32-P4\n'
            '\t  microSD slots wired over SPI.\n'
        ),
        makefile_path="drivers/spi/Makefile",
        makefile_addition="obj-$(CONFIG_SPI_ESP32P4_FASTBB)\t+= spi-esp32p4-fastbb.o\n",
    ),
    PatchSpec(
        patch_name="0007-asoc-es7210.patch",
        subject="ASoC: codecs: add Everest ES7210 ADC for CoreP4X capture",
        description=(
            "Port m5stack-tab5-linux ES7210 slave-mode init to Linux 6.18 as an\n"
            "ASoC aux component (MIC1/MIC2 PGA mixer controls, AVDD supply\n"
            "ordering) for the CoreP4X on-board microphone on I2S0 data-in (G5).\n"
        ),
        new_files=(("sound/soc/codecs/es7210.c", "sound/soc/codecs/es7210.c"),),
        kconfig_path="sound/soc/codecs/Kconfig",
        kconfig_anchor="config SND_SOC_ES8311",
        kconfig_addition=(
            'config SND_SOC_ES7210\n'
            '\ttristate "Everest Semi ES7210 ADC"\n'
            '\tdepends on I2C\n'
            '\tselect REGMAP_I2C\n'
        ),
        makefile_path="sound/soc/codecs/Makefile",
        makefile_addition="obj-$(CONFIG_SND_SOC_ES7210)\t+= es7210.o\n",
    ),
    PatchSpec(
        patch_name="0008-mtd-esp32p4-flash.patch",
        subject="mtd: devices: add ESP32-P4 boot flash driver for the last 4 MiB",
        description=(
            "Make the unused end of the CoreP4X boot flash writable. The kernel\n"
            "executes from the same chip, so both harts are stopped in PSRAM code\n"
            "during each erase and program operation.\n"
        ),
        new_files=(("drivers/mtd/esp32p4-flash.c", "drivers/mtd/devices/esp32p4-flash.c"),),
        kconfig_path="drivers/mtd/devices/Kconfig",
        kconfig_anchor="endmenu",
        kconfig_addition=(
            'config MTD_ESP32P4_FLASH\n'
            '\tbool "ESP32-P4 boot flash, last 4 MiB (CoreP4X)"\n'
            '\tdepends on SOC_ESP32P4 && ESP32P4_XIP && MTD\n'
            '\thelp\n'
            '\t  Writable MTD device on the unused end of the flash that the\n'
            '\t  kernel executes from.\n'
        ),
        makefile_path="drivers/mtd/devices/Makefile",
        makefile_addition="obj-$(CONFIG_MTD_ESP32P4_FLASH)\t+= esp32p4-flash.o\n",
    ),
    PatchSpec(
        patch_name="0009-net-esp-hosted.patch",
        subject="net: add the Espressif ESP-Hosted 3.1.0 SDIO host driver",
        description=(
            "Wi-Fi and Bluetooth LE of a Stamp-AddOn C6 (ESP32-C6). From\n"
            "esp-hosted-mcu 3.1.0, host/linux/eh_host_linux_kmod (GPL-2.0-only),\n"
            "with support for the 2.x firmware that the module is sold with, a\n"
            "permanent receive buffer, short transmit queues and the reset\n"
            "left to mmc-pwrseq. drivers/net/Kconfig sources its Kconfig.\n"
        ),
        new_files=tuple(
            (f"drivers/net/esp-hosted/{p.name}", f"drivers/net/esp-hosted/{p.name}")
            for p in sorted((SRC / "drivers/net/esp-hosted").iterdir())
        ),
    ),
    PatchSpec(
        patch_name="0010-soc-esp32p4-pm.patch",
        subject="soc: add ESP32-P4 rev3 Hardware Light Sleep (platform_suspend_ops)",
        description=(
            "Implement Clock-Gating Light Sleep for ESP32-P4 rev v3.x on CoreP4X\n"
            "using an always-on LP SRAM (0x50109000) sleep stub with LP GPIO1\n"
            "(CST3530 touch INT) and LP Timer wakeup sources.\n"
        ),
        new_files=(("drivers/soc/esp32p4-pm.c", "drivers/soc/esp32p4-pm.c"),),
        kconfig_path="drivers/soc/Kconfig",
        kconfig_anchor="endmenu",
        kconfig_addition=(
            'config ESP32P4_PM\n'
            '\tbool "ESP32-P4 rev3 Hardware Light Sleep support (CoreP4X)"\n'
            '\tdepends on SOC_ESP32P4 && SUSPEND\n'
            '\thelp\n'
            '\t  Registers platform_suspend_ops (PM_SUSPEND_MEM) for ESP32-P4\n'
            '\t  rev3 Clock-Gating Light Sleep via LP SRAM with LP GPIO1 and\n'
            '\t  LP Timer wakeup.\n'
        ),
        makefile_path="drivers/soc/Makefile",
        makefile_addition="obj-$(CONFIG_ESP32P4_PM)\t+= esp32p4-pm.o\n",
    ),
)


def render_new_file_hunk(kernel_rel_path: str, content: str) -> str:
    lines = content.splitlines()
    count = len(lines)
    body = "\n".join("+" + line for line in lines)
    return (
        f"diff --git a/{kernel_rel_path} b/{kernel_rel_path}\n"
        f"new file mode 100644\n"
        f"--- /dev/null\n"
        f"+++ b/{kernel_rel_path}\n"
        f"@@ -0,0 +1,{count} @@\n"
        f"{body}\n"
    )


def render_patch(spec: PatchSpec) -> str:
    parts = [
        f"From: CoreP4X Linux Team <corep4x@local>\n",
        f"Subject: [PATCH] {spec.subject}\n\n",
        f"{spec.description}\n",
        "---\n",
    ]
    for src_rel, kernel_rel in spec.new_files:
        src_path = SRC / src_rel
        if not src_path.is_file():
            raise FileNotFoundError(f"Missing raw driver source: {src_path}")
        content = src_path.read_text(encoding="utf-8")
        parts.append(render_new_file_hunk(kernel_rel, content))

    if spec.kconfig_path and spec.kconfig_addition:
        parts.append(
            f"# Kconfig snippet for {spec.kconfig_path} (insert before {spec.kconfig_anchor}):\n"
            + "".join(f"# {line}\n" for line in spec.kconfig_addition.splitlines())
        )
    if spec.makefile_path and spec.makefile_addition:
        parts.append(
            f"# Makefile snippet for {spec.makefile_path}:\n"
            + "".join(f"# {line}\n" for line in spec.makefile_addition.splitlines())
        )
    return "".join(parts)


def collect_file_copies() -> list[tuple[Path, Path]]:
    copies: list[tuple[Path, Path]] = [
        (SRC / "configs" / "corep4x_defconfig", EXT / "configs" / "corep4x_defconfig"),
        (
            SRC / "configs" / "corep4x_x11_sd_defconfig",
            EXT / "configs" / "corep4x_x11_sd_defconfig",
        ),
        (
            SRC / "scripts" / "wire-kernel-drivers.py",
            EXT / "board" / "m5stack-corep4x" / "wire-kernel-drivers.py",
        ),
        (
            SRC / "dts" / "esp32p4-m5stack-corep4x-mmu.dts",
            EXT / "board" / "m5stack-corep4x" / "dts" / "esp32p4-m5stack-corep4x-mmu.dts",
        ),
    ]
    for name in (
        "linux.fragment",
        "busybox.fragment",
        "users.txt",
        "post-build.sh",
        "post-image.sh",
        "post-image-sd.sh",
        "pack-fit.py",
        "check-flash-ram.py",
        # ESP32-P4 rev3.x SPL/U-Boot for CoreP4X (prebuilt + reproducible source)
        "firmware/spl-p4-200.bin",
        "firmware/uboot-p4.bin",
        "firmware/0001-esp32p4-rev3-corep4x.patch",
        "firmware/build-firmware.sh",
    ):
        copies.append(
            (
                SRC / "board" / "m5stack-corep4x" / name,
                EXT / "board" / "m5stack-corep4x" / name,
            )
        )
    package_src = SRC / "package"
    if package_src.is_dir():
        for p in sorted(package_src.rglob("*")):
            if p.is_file():
                copies.append((p, EXT / "package" / p.relative_to(package_src)))
    for ov_name in ("overlay", "overlay-sd"):
        overlay_src = SRC / ov_name
        overlay_dst = EXT / "board" / "m5stack-corep4x" / ov_name
        if overlay_src.is_dir():
            for p in sorted(overlay_src.rglob("*")):
                if p.is_file():
                    rel = p.relative_to(overlay_src)
                    copies.append((p, overlay_dst / rel))
    return copies


def sync_or_check(check_only: bool) -> int:
    mismatches: list[str] = []

    for src_path, dst_path in collect_file_copies():
        if not src_path.is_file():
            mismatches.append(f"MISSING source: {src_path.relative_to(ROOT)}")
            continue
        data = src_path.read_bytes()
        if src_path.suffix != ".bin":
            data = data.replace(b"\r\n", b"\n")
        if check_only:
            if not dst_path.is_file() or dst_path.read_bytes() != data:
                mismatches.append(f"OUT OF SYNC: {dst_path.relative_to(ROOT)}")
        else:
            dst_path.parent.mkdir(parents=True, exist_ok=True)
            dst_path.write_bytes(data)
            if (
                dst_path.suffix in (".sh", ".py")
                or "init.d" in dst_path.parts
                or "bin" in dst_path.parts
                or dst_path.name == "xinitrc"
            ):
                dst_path.chmod(0o755)

    patch_dir = EXT / "board" / "m5stack-corep4x" / "patches" / "linux"
    for spec in PATCH_SPECS:
        dst_patch = patch_dir / spec.patch_name
        rendered = render_patch(spec).encode("utf-8")
        if check_only:
            if not dst_patch.is_file() or dst_patch.read_bytes() != rendered:
                mismatches.append(f"OUT OF SYNC: {dst_patch.relative_to(ROOT)}")
        else:
            patch_dir.mkdir(parents=True, exist_ok=True)
            dst_patch.write_bytes(rendered)

    if check_only:
        if mismatches:
            for m in mismatches:
                print(m, file=sys.stderr)
            print("Run 'make sync' to synchronize src/ -> br2-external-corep4x/.", file=sys.stderr)
            return 1
        print(f"OK: {len(PATCH_SPECS)} patches and all board files are in sync.")
        return 0

    print(f"Synced {len(PATCH_SPECS)} patches and board files into br2-external-corep4x/.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify sync without modifying files")
    args = parser.parse_args()
    return sync_or_check(check_only=args.check)


if __name__ == "__main__":
    raise SystemExit(main())
