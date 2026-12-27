#!/usr/bin/env python3
"""Idempotently wire CoreP4X kernel drivers into Kconfig and Makefile after patching."""

from __future__ import annotations

from pathlib import Path
import re
import sys


class Path(type(Path())):
    """A Path that keeps the mtime of unchanged files.

    This script runs before every kernel build. A rewritten
    arch/riscv/Makefile makes kbuild compile everything again.
    """

    def write_text(self, data, encoding=None, errors=None, newline=None):
        return self.write_bytes(data.encode(encoding or "utf-8"))

    def write_bytes(self, data):
        if self.is_file() and self.read_bytes() == data:
            return len(data)
        return super().write_bytes(data)


WIRINGS = (
    (
        "drivers/net/Kconfig",
        "CONFIG_ESP_HOSTED_SDIO",
        "ESP_HOSTED_SDIO_SRC",
        "endif # NETDEVICES",
        (
            '# config ESP_HOSTED_SDIO_SRC: marker of wire-kernel-drivers.py\n'
            'source "drivers/net/esp-hosted/Kconfig"\n\n'
        ),
        "drivers/net/Makefile",
        "obj-$(CONFIG_ESP_HOSTED_SDIO)\t+= esp-hosted/\n",
    ),
    (
        "drivers/gpio/Kconfig",
        "CONFIG_GPIO_M5IOE1",
        "GPIO_M5IOE1",
        "endmenu",
        (
            'config GPIO_M5IOE1\n'
            '\ttristate "M5Stack M5IOE1 (PY32) I2C GPIO and PWM expander"\n'
            '\tdepends on I2C\n'
            '\tselect PWM\n'
            '\thelp\n'
            '\t  Support for the M5Stack M5IOE1 I2C GPIO/PWM expander on CoreP4X.\n\n'
        ),
        "drivers/gpio/Makefile",
        "obj-$(CONFIG_GPIO_M5IOE1)\t\t+= gpio-m5ioe1.o\n",
    ),
    (
        "drivers/mfd/Kconfig",
        "CONFIG_MFD_M5PM1",
        "MFD_M5PM1",
        "endmenu",
        (
            'config MFD_M5PM1\n'
            '\ttristate "M5Stack M5PM1 PMIC support"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for the M5Stack M5PM1 PMIC on CoreP4X.\n\n'
        ),
        "drivers/mfd/Makefile",
        "obj-$(CONFIG_MFD_M5PM1)\t\t+= m5pm1-pmic.o\n",
    ),
    (
        "drivers/input/keyboard/Kconfig",
        "CONFIG_KEYBOARD_FACES3",
        "KEYBOARD_FACES3",
        "endif",
        (
            'config KEYBOARD_FACES3\n'
            '\ttristate "M5Stack Faces Keyboard3 (A003-V3) I2C keyboard"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for M5Stack Faces Keyboard3 (A003-V3) in Direct mode.\n\n'
        ),
        "drivers/input/keyboard/Makefile",
        "obj-$(CONFIG_KEYBOARD_FACES3)\t\t+= faces3-kbd.o\n",
    ),
    (
        "drivers/input/touchscreen/Kconfig",
        "CONFIG_TOUCHSCREEN_CST3530",
        "TOUCHSCREEN_CST3530",
        "endif",
        (
            'config TOUCHSCREEN_CST3530\n'
            '\ttristate "Hynitron CST3530 I2C touchscreen"\n'
            '\tdepends on I2C\n'
            '\thelp\n'
            '\t  Support for the Hynitron CST3530 touchscreen on CoreP4X.\n\n'
        ),
        "drivers/input/touchscreen/Makefile",
        "obj-$(CONFIG_TOUCHSCREEN_CST3530)\t+= cst3530.o\n",
    ),
    (
        "drivers/spi/Kconfig",
        "CONFIG_SPI_ESP32P4_FASTBB",
        "SPI_ESP32P4_FASTBB",
        "endif",
        (
            'config SPI_ESP32P4_FASTBB\n'
            '\ttristate "ESP32-P4 fast MMIO bit-bang SPI host"\n'
            '\tdepends on ARCH_ESPRESSIF || COMPILE_TEST\n'
            '\thelp\n'
            '\t  Fast direct-MMIO bit-bang SPI host for ESP32-P4 microSD.\n\n'
        ),
        "drivers/spi/Makefile",
        "obj-$(CONFIG_SPI_ESP32P4_FASTBB)\t+= spi-esp32p4-fastbb.o\n",
    ),
    (
        "drivers/mtd/devices/Kconfig",
        "CONFIG_MTD_ESP32P4_FLASH",
        "MTD_ESP32P4_FLASH",
        "endmenu",
        (
            'config MTD_ESP32P4_FLASH\n'
            '\tbool "ESP32-P4 boot flash, last 4 MiB (CoreP4X)"\n'
            '\tdepends on SOC_ESP32P4 && ESP32P4_XIP && MTD\n'
            '\thelp\n'
            '\t  Writable MTD device on the unused end of the flash that the\n'
            '\t  kernel executes from.\n\n'
        ),
        "drivers/mtd/devices/Makefile",
        "obj-$(CONFIG_MTD_ESP32P4_FLASH)\t+= esp32p4-flash.o\n",
    ),
    (
        "sound/soc/codecs/Kconfig",
        "CONFIG_SND_SOC_ES7210",
        "SND_SOC_ES7210",
        "config SND_SOC_ES8311\n",
        (
            'config SND_SOC_ES7210\n'
            '\ttristate "Everest Semi ES7210 ADC"\n'
            '\tdepends on I2C\n'
            '\tselect REGMAP_I2C\n\n'
        ),
        "sound/soc/codecs/Makefile",
        "obj-$(CONFIG_SND_SOC_ES7210)\t+= es7210.o\n",
    ),
    (
        "drivers/soc/Kconfig",
        "CONFIG_ESP32P4_PM",
        "ESP32P4_PM",
        "endmenu",
        (
            'config ESP32P4_PM\n'
            '\tbool "ESP32-P4 rev3 Hardware Light Sleep support (CoreP4X)"\n'
            '\tdepends on SOC_ESP32P4 && SUSPEND\n'
            '\thelp\n'
            '\t  Registers platform_suspend_ops (PM_SUSPEND_MEM) for ESP32-P4\n'
            '\t  rev3 Clock-Gating Light Sleep via LP SRAM with LP GPIO1 and\n'
            '\t  LP Timer wakeup.\n\n'
        ),
        "drivers/soc/Makefile",
        "obj-$(CONFIG_ESP32P4_PM)\t+= esp32p4-pm.o\n",
    ),
)


def insert_before_last(text: str, anchor: str, block: str) -> str:
    idx = text.rfind(anchor)
    if idx < 0:
        return text + "\n" + block
    return text[:idx] + block + text[idx:]


def patch_pinctrl(linux_dir: Path) -> None:
    p = linux_dir / "drivers" / "pinctrl" / "pinctrl-esp32p4-peripheral.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    # i2s0_routes order: MCLK, BCK, WS, SD in (from ES7210 SDOUT1 = G5),
    # SD out (to ES8311 DSDIN = G3). Rewrite a tree patched with the SD pins
    # swapped so re-running the hook on an existing build tree converges.
    old_i2s = "static const unsigned int corep4x_i2s0_pins[] = { 2, 6, 4, 3, 5 };\n"
    new_i2s = ("static const unsigned int corep4x_i2s0_pins[] = { 2, 6, 4, 5, 3 };"
               "\t/* MCLK BCK WS DIN(ES7210) DOUT(ES8311) */\n")
    if old_i2s in text:
        text = text.replace(old_i2s, new_i2s, 1)
        p.write_text(text, encoding="utf-8")
    if "corep4x_i2c0_pins" in text:
        return

    pin_anchor = "static const unsigned int display_i2c_pins[] = { 7, 8 };\t/* SDA, SCL */\n"
    pin_add = (
        pin_anchor
        + "/* M5Stack CoreP4X pin assignments (verified from M5CoreP4X-UserDemo) */\n"
        + "static const unsigned int corep4x_i2c0_pins[] = { 11, 9 };\t/* SDA, SCL */\n"
        + "static const unsigned int corep4x_i2c1_pins[] = { 18, 16 };\t/* PORT.A SDA, SCL */\n"
        + "static const unsigned int corep4x_emac_rmii_pins[] = { 32, 28, 29, 30, 33, 41, 35 };\n"
        + "static const unsigned int corep4x_emac_mdio_pins[] = { 31, 36 };\n"
        + "static const unsigned int corep4x_i2s0_pins[] = { 2, 6, 4, 5, 3 };"
        + "\t/* MCLK BCK WS DIN(ES7210) DOUT(ES8311) */\n"
        + "static const unsigned int corep4x_sdmmc1_pins[] = { 43, 44, 45, 46, 47, 48 };\n"
    )
    if pin_anchor not in text:
        raise RuntimeError("pinctrl anchor (display_i2c_pins) not found")
    text = text.replace(pin_anchor, pin_add, 1)

    grp_anchor = '\t{ "i2c0", display_i2c_pins, i2c0_routes, ARRAY_SIZE(display_i2c_pins) },\n'
    grp_add = (
        grp_anchor
        + '\t{ "corep4x-i2c0", corep4x_i2c0_pins, i2c0_routes, ARRAY_SIZE(corep4x_i2c0_pins) },\n'
        + '\t{ "corep4x-i2c1", corep4x_i2c1_pins, i2c1_routes, ARRAY_SIZE(corep4x_i2c1_pins) },\n'
        + '\t{ "corep4x-emac-rmii", corep4x_emac_rmii_pins, emac_rmii_routes,\n'
        + '\t  ARRAY_SIZE(corep4x_emac_rmii_pins), true, 3 },\n'
        + '\t{ "corep4x-emac-mdio", corep4x_emac_mdio_pins, emac_mdio_routes,\n'
        + '\t  ARRAY_SIZE(corep4x_emac_mdio_pins) },\n'
        + '\t{ "corep4x-i2s0", corep4x_i2s0_pins, i2s0_routes, ARRAY_SIZE(corep4x_i2s0_pins) },\n'
        + '\t{ "corep4x-sdmmc1", corep4x_sdmmc1_pins, sdmmc1_routes, ARRAY_SIZE(corep4x_sdmmc1_pins) },\n'
    )
    if grp_anchor not in text:
        raise RuntimeError("pinctrl anchor (p4_groups i2c0) not found")
    text = text.replace(grp_anchor, grp_add, 1)

    of_anchor = '\t{ .compatible = "waveshare,esp32p4-wifi6-dev-kit-peripheral-pinctrl" },\n'
    of_add = of_anchor + '\t{ .compatible = "m5stack,corep4x-peripheral-pinctrl" },\n'
    if of_anchor not in text:
        raise RuntimeError("pinctrl anchor (of_match) not found")
    text = text.replace(of_anchor, of_add, 1)

    p.write_text(text, encoding="utf-8")


def patch_pinctrl_sd1bit(linux_dir: Path) -> None:
    """microSD on SDMMC slot 1, 1-bit: CLK, CMD, DAT0, DAT3 (pull-up only)."""
    p = linux_dir / "drivers" / "pinctrl" / "pinctrl-esp32p4-peripheral.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    if "corep4x_sd1bit_pins" in text:
        return
    for anchor, add in (
        ("/* TRM ch.11 GPIO Matrix and IO MUX - native RMII, matrix SMI. */\n",
         "static const unsigned int corep4x_sd1bit_pins[] = { 10, 7, 8, 50 };\n"
         "static const struct p4_route corep4x_sd1bit_routes[] = {\n"
         "\t{ P4_SIGNAL_NONE, 0 },\n"
         "\t{ 1, 1, false, true },\n"
         "\t{ 2, 2, false, true },\n"
         "\t{ P4_SIGNAL_NONE, P4_SIGNAL_NONE, false, true },\n"
         "};\n\n"),
        ("\t{ \"corep4x-sdmmc1\", corep4x_sdmmc1_pins,",
         "\t{ \"corep4x-sd1bit\", corep4x_sd1bit_pins, corep4x_sd1bit_routes,\n"
         "\t  ARRAY_SIZE(corep4x_sd1bit_pins) },\n"),
    ):
        if text.count(anchor) != 1:
            raise RuntimeError(f"pinctrl sd1bit anchor not found: {anchor!r}")
        text = text.replace(anchor, add + anchor, 1)
    p.write_text(text, encoding="utf-8")


def patch_esp32p4fb(linux_dir: Path) -> None:
    p = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4fb.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    if "p4_fb_active_width" in text:
        return

    macro_block = (
        "#define P4_FB_BASE 0x49000000U\n"
        "#define P4_FB_SIZE 0x001c2000U\n"
        "#define P4_FB_WIDTH 720U\n"
        "#define P4_FB_HEIGHT 1280U\n"
        "#define P4_FB_STRIDE 1440U\n"
    )
    dyn_block = (
        "#define P4_FB_BASE 0x49000000U\n"
        "static u32 p4_fb_active_size = 0x001c2000U;\n"
        "static u32 p4_fb_active_width = 720U;\n"
        "static u32 p4_fb_active_height = 1280U;\n"
        "static u32 p4_fb_active_stride = 1440U;\n"
        "#define P4_FB_SIZE p4_fb_active_size\n"
        "#define P4_FB_WIDTH p4_fb_active_width\n"
        "#define P4_FB_HEIGHT p4_fb_active_height\n"
        "#define P4_FB_STRIDE p4_fb_active_stride\n"
    )
    if macro_block not in text:
        raise RuntimeError("esp32p4fb macro block not found")
    text = text.replace(macro_block, dyn_block, 1)

    geom_old = (
        "\tif (reg[0] != P4_FB_BASE || reg[1] != P4_FB_SIZE ||\n"
        "\t    width != P4_FB_WIDTH || height != P4_FB_HEIGHT ||\n"
        "\t    stride != P4_FB_STRIDE || strcmp(format, \"r5g6b5\")) {"
    )
    geom_new = (
        "\tif (reg[0] != P4_FB_BASE || strcmp(format, \"r5g6b5\") ||\n"
        "\t    stride != width * 2 || reg[1] < stride * height ||\n"
        "\t    !((width == 720 && height == 1280) || (width == 480 && height == 480))) {"
    )
    if geom_old not in text:
        raise RuntimeError("esp32p4fb geometry check not found")
    text = text.replace(geom_old, geom_new, 1)

    set_anchor = "\tif (interrupts[0] != 24 || interrupts[1] != IRQ_TYPE_LEVEL_HIGH) {"
    set_new = (
        "\tp4_fb_active_width = width;\n"
        "\tp4_fb_active_height = height;\n"
        "\tp4_fb_active_stride = stride;\n"
        "\tp4_fb_active_size = reg[1];\n"
        "\tif (interrupts[0] != 24 || interrupts[1] != IRQ_TYPE_LEVEL_HIGH) {"
    )
    if set_anchor not in text:
        raise RuntimeError("esp32p4fb interrupt check not found")
    text = text.replace(set_anchor, set_new, 1)

    buf_old = "\tinfo->screen_buffer = (void *)(unsigned long)P4_FB_BASE;"
    buf_new = (
        "\tinfo->screen_buffer = IS_ENABLED(CONFIG_MMU) ?\n"
        "\t\tdevm_memremap(&pdev->dev, P4_FB_BASE, P4_FB_SIZE, MEMREMAP_WB) :\n"
        "\t\t(void *)(unsigned long)P4_FB_BASE;\n"
        "\tif (IS_ERR_OR_NULL(info->screen_buffer)) {\n"
        "\t\tret = -ENOMEM;\n"
        "\t\tgoto release;\n"
        "\t}"
    )
    if buf_old in text:
        text = text.replace(buf_old, buf_new, 1)

    # Enable /dev/fb0 mmap with periodic 50 ms dcache writeback ticker for TinyX/Xfbdev
    if "mmap_flush_work" not in text:
        inc_old = "#include <linux/uaccess.h>\n"
        inc_new = (
            inc_old
            + "#include <linux/atomic.h>\n"
            + "#include <linux/mm.h>\n"
            + "#include <linux/workqueue.h>\n"
        )
        if inc_old in text:
            text = text.replace(inc_old, inc_new, 1)

        struct_old = "\tint irq;\n"
        struct_new = (
            "\tint irq;\n"
            "\tstruct delayed_work mmap_flush_work;\n"
            "\tatomic_t mmap_active;\n"
        )
        if struct_old in text:
            text = text.replace(struct_old, struct_new, 1)

        mmap_old = (
            "static int p4_fb_mmap(struct fb_info *info, struct vm_area_struct *vma)\n"
            "{\n"
            "\t/* Userspace stores would bypass dirty-range writeback. */\n"
            "\treturn -ENODEV;\n"
            "}"
        )
        mmap_new = (
            "static void p4_fb_mmap_flush_fn(struct work_struct *work)\n"
            "{\n"
            "\tstruct p4_fb *fb = container_of(work, struct p4_fb, mmap_flush_work.work);\n"
            "\tif (!atomic_read(&fb->mmap_active) || p4_fb_unavailable(fb))\n"
            "\t\treturn;\n"
            "\tp4_fb_flush(fb->info, 0, P4_FB_SIZE);\n"
            "\tschedule_delayed_work(&fb->mmap_flush_work, msecs_to_jiffies(50));\n"
            "}\n\n"
            "static void p4_fb_vma_open(struct vm_area_struct *vma)\n"
            "{\n"
            "\tstruct p4_fb *fb = vma->vm_private_data;\n"
            "\tif (fb && atomic_inc_return(&fb->mmap_active) == 1)\n"
            "\t\tschedule_delayed_work(&fb->mmap_flush_work, msecs_to_jiffies(50));\n"
            "}\n\n"
            "static void p4_fb_vma_close(struct vm_area_struct *vma)\n"
            "{\n"
            "\tstruct p4_fb *fb = vma->vm_private_data;\n"
            "\tif (fb && atomic_dec_and_test(&fb->mmap_active))\n"
            "\t\tp4_fb_flush(fb->info, 0, P4_FB_SIZE);\n"
            "}\n\n"
            "static const struct vm_operations_struct p4_fb_vm_ops = {\n"
            "\t.open = p4_fb_vma_open,\n"
            "\t.close = p4_fb_vma_close,\n"
            "};\n\n"
            "static int p4_fb_mmap(struct fb_info *info, struct vm_area_struct *vma)\n"
            "{\n"
            "\tstruct p4_fb *fb = info->par;\n"
            "\tunsigned long size = vma->vm_end - vma->vm_start;\n"
            "\tunsigned long off = vma->vm_pgoff << PAGE_SHIFT;\n"
            "\tint ret;\n\n"
            "\tif (p4_fb_unavailable(fb))\n"
            "\t\treturn -ENODEV;\n"
            "\tif (off >= P4_FB_SIZE || size > P4_FB_SIZE - off)\n"
            "\t\treturn -EINVAL;\n"
            "\tret = remap_pfn_range(vma, vma->vm_start,\n"
            "\t\t\t      (P4_FB_BASE >> PAGE_SHIFT) + vma->vm_pgoff,\n"
            "\t\t\t      size, vma->vm_page_prot);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\tvma->vm_private_data = fb;\n"
            "\tvma->vm_ops = &p4_fb_vm_ops;\n"
            "\tp4_fb_vma_open(vma);\n"
            "\treturn 0;\n"
            "}"
        )
        if mmap_old in text:
            text = text.replace(mmap_old, mmap_new, 1)

        destroy_old = "\tesp32p4_dsi_destroy(fb->dsi);\n"
        destroy_new = (
            "\tatomic_set(&fb->mmap_active, 0);\n"
            "\tcancel_delayed_work_sync(&fb->mmap_flush_work);\n"
            "\tesp32p4_dsi_destroy(fb->dsi);\n"
        )
        if destroy_old in text:
            text = text.replace(destroy_old, destroy_new, 1)

        init_old = "\tinfo->var.vmode = FB_VMODE_NONINTERLACED;\n"
        init_new = (
            "\tinfo->var.vmode = FB_VMODE_NONINTERLACED;\n"
            "\tatomic_set(&fb->mmap_active, 0);\n"
            "\tINIT_DELAYED_WORK(&fb->mmap_flush_work, p4_fb_mmap_flush_fn);\n"
        )
        if init_old in text:
            text = text.replace(init_old, init_new, 1)

    p.write_text(text, encoding="utf-8")

    # Allow FB_ESP32P4 and FB_ESP32P4_DSI to build on ESP32-P4 MMU kernels
    kcfg = linux_dir / "drivers" / "video" / "fbdev" / "Kconfig"
    if kcfg.is_file():
        ktext = kcfg.read_text(encoding="utf-8")
        knew = ktext.replace(
            "depends on FB && OF && SOC_ESP32P4 && !MMU",
            "depends on FB && OF && SOC_ESP32P4",
        )
        if knew != ktext:
            kcfg.write_text(knew, encoding="utf-8")


def _sub_once(text: str, marker: str, old: str, new: str, what: str) -> str:
    """Replace ``old`` with ``new`` once unless ``marker`` is already present."""
    if marker in text:
        return text
    if old not in text:
        raise RuntimeError(f"esp32p4-dsi.c anchor not found: {what}")
    return text.replace(old, new, 1)


USJ_EARLY_H = """/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ESP32-P4 raw USB-Serial-JTAG output for bring-up before any console.
 * M5Stack CoreP4X exposes only the USB-Serial-JTAG port on USB-C.
 */
#ifndef _ASM_RISCV_ESP32P4_USJ_EARLY_H
#define _ASM_RISCV_ESP32P4_USJ_EARLY_H

#ifdef CONFIG_SOC_ESP32P4
static inline void p4_usj_early_putc(char c)
{
	volatile unsigned int *usj = (volatile unsigned int *)0x500d2000UL;
	unsigned int guard = 1u << 22;

	/* EP1_CONF bit1: IN endpoint free. Never block without a host. */
	while (!(usj[1] & 2))
		if (!--guard)
			return;
	usj[0] = (unsigned char)c;
	if (c == '\\n')
		usj[1] = 1;	/* WR_DONE */
}
#endif
#endif
"""

USJ_BOOTCON_C = """
/*
 * ESP32-P4 boot console over USB-Serial-JTAG. Mirrors printk from setup_arch
 * until the esp32_acm (ttyGS) console registers, so faults in early
 * initcalls are visible on boards whose only debug port is the USB-C
 * Serial/JTAG (M5Stack CoreP4X). MMIO is reachable at its physical address.
 */
#include <linux/console.h>
#include <asm/esp32p4_usj_early.h>

static void p4_usj_bootcon_write(struct console *con, const char *s,
				 unsigned int n)
{
	while (n--) {
		if (*s == '\\n')
			p4_usj_early_putc('\\r');
		p4_usj_early_putc(*s++);
	}
	writel(1, (void __iomem *)0x500d2004UL);
}

static struct console p4_usj_bootcon = {
	.name	= "p4usj",
	.write	= p4_usj_bootcon_write,
	.flags	= CON_PRINTBUFFER | CON_BOOT,
	.index	= -1,
};

void __init p4_usj_bootcon_register(void)
{
	register_console(&p4_usj_bootcon);
}
"""


def patch_esp32p4_rev3(linux_dir: Path) -> None:
    """ESP32-P4 rev3.x (M5Stack CoreP4X ESP32-P4NRW32X) support.

    The base kernel only accepts the rev1.3 firmware handoff. rev3.x uses the
    standard CLIC CSRs (mintstatus 0xfb1, mintthresh 0x347, ESP-IDF
    soc/esp32p4/include/soc/interrupt_reg.h); entry.S and the CLIC driver
    already carry that path behind esp32p4_clic_rev1. The DT advertises the
    silicon with /chosen/espressif,chip-revision = <300>.
    """
    cache = linux_dir / "drivers" / "cache" / "esp32p4_cache.c"
    if cache.is_file():
        text = cache.read_text(encoding="utf-8")
        text = _sub_once(
            text, "rev >= 300 && rev < 400",
            "\tif (rev != 103)\n"
            "\t\tpanic(\"P4 cache setup requires chip revision 1.3\");\n"
            "\tesp32p4_clic_rev1 = 1;\n",
            "\t/*\n"
            "\t * rev1.3: non-standard CLIC (mintstatus at CSR 0x346, MMIO threshold).\n"
            "\t * rev3.x: standard CLIC (mintstatus 0xfb1, mintthresh CSR 0x347).\n"
            "\t * The cache-sync register ABI is identical on both.\n"
            "\t */\n"
            "\tif (rev == 103)\n"
            "\t\tesp32p4_clic_rev1 = 1;\n"
            "\telse if (rev >= 300 && rev < 400)\n"
            "\t\tesp32p4_clic_rev1 = 0;\n"
            "\telse\n"
            "\t\tpanic(\"P4 cache setup requires chip revision 1.3 or 3.x\");\n",
            "esp32p4_cache revision gate")
        cache.write_text(text, encoding="utf-8")

    irq = linux_dir / "drivers" / "irqchip" / "irq-esp-clic-p4.c"
    if irq.is_file():
        text = irq.read_text(encoding="utf-8")
        text = _sub_once(
            text, "esp32p4_clic_rev1 = revision == 103;",
            "\tif (ret || revision != 103) {\n"
            "\t\tpr_err(\"requires an explicit, verified revision 1.3 firmware handoff\\n\");\n"
            "\t\treturn -ENODEV;\n"
            "\t}\n"
            "\tesp32p4_clic_rev1 = 1;\n",
            "\tif (ret || (revision != 103 && (revision < 300 || revision >= 400))) {\n"
            "\t\tpr_err(\"requires an explicit, verified revision 1.3 or 3.x firmware handoff\\n\");\n"
            "\t\treturn -ENODEV;\n"
            "\t}\n"
            "\tesp32p4_clic_rev1 = revision == 103;\n",
            "CLIC revision gate")
        text = _sub_once(
            text, "esp32p4_clic_rev1 ? \"rev1\" : \"standard\"",
            "\tpr_info(\"revision 1.3, hart-relative CLIC, two hardware IPI doorbells\\n\");\n",
            "\tpr_info(\"revision %u.%u, hart-relative %s CLIC, two hardware IPI doorbells\\n\",\n"
            "\t\trevision / 100, revision % 100,\n"
            "\t\tesp32p4_clic_rev1 ? \"rev1\" : \"standard\");\n",
            "CLIC banner")
        irq.write_text(text, encoding="utf-8")

    # USB-Serial-JTAG boot console (printk visible before ttyGS0 registers).
    hdr = linux_dir / "arch" / "riscv" / "include" / "asm" / "esp32p4_usj_early.h"
    if hdr.parent.is_dir():
        hdr.write_text(USJ_EARLY_H, encoding="utf-8")
    dbg = linux_dir / "arch" / "riscv" / "kernel" / "esp32p4_debug.c"
    if dbg.is_file():
        text = dbg.read_text(encoding="utf-8")
        if "p4_usj_bootcon_register" not in text:
            dbg.write_text(text + USJ_BOOTCON_C, encoding="utf-8")
    setup = linux_dir / "arch" / "riscv" / "kernel" / "setup.c"
    if setup.is_file():
        text = setup.read_text(encoding="utf-8")
        text = _sub_once(
            text, "p4_usj_bootcon_register();", "\tparse_early_param();\n",
            "\tparse_early_param();\n"
            "#ifdef CONFIG_SOC_ESP32P4\n"
            "\t{\n"
            "\t\textern void p4_usj_bootcon_register(void);\n\n"
            "\t\tp4_usj_bootcon_register();\n"
            "\t}\n"
            "#endif\n",
            "setup_arch bootcon")
        setup.write_text(text, encoding="utf-8")



def patch_esp32p4_smp_rev3(linux_dir: Path) -> None:
    """Dual-core (SMP) bring-up on ESP32-P4 rev3.x.

    Verified on CoreP4X (rev v3.2), together with the SPL's rev3.1+ DCDC
    feedback selection (board/m5stack-corep4x/firmware/):
      * no Zcmp: ESP-IDF never builds rev3.x code with Zcmp by default
        (SOC_CPU_ZCMP_WORKAROUND / _PUSH_REVERSED / _POPRET_ISSUE);
      * HP_SYS_CLKRST_CPU_WAITI_CTRL0: both cores vote for WFI clock gating
        (Chip Revision v3.x User Guide 1.8; ESP-IDF system_early_init());
      * CPU1 re-enters the ROM through a clean global reset, and its private
        L1 ICache is invalidated while it is held in reset.
    """
    mk = linux_dir / "arch" / "riscv" / "Makefile"
    if mk.is_file():
        text = mk.read_text(encoding="utf-8")
        text = _sub_once(
            text, "Like ESP-IDF on rev3.x, build with Zcb/Zcmt only.",
            "riscv-march-y := $(riscv-march-y)_zcb_zcmp_zcmt_zicntr_zihpm\n",
            "# ESP32-P4 has Zcmp hardware issues (ESP-IDF SOC_CPU_ZCMP_WORKAROUND:\n"
            "# an interrupt can be taken with mstatus.MIE=0 around Zcmp sequences).\n"
            "# Like ESP-IDF on rev3.x, build with Zcb/Zcmt only.\n"
            "riscv-march-y := $(riscv-march-y)_zcb_zcmt_zicntr_zihpm\n",
            "riscv march (drop Zcmp)")
        mk.write_text(text, encoding="utf-8")

    smp = linux_dir / "arch" / "riscv" / "kernel" / "esp32p4_smp.c"
    if not smp.is_file():
        return
    text = smp.read_text(encoding="utf-8")
    text = _sub_once(
        text, "#include <linux/soc/espressif/esp32p4.h>",
        "#include <asm/smp.h>\n",
        "#include <asm/smp.h>\n#include <linux/soc/espressif/esp32p4.h>\n",
        "esp32p4_smp include")
    text = _sub_once(
        text, "P4_CPU_WAITI_CTRL0",
        "#define P4_SECONDARY_ARGS\t0x50108100u\n",
        "#define P4_SECONDARY_ARGS\t0x50108100u\n"
        "/* rev3.x: HP_SYS_CLKRST_CPU_WAITI_CTRL0 (Chip Revision v3.x User Guide 1.8) */\n"
        "#define P4_CPU_WAITI_CTRL0\t0x500e60f4u\n"
        "#define P4_CORE0_WAITI_ICG_EN\tBIT(0)\n"
        "#define P4_CORE1_WAITI_ICG_EN\tBIT(1)\n"
        "/* Mask-ROM cache API (same address on ECO0-7). */\n"
        "#define P4_ROM_CACHE_INVALIDATE_ALL\t0x4fc00404u\n"
        "#define P4_CACHE_MAP_L1_ICACHE_1\tBIT(1)\n",
        "esp32p4_smp defines")
    release = (
        "\twritel(readl(clock) | P4_CORE1_CLK_EN, clock);\n"
        "\trom_boot_addr(P4_SECONDARY_LPRAM);\n"
    )
    text = _sub_once(
        text, "P4_CORE1_WAITI_ICG_EN,", release,
        "\tif (!esp32p4_clic_rev1) {\n"
        "\t\t/*\n"
        "\t\t * rev3.x gates shared CPU-subsystem clocks on WFI. Both cores\n"
        "\t\t * must vote, or a WFI on CPU0 alone gates clocks under a\n"
        "\t\t * running CPU1 (ESP-IDF system_early_init()).\n"
        "\t\t */\n"
        "\t\twritel(readl((void __iomem *)P4_CPU_WAITI_CTRL0) |\n"
        "\t\t       P4_CORE0_WAITI_ICG_EN | P4_CORE1_WAITI_ICG_EN,\n"
        "\t\t       (void __iomem *)P4_CPU_WAITI_CTRL0);\n"
        "\t\t/* The rev3.x ROM may already run CPU1: reset it cleanly. */\n"
        "\t\twritel(readl(clock) | P4_CORE1_CLK_EN, clock);\n"
        "\t\twritel(readl(reset) | P4_CORE1_RESET, reset);\n"
        "\t\tudelay(10);\n"
        "\t\t/*\n"
        "\t\t * Each HP core has a private L1 ICache that the boot chain\n"
        "\t\t * does not invalidate for CPU1; stale lines make CPU1 execute\n"
        "\t\t * mis-assembled instructions from XIP flash.\n"
        "\t\t */\n"
        "\t\t((int (*)(u32))P4_ROM_CACHE_INVALIDATE_ALL)(P4_CACHE_MAP_L1_ICACHE_1);\n"
        "\t}\n" + release,
        "CPU1 release sequence")
    smp.write_text(text, encoding="utf-8")


PMP_ACCESSORS_32 = """/*
 * PMP CSR access for up to 32 entries: ESP32-P4 rev3.x implements 32
 * (Chip Revision v3.x User Guide 1.1), rev1.x 16. CSR numbers are
 * contiguous: pmpcfgN = 0x3a0 + N, pmpaddrN = 0x3b0 + N.
 */
#define P4_PMP_CASE_W(n, base, v) case n: csr_write((base) + (n), (v)); break
#define P4_PMP_CASE_R(n, base) case n: return csr_read((base) + (n))

static inline unsigned int p4_pmp_nr_impl(void)
{
	return esp32p4_clic_rev1 ? 16U : P4_PMP_SLOTS;
}

static inline unsigned int p4_pmp_cfg_words(void)
{
	return p4_pmp_nr_impl() / 4U;
}

static inline void p4_write_pmpaddr(int idx, u32 val)
{
	switch (idx) {
	P4_PMP_CASE_W(0, CSR_PMPADDR0, val);  P4_PMP_CASE_W(1, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(2, CSR_PMPADDR0, val);  P4_PMP_CASE_W(3, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(4, CSR_PMPADDR0, val);  P4_PMP_CASE_W(5, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(6, CSR_PMPADDR0, val);  P4_PMP_CASE_W(7, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(8, CSR_PMPADDR0, val);  P4_PMP_CASE_W(9, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(10, CSR_PMPADDR0, val); P4_PMP_CASE_W(11, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(12, CSR_PMPADDR0, val); P4_PMP_CASE_W(13, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(14, CSR_PMPADDR0, val); P4_PMP_CASE_W(15, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(16, CSR_PMPADDR0, val); P4_PMP_CASE_W(17, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(18, CSR_PMPADDR0, val); P4_PMP_CASE_W(19, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(20, CSR_PMPADDR0, val); P4_PMP_CASE_W(21, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(22, CSR_PMPADDR0, val); P4_PMP_CASE_W(23, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(24, CSR_PMPADDR0, val); P4_PMP_CASE_W(25, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(26, CSR_PMPADDR0, val); P4_PMP_CASE_W(27, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(28, CSR_PMPADDR0, val); P4_PMP_CASE_W(29, CSR_PMPADDR0, val);
	P4_PMP_CASE_W(30, CSR_PMPADDR0, val); P4_PMP_CASE_W(31, CSR_PMPADDR0, val);
	default: break;
	}
}

static u32 p4_read_pmpaddr(unsigned int slot)
{
	switch (slot) {
	P4_PMP_CASE_R(0, CSR_PMPADDR0);  P4_PMP_CASE_R(1, CSR_PMPADDR0);
	P4_PMP_CASE_R(2, CSR_PMPADDR0);  P4_PMP_CASE_R(3, CSR_PMPADDR0);
	P4_PMP_CASE_R(4, CSR_PMPADDR0);  P4_PMP_CASE_R(5, CSR_PMPADDR0);
	P4_PMP_CASE_R(6, CSR_PMPADDR0);  P4_PMP_CASE_R(7, CSR_PMPADDR0);
	P4_PMP_CASE_R(8, CSR_PMPADDR0);  P4_PMP_CASE_R(9, CSR_PMPADDR0);
	P4_PMP_CASE_R(10, CSR_PMPADDR0); P4_PMP_CASE_R(11, CSR_PMPADDR0);
	P4_PMP_CASE_R(12, CSR_PMPADDR0); P4_PMP_CASE_R(13, CSR_PMPADDR0);
	P4_PMP_CASE_R(14, CSR_PMPADDR0); P4_PMP_CASE_R(15, CSR_PMPADDR0);
	P4_PMP_CASE_R(16, CSR_PMPADDR0); P4_PMP_CASE_R(17, CSR_PMPADDR0);
	P4_PMP_CASE_R(18, CSR_PMPADDR0); P4_PMP_CASE_R(19, CSR_PMPADDR0);
	P4_PMP_CASE_R(20, CSR_PMPADDR0); P4_PMP_CASE_R(21, CSR_PMPADDR0);
	P4_PMP_CASE_R(22, CSR_PMPADDR0); P4_PMP_CASE_R(23, CSR_PMPADDR0);
	P4_PMP_CASE_R(24, CSR_PMPADDR0); P4_PMP_CASE_R(25, CSR_PMPADDR0);
	P4_PMP_CASE_R(26, CSR_PMPADDR0); P4_PMP_CASE_R(27, CSR_PMPADDR0);
	P4_PMP_CASE_R(28, CSR_PMPADDR0); P4_PMP_CASE_R(29, CSR_PMPADDR0);
	P4_PMP_CASE_R(30, CSR_PMPADDR0); P4_PMP_CASE_R(31, CSR_PMPADDR0);
	default: return 0;
	}
}

static inline u32 p4_read_pmpcfg(int word)
{
	switch (word) {
	P4_PMP_CASE_R(0, CSR_PMPCFG0); P4_PMP_CASE_R(1, CSR_PMPCFG0);
	P4_PMP_CASE_R(2, CSR_PMPCFG0); P4_PMP_CASE_R(3, CSR_PMPCFG0);
	P4_PMP_CASE_R(4, CSR_PMPCFG0); P4_PMP_CASE_R(5, CSR_PMPCFG0);
	P4_PMP_CASE_R(6, CSR_PMPCFG0); P4_PMP_CASE_R(7, CSR_PMPCFG0);
	default: return 0;
	}
}

static inline void p4_write_pmpcfg(int word, u32 val)
{
	switch (word) {
	P4_PMP_CASE_W(0, CSR_PMPCFG0, val); P4_PMP_CASE_W(1, CSR_PMPCFG0, val);
	P4_PMP_CASE_W(2, CSR_PMPCFG0, val); P4_PMP_CASE_W(3, CSR_PMPCFG0, val);
	P4_PMP_CASE_W(4, CSR_PMPCFG0, val); P4_PMP_CASE_W(5, CSR_PMPCFG0, val);
	P4_PMP_CASE_W(6, CSR_PMPCFG0, val); P4_PMP_CASE_W(7, CSR_PMPCFG0, val);
	default: break;
	}
}
"""


def patch_esp32p4_cpu_hotplug(linux_dir: Path) -> None:
    """Enable CPU1 hotplug (offline/online) for CONFIG_HOTPLUG_CPU / CONFIG_SUSPEND.

    On ESP32-P4 XIP SMP, PM_SLEEP_SMP selects HOTPLUG_CPU and requires
    cpu_ops->cpu_stop / cpu_is_stopped. Instead of holding CPU1 in hardware
    reset (which faults CPU0 accesses to the peer CLIC window and requires
    Mask-ROM re-entry), offline CPU1 parks in WFI inside always-on LP SRAM
    (0x50108080) with only its hardware IPI doorbell enabled, so WFI clock
    gating (P4_CORE1_WAITI_ICG_EN) and PSRAM self-refresh both work cleanly.
    """
    hdr = linux_dir / "include" / "linux" / "irqchip" / "irq-esp-clic-p4.h"
    if hdr.is_file():
        text = hdr.read_text(encoding="utf-8")
        text = _sub_once(
            text, "esp32p4_irq_park_secondary",
            "int esp32p4_irq_cpu_starting(unsigned int cpu);\n"
            "#else\n"
            "static inline int esp32p4_irq_cpu_starting(unsigned int cpu) { return 0; }\n",
            "int esp32p4_irq_cpu_starting(unsigned int cpu);\n"
            "#ifdef CONFIG_HOTPLUG_CPU\n"
            "void __iomem *esp32p4_irq_park_secondary(void);\n"
            "void esp32p4_irq_wake_secondary(void);\n"
            "#endif\n"
            "#else\n"
            "static inline int esp32p4_irq_cpu_starting(unsigned int cpu) { return 0; }\n"
            "#ifdef CONFIG_HOTPLUG_CPU\n"
            "static inline void __iomem *esp32p4_irq_park_secondary(void) { return NULL; }\n"
            "static inline void esp32p4_irq_wake_secondary(void) {}\n"
            "#endif\n",
            "irq-esp-clic-p4.h hotplug helpers")
        hdr.write_text(text, encoding="utf-8")

    clic = linux_dir / "drivers" / "irqchip" / "irq-esp-clic-p4.c"
    if clic.is_file():
        text = clic.read_text(encoding="utf-8")
        text = _sub_once(
            text, "esp32p4_irq_park_secondary",
            "static struct fwnode_handle *p4_intc_hwnode(void)\n",
            "#if defined(CONFIG_SMP) && defined(CONFIG_HOTPLUG_CPU)\n"
            "void __iomem *esp32p4_irq_park_secondary(void)\n"
            "{\n"
            "\tunsigned int hart = csr_read(CSR_MHARTID);\n"
            "\tunsigned int slot;\n"
            "\tvoid __iomem *reg;\n\n"
            "\tif (!p4_clic || !p4_ipi || hart != 1)\n"
            "\t\treturn NULL;\n"
            "\tif (esp32p4_clic_rev1)\n"
            "\t\twritel(0x1f000000, p4_clic + 8);\n"
            "\telse\n"
            "\t\tcsr_write(0x347, 0x1f);\n"
            "\tfor (slot = 0; slot < P4_SLOTS; slot++) {\n"
            "\t\treg = p4_slot_reg(hart, slot);\n"
            "\t\twriteb(0, reg + 1);\n"
            "\t\twriteb(0, reg);\n"
            "\t}\n"
            "\twritel(0, p4_ipi + P4_IPI_OFFSET(hart));\n"
            "\tp4_route(hart, P4_IPI_SOURCE(hart), P4_IPI_SLOT);\n"
            "\treg = p4_slot_reg(hart, P4_IPI_SLOT);\n"
            "\twriteb(P4_CLIC_ATTR_M_LEVEL, reg + 2);\n"
            "\twriteb(0xff, reg + 3);\n"
            "\twriteb(1, reg + 1);\n"
            "\treturn p4_ipi + P4_IPI_OFFSET(hart);\n"
            "}\n\n"
            "void esp32p4_irq_wake_secondary(void)\n"
            "{\n"
            "\tif (!p4_ipi)\n"
            "\t\treturn;\n"
            "\twmb();\n"
            "\twritel(1, p4_ipi + P4_IPI_OFFSET(1));\n"
            "}\n"
            "#endif\n\n"
            "static struct fwnode_handle *p4_intc_hwnode(void)\n",
            "irq-esp-clic-p4.c park/wake secondary")
        text = _sub_once(
            text, "IRQCHIP_SKIP_SET_WAKE",
            "static struct irq_chip p4_irq_chip = {\n"
            "\t.name = \"P4-CLIC\",\n",
            "static struct irq_chip p4_irq_chip = {\n"
            "\t.name = \"P4-CLIC\",\n"
            "\t.flags = IRQCHIP_SKIP_SET_WAKE,\n",
            "irq-esp-clic-p4.c skip set_wake")
        clic.write_text(text, encoding="utf-8")

    tmr = linux_dir / "drivers" / "clocksource" / "timer-espressif-systimer-p4.c"
    if tmr.is_file():
        text = tmr.read_text(encoding="utf-8")
        text = _sub_once(
            text, "p4_timer_dying_cpu",
            "static int __init p4_timer_init(struct device_node *node)\n",
            "static int p4_timer_dying_cpu(unsigned int cpu)\n"
            "{\n"
            "\tunsigned int hart = cpuid_to_hartid_map(cpu);\n\n"
            "\tif (hart > 1)\n"
            "\t\treturn -EINVAL;\n"
            "\tdisable_irq_nosync(p4_events[hart].irq);\n"
            "\tp4_event_shutdown(&p4_events[hart].ce);\n"
            "\treturn 0;\n"
            "}\n\n"
            "static int __init p4_timer_init(struct device_node *node)\n",
            "systimer dying cpu callback")
        text = _sub_once(
            text, "p4_timer_starting_cpu, p4_timer_dying_cpu);",
            "\tret = cpuhp_setup_state(CPUHP_AP_RISCV_TIMER_STARTING,\n"
            "\t\t\t\t\"clockevents/esp32p4:starting\",\n"
            "\t\t\t\tp4_timer_starting_cpu, NULL);\n",
            "\tret = cpuhp_setup_state(CPUHP_AP_RISCV_TIMER_STARTING,\n"
            "\t\t\t\t\"clockevents/esp32p4:starting\",\n"
            "\t\t\t\tp4_timer_starting_cpu, p4_timer_dying_cpu);\n",
            "systimer register dying callback")
        tmr.write_text(text, encoding="utf-8")

    smp = linux_dir / "arch" / "riscv" / "kernel" / "esp32p4_smp.c"
    if smp.is_file():
        text = smp.read_text(encoding="utf-8")
        text = _sub_once(
            text, "#include <linux/irqchip/irq-esp-clic-p4.h>",
            "#include <linux/soc/espressif/esp32p4.h>\n",
            "#include <linux/soc/espressif/esp32p4.h>\n"
            "#include <linux/irqchip/irq-esp-clic-p4.h>\n",
            "esp32p4_smp clic header")
        text = _sub_once(
            text, "P4_PARK_LPRAM",
            "#define P4_SECONDARY_ARGS\t0x50108100u\n",
            "#define P4_PARK_LPRAM\t\t0x50108080u\n"
            "#define P4_SECONDARY_ARGS\t0x50108100u\n",
            "esp32p4_smp park lpram addr")
        text = _sub_once(
            text, "writel(readl(clock) | P4_CORE1_CLK_EN, clock);\n\t\twritel(readl(reset)",
            "\t\t/* The rev3.x ROM may already run CPU1: reset it cleanly. */\n"
            "\t\twritel(readl(reset) | P4_CORE1_RESET, reset);\n",
            "\t\t/* The rev3.x ROM may already run CPU1: reset it cleanly. */\n"
            "\t\twritel(readl(clock) | P4_CORE1_CLK_EN, clock);\n"
            "\t\twritel(readl(reset) | P4_CORE1_RESET, reset);\n",
            "re-enable CPU1 clock before L1 ICache invalidate")
        text = _sub_once(
            text, '.pushsection .text,\\"ax\\"',
            'asm(".pushsection .init.text,\\"ax\\"\\n"',
            'asm(".pushsection .text,\\"ax\\"\\n"',
            "esp32p4_secondary_stub to .text")
        text = _sub_once(
            text, "static phys_addr_t p4_dram_base;",
            "\tphys_addr_t base = memblock_start_of_DRAM();\n"
            "\tphys_addr_t size = memblock_end_of_DRAM() - base;\n",
            "\tstatic phys_addr_t p4_dram_base;\n"
            "\tstatic phys_addr_t p4_dram_size;\n"
            "\tphys_addr_t base, size;\n"
            "\tif (!p4_dram_size) {\n"
            "\t\tp4_dram_base = memblock_start_of_DRAM();\n"
            "\t\tp4_dram_size = memblock_end_of_DRAM() - p4_dram_base;\n"
            "\t}\n"
            "\tbase = p4_dram_base;\n"
            "\tsize = p4_dram_size;\n",
            "cache memblock DRAM bounds for CPU1 hotplug")
        text = _sub_once(
            text, "if (readl(args + 12) == 1)",
            "\tif (hart != 1 || !len || len > P4_SECONDARY_ARGS - P4_SECONDARY_LPRAM ||\n"
            "\t    base != 0x48000000 || (size != SZ_16M && size != SZ_32M && size != SZ_64M))\n"
            "\t\treturn -EINVAL;\n",
            "\tif (hart != 1 || !len || len > P4_PARK_LPRAM - P4_SECONDARY_LPRAM ||\n"
            "\t    base != 0x48000000 || (size != SZ_16M && size != SZ_32M && size != SZ_64M))\n"
            "\t\treturn -EINVAL;\n\n"
            "#ifdef CONFIG_HOTPLUG_CPU\n"
            "\t/* Hotplug re-online: wake CPU1 parked in LP SRAM WFI via IPI. */\n"
            "\tif (readl(args + 12) == 1) {\n"
            "\t\twritel(1, args + 16);\n"
            "\t\tasm volatile(\"fence iorw, iorw\" ::: \"memory\");\n"
            "\t\tesp32p4_irq_wake_secondary();\n"
            "\t\treturn readl_poll_timeout_atomic(args + 12, status,\n"
            "\t\t\t\t\t\t status == 0, 1, 100000);\n"
            "\t}\n"
            "#endif\n",
            "esp32p4_boot_secondary LP SRAM wake path")
        text = _sub_once(
            text, "writel(0, args + 12);",
            "\twritel(0, args + 8);\n",
            "\twritel(0, args + 8);\n"
            "\twritel(0, args + 12);\n"
            "\twritel(0, args + 16);\n",
            "esp32p4_boot_secondary init park args")
        if "esp32p4_stop_secondary" not in text:
            text += (
                "\n#ifdef CONFIG_HOTPLUG_CPU\n"
                "extern const u8 esp32p4_park_stub[];\n"
                "extern const u8 esp32p4_park_stub_end[];\n\n"
                "asm(\".pushsection .text,\\\"ax\\\"\\n\"\n"
                "    \".balign 4\\n\"\n"
                "    \".global esp32p4_park_stub, esp32p4_park_stub_end\\n\"\n"
                "    \"esp32p4_park_stub:\\n\"\n"
                "    \"sw zero, 0(a1)\\n\"\n"
                "    \"li t0, 1\\n\"\n"
                "    \"sw t0, 12(a0)\\n\"\n"
                "    \"fence iorw, iorw\\n\"\n"
                "    \"1: wfi\\n\"\n"
                "    \"lw t1, 16(a0)\\n\"\n"
                "    \"bnez t1, 2f\\n\"\n"
                "    \"sw zero, 0(a1)\\n\"\n"
                "    \"fence iorw, iorw\\n\"\n"
                "    \"j 1b\\n\"\n"
                "    \"2: sw zero, 16(a0)\\n\"\n"
                "    \"sw zero, 0(a1)\\n\"\n"
                "    \"sw zero, 12(a0)\\n\"\n"
                "    \"fence iorw, iorw\\n\"\n"
                "    \"fence.i\\n\"\n"
                "    \"jr a2\\n\"\n"
                "    \"esp32p4_park_stub_end:\\n\"\n"
                "    \".popsection\\n\");\n\n"
                "void esp32p4_stop_secondary(void)\n"
                "{\n"
                "\tvoid __iomem *park = (void __iomem *)P4_PARK_LPRAM;\n"
                "\tsize_t len = esp32p4_park_stub_end - esp32p4_park_stub;\n"
                "\tvoid __iomem *ipi_reg;\n\n"
                "\tlocal_irq_disable();\n"
                "\tcsr_write(CSR_IE, 0);\n"
                "\tipi_reg = esp32p4_irq_park_secondary();\n"
                "\tif (!ipi_reg || !len || len > P4_SECONDARY_ARGS - P4_PARK_LPRAM) {\n"
                "\t\tfor (;;)\n"
                "\t\t\twait_for_interrupt();\n"
                "\t}\n"
                "\tmemcpy_toio(park, esp32p4_park_stub, len);\n"
                "\tasm volatile(\"fence iorw, iorw\\n\\tfence.i\" ::: \"memory\");\n"
                "\t((void (*)(u32, void __iomem *, void *))P4_PARK_LPRAM)(\n"
                "\t\tP4_SECONDARY_ARGS, ipi_reg, esp32p4_secondary_start);\n"
                "\tfor (;;)\n"
                "\t\twait_for_interrupt();\n"
                "}\n\n"
                "int esp32p4_is_secondary_stopped(unsigned int cpu)\n"
                "{\n"
                "\tvoid __iomem *args = (void __iomem *)P4_SECONDARY_ARGS;\n"
                "\tu32 status;\n\n"
                "\tif (cpuid_to_hartid_map(cpu) != 1)\n"
                "\t\treturn -EINVAL;\n"
                "\treturn readl_poll_timeout_atomic(args + 12, status, status == 1,\n"
                "\t\t\t\t\t 10, 200000);\n"
                "}\n"
                "#endif\n"
            )
        smp.write_text(text, encoding="utf-8")

    ops = linux_dir / "arch" / "riscv" / "kernel" / "cpu_ops_spinwait.c"
    if ops.is_file():
        text = ops.read_text(encoding="utf-8")
        text = _sub_once(
            text, "esp32p4_stop_secondary",
            "#ifdef CONFIG_ESP32P4_XIP\n"
            "extern int esp32p4_boot_secondary(unsigned int hart);\n"
            "#endif\n",
            "#ifdef CONFIG_ESP32P4_XIP\n"
            "extern int esp32p4_boot_secondary(unsigned int hart);\n"
            "#ifdef CONFIG_HOTPLUG_CPU\n"
            "extern void esp32p4_stop_secondary(void);\n"
            "extern int esp32p4_is_secondary_stopped(unsigned int cpu);\n"
            "#endif\n"
            "#endif\n",
            "cpu_ops_spinwait externs")
        text = _sub_once(
            text, ".cpu_stop\t= esp32p4_stop_secondary",
            "const struct cpu_operations cpu_ops_spinwait = {\n"
            "\t.cpu_start\t= spinwait_cpu_start,\n"
            "};\n",
            "const struct cpu_operations cpu_ops_spinwait = {\n"
            "\t.cpu_start\t= spinwait_cpu_start,\n"
            "#if defined(CONFIG_HOTPLUG_CPU) && defined(CONFIG_ESP32P4_XIP)\n"
            "\t.cpu_stop\t= esp32p4_stop_secondary,\n"
            "\t.cpu_is_stopped\t= esp32p4_is_secondary_stopped,\n"
            "#endif\n"
            "};\n",
            "cpu_ops_spinwait hotplug callbacks")
        ops.write_text(text, encoding="utf-8")

    cf = linux_dir / "arch" / "riscv" / "mm" / "cacheflush.c"
    if cf.is_file():
        text = cf.read_text(encoding="utf-8")
        text = _sub_once(
            text, "/* CPU1 invalidates full L1I on hotplug online */",
            "\tBUILD_BUG_ON(IS_ENABLED(CONFIG_HOTPLUG_CPU));\n",
            "\t/* CPU1 invalidates full L1I on hotplug online */\n",
            "cacheflush allow HOTPLUG_CPU")
        cf.write_text(text, encoding="utf-8")

    se = linux_dir / "arch" / "riscv" / "kernel" / "suspend_entry.S"
    if se.is_file():
        text = se.read_text(encoding="utf-8")
        text = _sub_once(
            text, "!defined(CONFIG_ESP32P4_MMU)",
            "#ifdef CONFIG_MMU\n#ifdef CONFIG_SOC_ESP32S31\n",
            "#if defined(CONFIG_MMU) && !defined(CONFIG_ESP32P4_MMU)\n#ifdef CONFIG_SOC_ESP32S31\n",
            "suspend_entry skip relocate_enable_mmu on ESP32-P4 MMU")
        se.write_text(text, encoding="utf-8")


def patch_esp32p4_pmp32(linux_dir: Path) -> None:
    """Use all 32 PMP entries of ESP32-P4 rev3.x for the MMU emulation."""
    hdr = linux_dir / "arch" / "riscv" / "include" / "asm" / "esp32p4_pmp_range.h"
    mmu = linux_dir / "arch" / "riscv" / "mm" / "esp32p4_mmu.c"
    if not hdr.is_file() or not mmu.is_file():
        return
    text = hdr.read_text(encoding="utf-8")
    text = _sub_once(
        text, "#define P4_PMP_SLOTS\t\t32U",
        "#define P4_PMP_SLOTS\t\t16U\n",
        "/* Compile-time maximum; rev1.x implements 16, rev3.x 32 (runtime). */\n"
        "#define P4_PMP_SLOTS\t\t32U\n",
        "P4_PMP_SLOTS")
    hdr.write_text(text, encoding="utf-8")

    text = mmu.read_text(encoding="utf-8")
    if "p4_pmp_nr_impl" not in text:
        start = text.index("static inline void p4_write_pmpaddr(int idx, u32 val)")
        end = text.index("static void p4_pmp_clear_slot(int idx)")
        text = text[:start] + PMP_ACCESSORS_32 + "\n" + text[end:]
        if "#include <linux/soc/espressif/esp32p4.h>" not in text:
            text = text.replace("#include <asm/esp32p4_mmu.h>\n",
                                "#include <asm/esp32p4_mmu.h>\n#include <linux/soc/espressif/esp32p4.h>\n", 1)
    text = _sub_once(
        text, "for (word = 0; word < p4_pmp_cfg_words(); word++)\n\t\tp4_write_pmpcfg",
        "\tfor (word = 0; word < P4_PMP_CFG_WORDS; word++)\n\t\tp4_write_pmpcfg(word, state->pmp_cfg_static[word]);\n",
        "\tfor (word = 0; word < p4_pmp_cfg_words(); word++)\n\t\tp4_write_pmpcfg(word, state->pmp_cfg_static[word]);\n",
        "clear_dyn loop")
    text = _sub_once(
        text, "GENMASK(p4_pmp_nr_impl() - 1, 0)",
        "\tunsigned long available = GENMASK(P4_PMP_SLOTS - 1, 0);\n",
        "\tunsigned long available = GENMASK(p4_pmp_nr_impl() - 1, 0);\n",
        "init_cpu available")
    text = _sub_once(
        text, "for (word = 0; word < p4_pmp_cfg_words(); word++) {",
        "\tfor (word = 0; word < P4_PMP_CFG_WORDS; word++) {\n\t\tu32 cfg = p4_read_pmpcfg(word);\n",
        "\tfor (word = 0; word < p4_pmp_cfg_words(); word++) {\n\t\tu32 cfg = p4_read_pmpcfg(word);\n",
        "init_cpu cfg loop")
    text = _sub_once(
        text, "dynamic PMP slots on CPU%u",
        "\tp4_pmp_table_reset(&state->pmp_table, state->pmp_nr_slots);\n\n\tasm volatile(\"fence iorw, iorw\" ::: \"memory\");\n}\n",
        "\tp4_pmp_table_reset(&state->pmp_table, state->pmp_nr_slots);\n"
        "\tpr_info(\"esp32p4-mmu: %u of %u PMP entries used as dynamic PMP slots on CPU%u\\n\",\n"
        "\t\tstate->pmp_nr_slots, p4_pmp_nr_impl(), cpu);\n\n"
        "\tasm volatile(\"fence iorw, iorw\" ::: \"memory\");\n}\n",
        "init_cpu report")
    mmu.write_text(text, encoding="utf-8")


def patch_esp32p4_usbphy_rev3(linux_dir: Path) -> None:
    """ESP32-P4 rev3.x OTG-HS PHY: software D+/D- 15k host pulldowns.

    ESP-IDF usb_utmi_ll_enable_data_pulldowns(): "On ESP32-P4 v3+, pulldowns
    are no longer controlled by USB-OTG peripheral and must be controlled by
    software via LP_SYS registers" (LP_SYS.hp_usb_otghs_phy_ctrl bits 1/2).
    Without them a host port with nothing attached reports a phantom
    full-speed connect and XactErr.
    """
    phy = linux_dir / "drivers" / "phy" / "phy-espressif-usb.c"
    if not phy.is_file():
        return
    text = phy.read_text(encoding="utf-8")
    anchor = "static const struct of_device_id espressif_usb_phy_of_match[] = {\n"
    text = _sub_once(
        text, "esp32p4_rev3_phy", anchor,
        "/* P4 rev3.x: D+/D- host pulldowns in LP_SYS.HP_USB_OTGHS_PHY_CTRL[2:1]. */\n"
        "static const struct espressif_usb_phy_variant esp32p4_rev3_phy = {\n"
        "\t.refclk = ESP32P4_USB_PHYREF_CLK_EN,\n"
        "\t.phy_reset = ESP32P4_USB_PHY_RST_EN,\n"
        "\t.core_reset = ESP32P4_USB_CORE_RST_EN,\n"
        "\t.suspendm = ESP32P4_USB_OTG_SUSPENDM,\n"
        "\t.pulldowns = BIT(1) | BIT(2),\n"
        "\t.external_bus_clock = true,\n"
        "};\n\n" + anchor,
        "rev3 PHY variant")
    text = _sub_once(
        text, '"espressif,esp32p4-rev3-usb-phy"',
        '\t{ .compatible = "espressif,esp32p4-rev1-usb-phy", .data = &esp32p4_rev1_phy },\n',
        '\t{ .compatible = "espressif,esp32p4-rev1-usb-phy", .data = &esp32p4_rev1_phy },\n'
        '\t{ .compatible = "espressif,esp32p4-rev3-usb-phy", .data = &esp32p4_rev3_phy },\n',
        "rev3 PHY of_match")
    phy.write_text(text, encoding="utf-8")


def patch_esp32p4_ahb_gdma_window(linux_dir: Path) -> None:
    """AHB-GDMA access window = ESP-IDF ahb_dma_ll_set_default_memory_range().

    The base driver limits AHB-DMA to [0x48000000, 0x4ff3ffff], i.e. PSRAM
    plus the rev1.x low SRAM window. On rev3.x all usable HP SRAM (and the
    coherent DMA pool holding the GDMA descriptors) lies above 0x4ff40000,
    so descriptor fetches were rejected and I2S playback never started.
    """
    gdma = linux_dir / "drivers" / "dma" / "espressif-gdma-ahb.c"
    if not gdma.is_file():
        return
    text = gdma.read_text(encoding="utf-8")
    text = _sub_once(
        text, "ahb_dma_ll_set_default_memory_range()",
        "\t.mem_first = 0x48000000,\n\t.mem_last = 0x4ff3ffff,\n",
        "\t/* ESP-IDF ahb_dma_ll_set_default_memory_range(): L2MEM, L2ROM,\n"
        "\t * MSPI flash and PSRAM. */\n"
        "\t.mem_first = 0x40000000,\n\t.mem_last = 0x4ffc0000,\n",
        "AHB GDMA window")
    gdma.write_text(text, encoding="utf-8")


def patch_esp32p4_irq_level_drop(linux_dir: Path) -> None:
    """Drop the CLIC interrupt level at IRQ entry (SMP deaf-hart fix).

    Taking an interrupt raises mintstatus.mil to the interrupt's level and
    only an IRQ-class mret lowers it.  The base exit path unwinds it on
    returns to user, but an IRQ that ends in schedule() to the idle task or
    a kernel thread never executes that mret, so the hart stays at mil=0xff
    and ignores every later interrupt, including IPIs.  CPU0 then spins in
    smp_call_function_many_cond() (flush_icache_all on exec) and the whole
    board freezes.  Linux never nests levels, so drop mil to 0 right after
    the frame is saved, with an mret to the next instruction (INT=1, MPP=M,
    MPIE=0, MPIL=0; MIE stays 0).  Same approach as m5stamp-p4-c6-linux
    patch 0079 (issue #5); the exit path rebuilds mcause from pt_regs.
    """
    entry = linux_dir / "arch" / "riscv" / "kernel" / "entry.S"
    if not entry.is_file():
        return
    text = entry.read_text(encoding="utf-8")
    old = "\tcall do_irq\n\tj ret_from_exception\n"
    new = (
        "#ifdef CONFIG_SOC_ESP32P4\n"
        "\t/* CoreP4X: drop the CLIC level now (see wire-kernel-drivers.py\n"
        "\t * patch_esp32p4_irq_level_drop).  t0 is saved in pt_regs. */\n"
        "\tla   t0, .Lp4_irq_level0\n"
        "\tcsrw CSR_EPC, t0\n"
        "\tli   t0, 0xb0000000 /* INT=1, MPP=M, MPIE=0, MPIL=0 */\n"
        "\tcsrw CSR_CAUSE, t0\n"
        "\tmret\n"
        ".Lp4_irq_level0:\n"
        "#endif\n"
        + old)
    text = _sub_once(text, ".Lp4_irq_level0:", old, new, "IRQ level drop")
    entry.write_text(text, encoding="utf-8")


def patch_esp32p4_usj_hostless(linux_dir: Path) -> None:
    """Never let USB-Serial-JTAG output block when no host drains it.

    Booting from Faces 3 battery power with no USB cable, the IN endpoint
    fills after 64 bytes and never empties.  The base console waited up to
    one second (on jiffies, with the port lock held and IRQs off) per
    character, the p4usj boot console spun 4M loops per character, and tty
    writers to /dev/console (rcS, getty) blocked forever on the full xmit
    buffer, so neither fbcon output nor the tty1 getty ever appeared.

    Latch "host absent" after 50 ms without the endpoint draining, then
    discard console output and the tty xmit buffer until the endpoint is
    free again (host attached and reading), at which point output resumes.
    """
    usj = linux_dir / "arch" / "riscv" / "include" / "asm" / "esp32p4_usj_early.h"
    if usj.is_file():
        text = usj.read_text(encoding="utf-8")
        text = _sub_once(
            text, "p4_usj_early_dead",
            "static inline void p4_usj_early_putc(char c)\n{\n"
            "\tvolatile unsigned int *usj = (volatile unsigned int *)0x500d2000UL;\n"
            "\tunsigned int guard = 1u << 22;\n\n"
            "\t/* EP1_CONF bit1: IN endpoint free. Never block without a host. */\n"
            "\twhile (!(usj[1] & 2))\n"
            "\t\tif (!--guard)\n"
            "\t\t\treturn;\n",
            "/* Set once the host stopped draining; cleared when it drains again. */\n"
            "static int p4_usj_early_dead;\n\n"
            "static inline void p4_usj_early_putc(char c)\n{\n"
            "\tvolatile unsigned int *usj = (volatile unsigned int *)0x500d2000UL;\n"
            "\tunsigned int guard = 1u << 20;\n\n"
            "\t/* EP1_CONF bit1: IN endpoint free. Never block without a host:\n"
            "\t * after one timeout drop output until the endpoint drains. */\n"
            "\tif (p4_usj_early_dead && !(usj[1] & 2))\n"
            "\t\treturn;\n"
            "\twhile (!(usj[1] & 2))\n"
            "\t\tif (!--guard) {\n"
            "\t\t\tp4_usj_early_dead = 1;\n"
            "\t\t\treturn;\n"
            "\t\t}\n"
            "\tp4_usj_early_dead = 0;\n",
            "p4usj host-absent latch")
        usj.write_text(text, encoding="utf-8")

    acm = linux_dir / "drivers" / "tty" / "serial" / "esp32_acm.c"
    if not acm.is_file():
        return
    text = acm.read_text(encoding="utf-8")
    text = _sub_once(
        text, "esp32s3_acm_stalled",
        "static struct uart_port *esp32s3_acm_ports[UART_NR];\n",
        "static struct uart_port *esp32s3_acm_ports[UART_NR];\n\n"
        "/*\n * CoreP4X: no host draining the IN endpoint (battery boot without a USB\n"
        " * cable, or ttyACM not opened).  Set after 50 ms without progress; output\n"
        " * is then discarded until the endpoint is free again.  One USJ per SoC.\n */\n"
        "static bool esp32s3_acm_stalled;\n"
        "static struct timer_list esp32s3_acm_tx_wd;\n"
        "static struct uart_port *esp32s3_acm_tx_wd_port;\n"
        "#define ESP32S3_ACM_STALL_US\t50000\n"
        "#define ESP32S3_ACM_WD_MS\t100\n",
        "stall state")
    # tx_empty: report empty while stalled so close/tcdrain never waits.
    text = _sub_once(
        text, "esp32s3_acm_stalled ||",
        "\treturn esp32s3_acm_tx_fifo_cnt(port) == 0 ? TIOCSER_TEMT : 0;\n",
        "\treturn esp32s3_acm_stalled || esp32s3_acm_tx_fifo_cnt(port) == 0 ?\n"
        "\t       TIOCSER_TEMT : 0;\n",
        "tx_empty")
    text = _sub_once(
        text, "ESP32S3_ACM_STALL_US; i++",
        "\tunsigned long timeout = jiffies + HZ;\n\n"
        "\twhile (!esp32s3_acm_tx_fifo_free(port)) {\n"
        "\t\tif (time_after(jiffies, timeout)) {\n"
        "\t\t\tdev_warn(port->dev, \"timeout waiting for TX FIFO\\n\");\n"
        "\t\t\treturn;\n"
        "\t\t}\n"
        "\t\tcpu_relax();\n"
        "\t}\n",
        "\tunsigned int i;\n\n"
        "\t/* Bounded without jiffies: console writes run with IRQs off. */\n"
        "\tif (!esp32s3_acm_tx_fifo_free(port)) {\n"
        "\t\tif (esp32s3_acm_stalled)\n"
        "\t\t\treturn;\n"
        "\t\tfor (i = 0; i < ESP32S3_ACM_STALL_US; i++) {\n"
        "\t\t\tif (esp32s3_acm_tx_fifo_free(port))\n"
        "\t\t\t\tbreak;\n"
        "\t\t\tudelay(1);\n"
        "\t\t}\n"
        "\t\tif (i == ESP32S3_ACM_STALL_US) {\n"
        "\t\t\tesp32s3_acm_stalled = true;\n"
        "\t\t\treturn;\n"
        "\t\t}\n"
        "\t}\n"
        "\tesp32s3_acm_stalled = false;\n",
        "put_char_sync")
    text = _sub_once(
        text, "esp32s3_acm_drop_pending(port);\n\t\t\treturn;",
        "\tif (!esp32s3_acm_tx_fifo_free(port)) {\n"
        "\t\tesp32s3_acm_enable_tx_irq(port);\n"
        "\t\treturn;\n"
        "\t}\n",
        "\tif (!esp32s3_acm_tx_fifo_free(port)) {\n"
        "\t\tif (esp32s3_acm_stalled) {\n"
        "\t\t\tesp32s3_acm_drop_pending(port);\n"
        "\t\t\treturn;\n"
        "\t\t}\n"
        "\t\tesp32s3_acm_enable_tx_irq(port);\n"
        "\t\tif (port == esp32s3_acm_tx_wd_port)\n"
        "\t\t\tmod_timer(&esp32s3_acm_tx_wd,\n"
        "\t\t\t\t  jiffies + msecs_to_jiffies(ESP32S3_ACM_WD_MS));\n"
        "\t\treturn;\n"
        "\t}\n"
        "\tesp32s3_acm_stalled = false;\n",
        "transmit_buffer stall")
    helpers = (
        "/* Discard what no host will read; wake writers blocked on a full buffer. */\n"
        "static void esp32s3_acm_drop_pending(struct uart_port *port)\n{\n"
        "\tunsigned int n = kfifo_len(&port->state->port.xmit_fifo);\n\n"
        "\tif (n)\n\t\tuart_xmit_advance(port, n);\n"
        "\tuart_write_wakeup(port);\n}\n\n")
    text = _sub_once(
        text, "static void esp32s3_acm_drop_pending",
        "static void esp32s3_acm_transmit_buffer(struct uart_port *port)\n{\n",
        helpers +
        "static void esp32s3_acm_transmit_buffer(struct uart_port *port)\n{\n",
        "drop helper")
    text = _sub_once(
        text, "static void esp32s3_acm_tx_wd_fn",
        "static irqreturn_t esp32s3_acm_int(int irq, void *dev_id)\n",
        "/* IN_EMPTY never fires without a host: re-check from a timer. */\n"
        "static void esp32s3_acm_tx_wd_fn(struct timer_list *t)\n{\n"
        "\tstruct uart_port *port = esp32s3_acm_tx_wd_port;\n"
        "\tunsigned long flags;\n\n"
        "\tif (!port || !port->state)\n\t\treturn;\n"
        "\tuart_port_lock_irqsave(port, &flags);\n"
        "\tif (!esp32s3_acm_tx_fifo_free(port))\n"
        "\t\tesp32s3_acm_stalled = true;\n"
        "\tesp32s3_acm_transmit_buffer(port);\n"
        "\tuart_port_unlock_irqrestore(port, flags);\n}\n\n"
        "static irqreturn_t esp32s3_acm_int(int irq, void *dev_id)\n",
        "tx watchdog")
    text = _sub_once(
        text, "timer_setup(&esp32s3_acm_tx_wd",
        "\tesp32s3_acm_ports[port->line] = port;\n",
        "\tesp32s3_acm_ports[port->line] = port;\n"
        "\tif (!esp32s3_acm_tx_wd_port) {\n"
        "\t\ttimer_setup(&esp32s3_acm_tx_wd, esp32s3_acm_tx_wd_fn, 0);\n"
        "\t\tesp32s3_acm_tx_wd_port = port;\n"
        "\t}\n",
        "probe timer")
    acm.write_text(text, encoding="utf-8")


def patch_esp32p4_boot_crumb(linux_dir: Path) -> None:
    """Continue the SPL/U-Boot boot breadcrumb in LP SRAM (0x5010fff0).

    Word 0xB007_CCSS (CC boot counter, SS last stage).  Kernel stages:
    0x60 setup_arch, 0x70 ST7102 panel on, 0x80 Faces Keyboard3 attached.
    SPL prints the previous boot's word, so a console-less (battery) boot
    that stops somewhere can be located after a USB reset.
    """
    dbg = linux_dir / "arch" / "riscv" / "kernel" / "esp32p4_debug.c"
    if dbg.is_file():
        text = dbg.read_text(encoding="utf-8")
        text = _sub_once(
            text, "void p4_boot_crumb(",
            "void __init p4_usj_bootcon_register(void)\n{\n",
            "/* Boot breadcrumb in LP SRAM; see wire-kernel-drivers.py. */\n"
            "void p4_boot_crumb(unsigned int stage)\n{\n"
            "\tvolatile u32 *w = (volatile u32 *)0x5010fff0UL;\n"
            "\tu32 v = *w;\n\n"
            "\tif ((v & 0xffff0000U) != 0xb0070000U)\n"
            "\t\tv = 0xb0070000U;\n"
            "\t*w = (v & ~0xffU) | (stage & 0xffU);\n"
            "}\nEXPORT_SYMBOL_GPL(p4_boot_crumb);\n\n"
            "void __init p4_usj_bootcon_register(void)\n{\n"
            "\tp4_boot_crumb(0x60);\n",
            "boot crumb helper")
        dbg.write_text(text, encoding="utf-8")
    dsi = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.c"
    if dsi.is_file():
        text = dsi.read_text(encoding="utf-8")
        text = _sub_once(
            text, "p4_boot_crumb(0x70)",
            "\tdev_info(dsi->dev, \"ST7102 panel on\\n\");\n",
            "\tdev_info(dsi->dev, \"ST7102 panel on\\n\");\n"
            "\t{\n\t\textern void p4_boot_crumb(unsigned int stage);\n\n"
            "\t\tp4_boot_crumb(0x70);\n\t}\n",
            "panel-on crumb")
        dsi.write_text(text, encoding="utf-8")

BOOT_CHIME_HELPER = """
/*
 * U-Boot plays the CoreP4X power-on chime with AHB GDMA channel 1 -> I2S0
 * and keeps streaming while Linux boots.  It leaves BOOT_CHIME_MAGIC in
 * LP SRAM; drivers that reset I2S0, the AHB GDMA, ES8311 or the speaker
 * amplifier call this first so the chime is not cut short.
 */
#define P4_BOOT_CHIME_FLAG	0x5010ffd8UL
#define P4_BOOT_CHIME_MAGIC	0xc4e1b007U
#define P4_AHB_GDMA_CH1_TX_RAW	0x50085040UL	/* OUT_TOTAL_EOF = bit 3 */

void p4_boot_chime_wait(void)
{
	static DEFINE_MUTEX(lock);
	static bool done;
	void __iomem *flag, *raw;
	unsigned int ms = 0;

	mutex_lock(&lock);
	if (done)
		goto out;
	done = true;
	flag = ioremap(P4_BOOT_CHIME_FLAG, 4);
	if (!flag)
		goto out;
	if (readl(flag) == P4_BOOT_CHIME_MAGIC) {
		raw = ioremap(P4_AHB_GDMA_CH1_TX_RAW, 4);
		while (raw && ms < 1500 && !(readl(raw) & BIT(3))) {
			msleep(10);
			ms += 10;
		}
		if (raw)
			iounmap(raw);
		msleep(20);	/* let the FIFO drain into the silence tail */
		writel(0, flag);
		pr_info("p4: waited %u ms for the boot chime\\n", ms);
	}
	iounmap(flag);
out:
	mutex_unlock(&lock);
}
EXPORT_SYMBOL_GPL(p4_boot_chime_wait);
"""

BOOT_CHIME_CALL = (
    "\t{\n\t\textern void p4_boot_chime_wait(void);\n\n"
    "\t\tp4_boot_chime_wait();\n\t}\n"
)


def patch_esp32p4_boot_chime(linux_dir: Path) -> None:
    """Hold off audio resets until the U-Boot power-on chime has finished.

    See board/espressif/esp32p4/boot-chime.c in the bundled U-Boot patch.
    """
    def edit(rel: str, marker: str, old: str, new: str, what: str) -> None:
        p = linux_dir / rel
        if not p.is_file():
            raise RuntimeError(f"boot chime: {rel} not found")
        text = p.read_text(encoding="utf-8")
        if marker in text:
            return
        if old not in text:
            raise RuntimeError(f"boot chime: anchor not found in {rel}: {what}")
        p.write_text(text.replace(old, new, 1), encoding="utf-8")

    dbg = "arch/riscv/kernel/esp32p4_debug.c"
    edit(dbg, "#include <linux/delay.h>\n#include <linux/mutex.h>",
         "#include <linux/io.h>\n",
         "#include <linux/io.h>\n#include <linux/delay.h>\n#include <linux/mutex.h>\n",
         "includes")
    edit(dbg, "void p4_boot_chime_wait(void)",
         "EXPORT_SYMBOL_GPL(p4_boot_crumb);\n",
         "EXPORT_SYMBOL_GPL(p4_boot_crumb);\n" + BOOT_CHIME_HELPER,
         "helper")
    reset = "\tret = reset_control_reset(rst);\n"
    edit("drivers/dma/espressif-gdma-ahb.c", "p4_boot_chime_wait", reset,
         BOOT_CHIME_CALL + reset, "GDMA reset")
    edit("sound/soc/espressif/esp32s31-i2s.c", "p4_boot_chime_wait", reset,
         BOOT_CHIME_CALL + reset, "I2S reset")
    amp = "\tpriv->gpiod_enable = devm_gpiod_get_optional(dev, \"enable\",\n"
    edit("sound/soc/codecs/simple-amplifier.c", "p4_boot_chime_wait", amp,
         BOOT_CHIME_CALL + amp, "amplifier enable gpio")
    es = "\tes8311_reset(component, true);\n\tes8311_reset(component, false);\n"
    edit("sound/soc/codecs/es8311.c", "p4_boot_chime_wait", es,
         BOOT_CHIME_CALL + es, "ES8311 reset")


def patch_esp32p4fb_user_mmap_flush(linux_dir: Path) -> None:
    """Write back the user mapping of /dev/fb0, not only the kernel alias.

    The ESP32-P4 caches are tagged by the PSRAM window address, so pixels a
    process writes through its fb mmap sit in different cache lines than the
    kernel's 0x49000000 alias that the 50 ms ticker flushed. Only lines that
    happened to be evicted reached PSRAM, and the panel showed stripes.
    """
    def sub(path: Path, marker: str, old: str, new: str, what: str) -> None:
        text = path.read_text(encoding="utf-8")
        if marker in text:
            return
        if old not in text:
            raise RuntimeError(f"{path.name} anchor not found: {what}")
        path.write_text(text.replace(old, new, 1), encoding="utf-8")

    cache = linux_dir / "drivers" / "cache" / "esp32p4_cache.c"
    hdr = linux_dir / "include" / "linux" / "soc" / "espressif" / "esp32p4.h"
    fbc = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4fb.c"
    if not (cache.is_file() and hdr.is_file() and fbc.is_file()):
        return
    sub(cache, "esp32p4_vm_cache_writeback(",
        "EXPORT_SYMBOL_GPL(esp32p4_vm_cache_wb_inval);\n",
        "EXPORT_SYMBOL_GPL(esp32p4_vm_cache_wb_inval);\n\n"
        "/* Write back L1D and L2 for a PSRAM window range; nothing is dropped. */\n"
        "int esp32p4_vm_cache_writeback(u32 start, u32 size)\n"
        "{\n"
        "\treturn p4_cache_vm_range_op(start, size, P4_CACHE_SYNC_WB, false);\n"
        "}\n"
        "EXPORT_SYMBOL_GPL(esp32p4_vm_cache_writeback);\n",
        "vm writeback export")
    sub(hdr, "esp32p4_vm_cache_writeback(",
        "int esp32p4_vm_cache_wb_inval(u32 start, u32 size);\n",
        "int esp32p4_vm_cache_wb_inval(u32 start, u32 size);\n"
        "int esp32p4_vm_cache_writeback(u32 start, u32 size);\n",
        "vm writeback prototype")
    sub(fbc, "mmap_va;",
        "\tatomic_t mmap_active;\n",
        "\tatomic_t mmap_active;\n"
        "\t/* Last user mapping; its cache lines alias the scanout buffer. */\n"
        "\tunsigned long mmap_va;\n"
        "\tunsigned long mmap_len;\n",
        "p4_fb mmap fields")
    sub(fbc, "esp32p4_vm_cache_writeback(READ_ONCE(fb->mmap_va)",
        "\tp4_fb_flush(fb->info, 0, P4_FB_SIZE);\n"
        "\tschedule_delayed_work(&fb->mmap_flush_work, msecs_to_jiffies(50));\n",
        "\tif (READ_ONCE(fb->mmap_len))\n"
        "\t\tesp32p4_vm_cache_writeback(READ_ONCE(fb->mmap_va),\n"
        "\t\t\t\t\t   READ_ONCE(fb->mmap_len));\n"
        "\tp4_fb_flush(fb->info, 0, P4_FB_SIZE);\n"
        "\tschedule_delayed_work(&fb->mmap_flush_work, msecs_to_jiffies(50));\n",
        "mmap ticker user writeback")
    sub(fbc, "WRITE_ONCE(fb->mmap_va, vma->vm_start);",
        "\tvma->vm_private_data = fb;\n\tvma->vm_ops = &p4_fb_vm_ops;\n",
        "\tWRITE_ONCE(fb->mmap_va, vma->vm_start);\n"
        "\tWRITE_ONCE(fb->mmap_len, size);\n"
        "\tvma->vm_private_data = fb;\n\tvma->vm_ops = &p4_fb_vm_ops;\n",
        "record user mapping")
    sub(fbc, "WRITE_ONCE(fb->mmap_len, 0);",
        "\tif (fb && atomic_dec_and_test(&fb->mmap_active))\n",
        "\tif (fb && atomic_dec_and_test(&fb->mmap_active))\n"
        "\t\tWRITE_ONCE(fb->mmap_len, 0);\n"
        "\tif (fb && !atomic_read(&fb->mmap_active))\n",
        "forget user mapping")


def patch_esp32p4_mmu_lost_stores(linux_dir: Path) -> None:
    """Never invalidate cache lines the other hart may be writing.

    Reading /proc/PID/cmdline (ps, pidof) calls flush_dcache_page() on the
    target's stack page. The base code wrote back and then invalidated the
    target's writable user alias while the target kept running on the other
    hart: stores in between were dropped, and processes crashed at random.
    Revoke and unmap the writable alias first; its owner faults it back in.

    The vmalloc flush had the same write-back + invalidate race on live
    neighbours of freed areas. esp32p4_mmu_update_kernel_pte() already cleans
    each page when its mapping goes away, so that loop is dropped.
    """
    path = linux_dir / "arch" / "riscv" / "mm" / "esp32p4_mmu.c"
    if not path.is_file():
        return
    text = path.read_text(encoding="utf-8")

    def sub(marker: str, old: str, new: str, what: str) -> None:
        nonlocal text
        if marker in text:
            return
        if text.count(old) != 1:
            raise RuntimeError(f"esp32p4_mmu.c anchor not found: {what}")
        text = text.replace(old, new, 1)

    sub("corep4x: revoke writable aliases",
        "void esp32p4_mmu_flush_dcache_folio(unsigned long pfn, unsigned int nr_pages)\n{\n",
        "static void p4_flush_user_slots(struct mm_struct *mm, unsigned int first,\n"
        "\t\t\t\tunsigned int end);\n\n"
        "/* corep4x: revoke writable aliases; callers must not hold p4_hw_lock. */\n"
        "static void p4_unmap_writable_aliases(unsigned long pfn, unsigned int nr_pages)\n"
        "{\n"
        "\tunsigned long flags;\n"
        "\tunsigned int i, s;\n"
        "\tu16 phys_page;\n\n"
        "\tfor (i = 0; i < nr_pages; i++) {\n"
        "\t\tif (!p4_pfn_to_psram_page(pfn + i, &phys_page))\n"
        "\t\t\tcontinue;\n"
        "\t\traw_spin_lock_irqsave(&p4_hw_lock, flags);\n"
        "\t\tfor_each_set_bit(s, p4_hw_installed_bm, P4_MMU_USER_SLOTS)\n"
        "\t\t\tif (p4_hw_installed_phys[s] == phys_page &&\n"
        "\t\t\t    test_bit(s, p4_hw_installed_writable))\n"
        "\t\t\t\tbreak;\n"
        "\t\traw_spin_unlock_irqrestore(&p4_hw_lock, flags);\n"
        "\t\tif (s < P4_MMU_USER_SLOTS)\n"
        "\t\t\tp4_flush_user_slots(NULL, s, s + 1);\n"
        "\t}\n"
        "}\n\n"
        "void esp32p4_mmu_flush_dcache_folio(unsigned long pfn, unsigned int nr_pages)\n{\n",
        "flush_dcache_folio")
    sub("p4_unmap_writable_aliases(pfn, nr_pages);",
        "\tif (!need_lock)\n\t\treturn;\n\n\traw_spin_lock_irqsave(&p4_hw_lock, flags);\n",
        "\tif (!need_lock)\n\t\treturn;\n\n"
        "\tp4_unmap_writable_aliases(pfn, nr_pages);\n\n"
        "\traw_spin_lock_irqsave(&p4_hw_lock, flags);\n",
        "flush_dcache_folio lock")
    sub("corep4x: write back only",
        "\t\t\t    test_bit(s, p4_hw_installed_writable))\n"
        "\t\t\t\tp4_cache_wb_inval_va(P4_MMU_USER_START +\n"
        "\t\t\t\t\t\t     ((u32)s << PAGE_SHIFT),\n"
        "\t\t\t\t\t\t     PAGE_SIZE);\n"
        "\t\t}\n"
        "\t\tp4_cache_wb_inval_va(linear, PAGE_SIZE);\n"
        "\t\tfor_each_set_bit(s, p4_hw_installed_bm, P4_MMU_USER_SLOTS) {\n"
        "\t\t\tif (p4_hw_installed_phys[s] == phys_page)\n",
        "\t\t\t    test_bit(s, p4_hw_installed_writable))\n"
        "\t\t\t\t/* corep4x: write back only; the page came back. */\n"
        "\t\t\t\tesp32p4_vm_cache_writeback(P4_MMU_USER_START +\n"
        "\t\t\t\t\t\t\t   ((u32)s << PAGE_SHIFT),\n"
        "\t\t\t\t\t\t\t   PAGE_SIZE);\n"
        "\t\t}\n"
        "\t\tp4_cache_wb_inval_va(linear, PAGE_SIZE);\n"
        "\t\tfor_each_set_bit(s, p4_hw_installed_bm, P4_MMU_USER_SLOTS) {\n"
        "\t\t\tif (p4_hw_installed_phys[s] == phys_page &&\n"
        "\t\t\t    !test_bit(s, p4_hw_installed_writable))\n",
        "alias write-back")
    sub("corep4x: update_kernel_pte() cleaned",
        "\tunsigned long a;\n\n\tatomic_inc(&st_tlb_flushes);\n"
        "\tif (start < P4_MMU_VMALLOC_START)\n\t\tstart = P4_MMU_VMALLOC_START;\n"
        "\tif (end > P4_MMU_VMALLOC_END)\n\t\tend = P4_MMU_VMALLOC_END;\n"
        "\tfor (a = start & PAGE_MASK; a < end; a += PAGE_SIZE)\n"
        "\t\tp4_cache_wb_inval_va((u32)a, PAGE_SIZE);\n",
        "\t/* corep4x: update_kernel_pte() cleaned every page it unmapped. */\n"
        "\tatomic_inc(&st_tlb_flushes);\n",
        "flush_tlb_kernel_range")
    path.write_text(text, encoding="utf-8")


def patch_esp32p4_flash_cache(linux_dir: Path) -> None:
    """Let esp32p4-flash.c drop stale cache lines of the flash window.

    The base cache helpers accept PSRAM addresses only.
    """
    path = linux_dir / "drivers" / "cache" / "esp32p4_cache.c"
    if not path.is_file():
        return
    text = path.read_text(encoding="utf-8")
    if "esp32p4_flash_cache_invalidate" in text:
        return
    anchor = "static void p4_cache_dma_op(phys_addr_t paddr, size_t size, u32 op)\n"
    if text.count(anchor) != 1:
        raise RuntimeError("esp32p4_cache.c anchor not found: p4_cache_dma_op")
    block = (
        "/* corep4x: flash window only; its lines are never dirty. */\n"
        "int esp32p4_flash_cache_invalidate(u32 start, u32 size);\n"
        "int esp32p4_flash_cache_invalidate(u32 start, u32 size)\n"
        "{\n"
        "\tu32 end = ALIGN(start + size, P4_DMA_CACHE_ALIGN);\n"
        "\tunsigned long flags;\n"
        "\tint ret;\n\n"
        "\tstart = ALIGN_DOWN(start, P4_DMA_CACHE_ALIGN);\n"
        "\tif (start < 0x40000000u || end > 0x41000000u || end <= start ||\n"
        "\t    end - start > SZ_64K)\n"
        "\t\treturn -EINVAL;\n"
        "\traw_spin_lock_irqsave(&p4_cache_engine_lock, flags);\n"
        "\tret = p4_cache_dma_sync(start, end - start, P4_CACHE_L1D,\n"
        "\t\t\t\tP4_CACHE_SYNC_INV);\n"
        "\tif (!ret)\n"
        "\t\tret = p4_cache_dma_sync(start, end - start, P4_CACHE_L2,\n"
        "\t\t\t\t\tP4_CACHE_SYNC_INV);\n"
        "\traw_spin_unlock_irqrestore(&p4_cache_engine_lock, flags);\n"
        "\treturn ret;\n"
        "}\n\n"
    )
    path.write_text(text.replace(anchor, block + anchor, 1), encoding="utf-8")


def patch_esp32p4_clkrst_lock(linux_dir: Path) -> None:
    """One lock for the HP_SYS_CLKRST registers in the clock and DSI drivers.

    Both read, change and write back the same registers (0x18: DSI and SDMMC
    bus clocks, 0x38: DSI PLL reference and SDIO clock edges). The microSD
    probes asynchronously, so a lost update could leave the DSI without its
    clock; the next access to it then hangs both cores at boot.
    """
    clk = linux_dir / "drivers" / "clk" / "clk-esp32p4-peripheral.c"
    dsi = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.c"
    if not clk.is_file() or not dsi.is_file():
        return

    text = clk.read_text(encoding="utf-8")
    if "esp32p4_clkrst_lock" not in text:
        anchor = "struct p4_cc {\n"
        init = "\tspin_lock_init(&cc->lock);\n"
        member = "\tspinlock_t lock;\n"
        for a in (anchor, init, member):
            if text.count(a) != 1:
                raise RuntimeError(f"clk-esp32p4-peripheral.c anchor not found: {a.strip()}")
        text = text.replace(init, "").replace(member, "")
        text = text.replace("&cc->lock", "&esp32p4_clkrst_lock")
        text = text.replace(
            anchor,
            "/* corep4x: shared with esp32p4-dsi.c, which writes the same registers. */\n"
            "extern spinlock_t esp32p4_clkrst_lock;\n"
            "DEFINE_SPINLOCK(esp32p4_clkrst_lock);\n\n" + anchor, 1)
        clk.write_text(text, encoding="utf-8")

    text = dsi.read_text(encoding="utf-8")
    if "esp32p4_clkrst_lock" not in text:
        old = (
            "static void dsi_update_bits(void __iomem *addr, u32 mask, u32 val)\n"
            "{\n"
            "\tu32 tmp = readl(addr);\n\n"
            "\ttmp = (tmp & ~mask) | (val & mask);\n"
            "\twritel(tmp, addr);\n"
            "}\n"
        )
        if text.count(old) != 1:
            raise RuntimeError("esp32p4-dsi.c anchor not found: dsi_update_bits")
        text = text.replace(
            old,
            "/* corep4x: the clock driver's lock, for the HP_SYS_CLKRST registers. */\n"
            "extern spinlock_t esp32p4_clkrst_lock;\n\n"
            "static void dsi_update_bits(void __iomem *addr, u32 mask, u32 val)\n"
            "{\n"
            "\tunsigned long flags;\n"
            "\tu32 tmp;\n\n"
            "\tspin_lock_irqsave(&esp32p4_clkrst_lock, flags);\n"
            "\ttmp = readl(addr);\n"
            "\ttmp = (tmp & ~mask) | (val & mask);\n"
            "\twritel(tmp, addr);\n"
            "\tspin_unlock_irqrestore(&esp32p4_clkrst_lock, flags);\n"
            "}\n", 1)
        dsi.write_text(text, encoding="utf-8")


def patch_slub_tiny_keep_empty(linux_dir: Path) -> None:
    """Let SLUB_TINY keep one empty slab per cache.

    With 64 KiB pages a slab holds up to about a thousand objects. SLUB_TINY frees
    a slab as soon as it is empty and links all its objects again at the next
    allocation, which happened for every small write to a socket. The limit
    counts the slab itself, so 2 keeps the only slab of a cache.
    """
    path = linux_dir / "mm" / "slub.c"
    if not path.is_file():
        return
    text = path.read_text(encoding="utf-8")
    new = (
        "/* corep4x: keep a cache's only slab when it is empty (64 KiB pages). */\n"
        "#define MIN_PARTIAL 2\n#define MAX_PARTIAL 2\n"
    )
    if new in text:
        return
    old = "#define MIN_PARTIAL 0\n#define MAX_PARTIAL 0\n"
    if text.count(old) != 1:
        raise RuntimeError("mm/slub.c anchor not found: SLUB_TINY MIN_PARTIAL")
    path.write_text(text.replace(old, new), encoding="utf-8")


# Buffers that grow with PAGE_SIZE and take megabytes with 64 KiB pages.
# (file, old text, new text, number of places)
SMALL_BUFFER_EDITS = [
    # 192 requests, each with a table of max_segs entries: 3 MB with 1024.
    ("drivers/mmc/host/dw_mmc.c",
     "\t\tmmc->max_segs = host->ring_size;\n",
     "\t\t/* corep4x: 256 KiB per request; every request holds such a table. */\n"
     "\t\tmmc->max_segs = min(host->ring_size, 64);\n", 1),
    ("drivers/mmc/host/dw_mmc.c",
     "mmc->max_seg_size * host->ring_size;\n",
     "mmc->max_seg_size * mmc->max_segs;\n", 1),
    # A reserve of 512 bios with 3 KB of vectors each: 1.6 MB.
    ("fs/iomap/ioend.c",
     "4 * (PAGE_SIZE / SECTOR_SIZE)",
     "4 * (SZ_4K / SECTOR_SIZE) /* corep4x: not PAGE_SIZE */", 1),
    # Metadata blocks are 8 KiB: do not take a page for each.
    ("fs/squashfs/cache.c",
     "entry->data[j] = kmalloc(PAGE_SIZE, GFP_KERNEL);",
     "entry->data[j] = kmalloc(min_t(size_t, block_size, PAGE_SIZE),\n"
     "\t\t\t\t\t\t GFP_KERNEL); /* corep4x */", 1),
    ("fs/squashfs/cache.c",
     "\t\t\t\t\t\tcache->pages, 0);\n",
     "\t\t\t\t\t\tcache->pages,\n"
     "\t\t\t\t\t\tblock_size < PAGE_SIZE ? block_size : 0);\n", 1),
    ("fs/squashfs/zlib_wrapper.c",
     "\tstream->avail_out = PAGE_SIZE;\n\tstream->next_out = squashfs_first_page(output);\n",
     "\t/* corep4x: metadata buffers are smaller than a page. */\n"
     "\tstream->avail_out = min_t(unsigned int, output->length, PAGE_SIZE);\n"
     "\tstream->next_out = squashfs_first_page(output);\n", 1),
    # Hash tables: size them as with 4 KiB pages and take small ones from slab.
    ("mm/mm_init.c",
     "\t\tif (unlikely((numentries * bucketsize) < PAGE_SIZE))\n"
     "\t\t\tnumentries = PAGE_SIZE / bucketsize;\n",
     "\t\t/* corep4x: at least 4 KiB, not one 64 KiB page. */\n"
     "\t\tif (unlikely((numentries * bucketsize) < SZ_4K))\n"
     "\t\t\tnumentries = SZ_4K / bucketsize;\n", 1),
    ("mm/mm_init.c",
     "\t\t} else {\n\t\t\t/*\n\t\t\t * If bucketsize is not a power-of-two, we may free\n",
     "\t\t} else if (size <= PAGE_SIZE / 4) {\n"
     "\t\t\ttable = kmalloc(size, gfp_flags); /* corep4x: never freed */\n"
     "\t\t} else {\n\t\t\t/*\n\t\t\t * If bucketsize is not a power-of-two, we may free\n", 1),
]


def patch_small_buffers(linux_dir: Path) -> None:
    for rel, old, new, count in SMALL_BUFFER_EDITS:
        path = linux_dir / rel
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8")
        if new in text:
            continue
        if text.count(old) != count:
            raise RuntimeError(f"{rel} anchor not found: {old.strip()[:60]}")
        path.write_text(text.replace(old, new), encoding="utf-8")


SHARED_VA_HELPER = """\
/*
 * corep4x: put a shared mapping at the address it already has in another
 * process. The PSRAM MMU is one table for all processes and a page may have a
 * writable mapping at one address only; at different addresses every change of
 * the writer costs two cache write-backs and a new MMU entry per 64 KiB page.
 */
static bool p4_va_find_shared(struct file *filp, unsigned long pgoff,
			      unsigned int nr, const unsigned long *mm_used_bm,
			      const struct esp32p4_mmu_ctx *ctx, unsigned int *out)
{
	struct address_space *mapping = filp->f_mapping;
	struct vm_area_struct *vma;
	bool found = false;

	/* System V shared memory, tmpfs and memfd. */
	if (!mapping || !shmem_mapping(mapping))
		return false;

	i_mmap_lock_read(mapping);
	vma_interval_tree_foreach(vma, &mapping->i_mmap, pgoff, pgoff + nr - 1) {
		long delta = (long)pgoff - (long)vma->vm_pgoff;
		unsigned long start = vma->vm_start + (delta << PAGE_SHIFT);
		unsigned int s;

		if (!(vma->vm_flags & VM_SHARED) || start < P4_MMU_USER_START ||
		    start >= P4_MMU_USER_END ||
		    ((unsigned long)nr << PAGE_SHIFT) > P4_MMU_USER_END - start)
			continue;
		s = (start - P4_MMU_USER_START) >> PAGE_SHIFT;
		if (!p4_va_range_mm_free(mm_used_bm, s, nr) ||
		    !p4_va_range_mm_free(ctx->va_resv_bm, s, nr))
			continue;
		*out = s;
		found = true;
		break;
	}
	i_mmap_unlock_read(mapping);
	return found;
}

"""


def patch_esp32p4_shared_va(linux_dir: Path) -> None:
    """Same user address for a shared mapping in all processes (MIT-SHM)."""
    path = linux_dir / "arch" / "riscv" / "mm" / "esp32p4_mmu.c"
    if not path.is_file():
        return
    text = path.read_text(encoding="utf-8")
    if "p4_va_find_shared" in text:
        return
    func = "static unsigned long p4_get_unmapped_area_common("
    include = "#include <linux/pagemap.h>\n"
    call = (
        "\traw_spin_lock_irqsave(&p4_va_lock, irq_flags);\n"
        "\tif (current->in_execve && filp &&\n"
    )
    for anchor in (func, include, call):
        if text.count(anchor) != 1:
            raise RuntimeError(f"esp32p4_mmu.c anchor not found: {anchor.strip()[:50]}")
    text = text.replace(include, include + "#include <linux/shmem_fs.h>\n")
    text = text.replace(func, SHARED_VA_HELPER + func)
    text = text.replace(
        call,
        "\tif (ctx && !addr && filp && (flags & MAP_SHARED) &&\n"
        "\t    p4_va_find_shared(filp, pgoff, len_slots, mm_used_bm, ctx, &s)) {\n"
        "\t\traw_spin_lock_irqsave(&p4_va_lock, irq_flags);\n"
        "\t\tp4_va_reserve_slots_locked(ctx, s, len_slots);\n"
        "\t\traw_spin_unlock_irqrestore(&p4_va_lock, irq_flags);\n"
        "\t\treturn P4_MMU_USER_START + ((unsigned long)s << PAGE_SHIFT);\n"
        "\t}\n\n" + call)
    path.write_text(text, encoding="utf-8")


def patch_corep4x_dsi_vpad(linux_dir: Path) -> None:
    """Scan COREP4X_LCD_V_PAD black lines after the 480 visible ones.

    The ST7102 has one more gate row than 480 (see esp32p4-dsi-st7102.h).
    The pad lines come from the spare tail of the framebuffer region, are
    cleared at stream-on and are not part of fb0.
    """
    p = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    helper_anchor = "static inline u32 dsi_round_div(u64 num, u64 den)\n"
    text = _sub_once(
        text, "static inline u32 dsi_scan_lines(", helper_anchor,
        "/* Lines sent per frame: the visible ones plus the CoreP4X pad. */\n"
        "static inline u32 dsi_scan_lines(const struct esp32p4_dsi *dsi)\n"
        "{\n"
        "\treturn dsi->height + (dsi_is_corep4x(dsi) ? COREP4X_LCD_V_PAD : 0);\n"
        "}\n\n" + helper_anchor, "dsi_scan_lines helper")
    for old, new, what in (
        ("u32 pixel_bits = dsi->width * dsi->height * 16;",
         "u32 pixel_bits = dsi->width * dsi_scan_lines(dsi) * 16;", "dpi pixel_bits"),
        ("COREP4X_DPI_VSYNC_BACK, dsi->height,",
         "COREP4X_DPI_VSYNC_BACK, dsi_scan_lines(dsi),", "corep4x vertical timing"),
        ("u64 frame_bytes = (u64)dsi->width * dsi->height * 2;",
         "u64 frame_bytes = (u64)dsi->width * dsi_scan_lines(dsi) * 2;", "vdma frame bytes"),
        ("size_t bytes = (size_t)dsi->width * dsi->height * 2;",
         "size_t bytes = (size_t)dsi->width * dsi_scan_lines(dsi) * 2;", "stream-on blank"),
    ):
        text = _sub_once(text, new, old, new, what)
    p.write_text(text, encoding="utf-8")


def patch_esp32p4_fb_pm(linux_dir: Path) -> None:
    """Add suspend/resume hooks to esp32p4-dsi and esp32p4-fb (ST7102).

    On suspend: disable backlight (remembering blank state), send ST7102
    DISPOFF (0x28) + SLPIN (0x10) while LP commands work, and stop DPI/VDMA.
    On resume: restart DPI/VDMA WITHOUT clearing the framebuffer (preserving
    X11/fbcon), send ST7102 SLPOUT (0x11) + DISPON (0x29), and restore
    backlight.
    """
    hdr = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.h"
    if hdr.is_file():
        text = hdr.read_text(encoding="utf-8")
        text = _sub_once(
            text, "esp32p4_dsi_suspend",
            "void esp32p4_dsi_destroy(struct esp32p4_dsi *dsi);\n",
            "int esp32p4_dsi_suspend(struct esp32p4_dsi *dsi);\n"
            "int esp32p4_dsi_resume(struct esp32p4_dsi *dsi);\n"
            "void esp32p4_dsi_destroy(struct esp32p4_dsi *dsi);\n",
            "esp32p4-dsi.h pm prototypes")
        hdr.write_text(text, encoding="utf-8")

    dsi = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.c"
    if dsi.is_file():
        text = dsi.read_text(encoding="utf-8")
        text = _sub_once(
            text, "bool suspended;",
            "\tbool started;\n"
            "\tbool fatal;\n",
            "\tbool started;\n"
            "\tbool suspended;\n"
            "\tbool bl_was_off;\n"
            "\tbool fatal;\n",
            "esp32p4-dsi.c pm state fields")
        text = _sub_once(
            text, "dsi_stream_on_ex(",
            "static int dsi_stream_on(struct esp32p4_dsi *dsi)\n",
            "static int dsi_stream_on_ex(struct esp32p4_dsi *dsi, bool clear_fb)\n",
            "esp32p4-dsi.c dsi_stream_on_ex signature")
        text = _sub_once(
            text, "if (clear_fb)\n\t\t\tmemset(",
            "\t\tmemset((void *)(uintptr_t)dsi->fb_phys, 0, bytes);\n"
            "\t\tesp32p4_display_cache_writeback((u32)dsi->fb_phys, (u32)bytes);\n",
            "\t\tif (clear_fb)\n"
            "\t\t\tmemset((void *)(uintptr_t)dsi->fb_phys, 0, bytes);\n"
            "\t\tesp32p4_display_cache_writeback((u32)dsi->fb_phys, (u32)bytes);\n",
            "esp32p4-dsi.c preserve fb on resume")
        text = _sub_once(
            text, "ret = dsi_stream_on_ex(dsi, true);",
            "\tret = dsi_stream_on(dsi);\n",
            "\tret = dsi_stream_on_ex(dsi, true);\n",
            "esp32p4-dsi.c start calls dsi_stream_on_ex")
        text = _sub_once(
            text, "int esp32p4_dsi_suspend(",
            "void esp32p4_dsi_destroy(struct esp32p4_dsi *dsi)\n",
            "int esp32p4_dsi_suspend(struct esp32p4_dsi *dsi)\n"
            "{\n"
            "\tif (!dsi || !dsi->hw_ready || dsi->suspended)\n"
            "\t\treturn 0;\n"
            "\tif (dsi->backlight) {\n"
            "\t\tdsi->bl_was_off = backlight_is_blank(dsi->backlight);\n"
            "\t\tbacklight_disable(dsi->backlight);\n"
            "\t}\n"
            "\tif (dsi_is_corep4x(dsi)) {\n"
            "\t\tdsi_dcs_write(dsi, 0x28, NULL, 0);\t/* DISPOFF */\n"
            "\t\tmsleep(20);\n"
            "\t\tdsi_dcs_write(dsi, 0x10, NULL, 0);\t/* SLPIN */\n"
            "\t\tmsleep(120);\n"
            "\t}\n"
            "\tesp32p4_dsi_stop(dsi);\n"
            "\tdsi->suspended = true;\n"
            "\treturn 0;\n"
            "}\n\n"
            "int esp32p4_dsi_resume(struct esp32p4_dsi *dsi)\n"
            "{\n"
            "\tunsigned long flags;\n"
            "\tint ret;\n\n"
            "\tif (!dsi || !dsi->hw_ready || !dsi->suspended)\n"
            "\t\treturn 0;\n"
            "\t/*\n"
            "\t * Full SoC-level reset of DSI bridge/host and DW-GDMA so no stale\n"
            "\t * FIFO pixels or DMA handshake credits survive from the mid-frame\n"
            "\t * stop before suspend (dsi_brig_rst alone leaves FIFO depth > 0).\n"
            "\t */\n"
            "\tdsi_enable_bus_clocks(dsi);\n"
            "\tdsi_enable_phy_clocks(dsi);\n"
            "\tret = dsi_host_init(dsi);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\tret = dsi_dpi_init(dsi);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\tret = dsi_dma_init(dsi);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\tspin_lock_irqsave(&dsi->lock, flags);\n"
            "\tret = dsi_stream_on_ex(dsi, false);\n"
            "\tif (!ret)\n"
            "\t\tdsi->started = true;\n"
            "\tspin_unlock_irqrestore(&dsi->lock, flags);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\tif (dsi_is_corep4x(dsi)) {\n"
            "\t\tdsi_dcs_write(dsi, 0x11, NULL, 0);\t/* SLPOUT */\n"
            "\t\tmsleep(COREP4X_ST7102_SLPOUT_MS);\n"
            "\t\tdsi_dcs_write(dsi, 0x29, NULL, 0);\t/* DISPON */\n"
            "\t\tmsleep(COREP4X_ST7102_DISPON_MS);\n"
            "\t}\n"
            "\tif (dsi->backlight && !dsi->bl_was_off)\n"
            "\t\tbacklight_enable(dsi->backlight);\n"
            "\tdsi->suspended = false;\n"
            "\treturn 0;\n"
            "}\n\n"
            "void esp32p4_dsi_destroy(struct esp32p4_dsi *dsi)\n",
            "esp32p4-dsi.c suspend/resume")
        dsi.write_text(text, encoding="utf-8")

    fb = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4fb.c"
    if fb.is_file():
        text = fb.read_text(encoding="utf-8")
        text = _sub_once(
            text, "p4_fb_pm_ops",
            "static const struct of_device_id p4_fb_match[] = {\n",
            "static int __maybe_unused p4_fb_suspend(struct device *dev)\n"
            "{\n"
            "\tstruct fb_info *info = dev_get_drvdata(dev);\n"
            "\tstruct p4_fb *fb;\n"
            "\tunsigned long flags;\n\n"
            "\tif (!info)\n"
            "\t\treturn 0;\n"
            "\tfb = info->par;\n"
            "\tcancel_delayed_work_sync(&fb->mmap_flush_work);\n"
            "\traw_spin_lock_irqsave(&fb->service_lock, flags);\n"
            "\tfb->running = false;\n"
            "\traw_spin_unlock_irqrestore(&fb->service_lock, flags);\n"
            "\treturn esp32p4_dsi_suspend(fb->dsi);\n"
            "}\n\n"
            "static int __maybe_unused p4_fb_resume(struct device *dev)\n"
            "{\n"
            "\tstruct fb_info *info = dev_get_drvdata(dev);\n"
            "\tstruct p4_fb *fb;\n"
            "\tunsigned long flags;\n"
            "\tint ret;\n\n"
            "\tif (!info)\n"
            "\t\treturn 0;\n"
            "\tfb = info->par;\n"
            "\tret = esp32p4_dsi_resume(fb->dsi);\n"
            "\tif (ret)\n"
            "\t\treturn ret;\n"
            "\traw_spin_lock_irqsave(&fb->service_lock, flags);\n"
            "\tfb->running = true;\n"
            "\traw_spin_unlock_irqrestore(&fb->service_lock, flags);\n"
            "\tif (atomic_read(&fb->mmap_active))\n"
            "\t\tschedule_delayed_work(&fb->mmap_flush_work, msecs_to_jiffies(50));\n"
            "\treturn 0;\n"
            "}\n\n"
            "static SIMPLE_DEV_PM_OPS(p4_fb_pm_ops, p4_fb_suspend, p4_fb_resume);\n\n"
            "static const struct of_device_id p4_fb_match[] = {\n",
            "esp32p4fb.c pm callbacks")
        text = _sub_once(
            text, ".pm = &p4_fb_pm_ops,",
            "\t.driver = {\n"
            "\t\t.name = \"esp32p4-fb\",\n"
            "\t\t.of_match_table = p4_fb_match,\n"
            "\t},\n",
            "\t.driver = {\n"
            "\t\t.name = \"esp32p4-fb\",\n"
            "\t\t.of_match_table = p4_fb_match,\n"
            "\t\t.pm = &p4_fb_pm_ops,\n"
            "\t},\n",
            "esp32p4fb.c attach pm ops")
        fb.write_text(text, encoding="utf-8")


def patch_dwc2_esp32p4_buffer_dma(linux_dir: Path) -> None:
    """Allow buffer DMA on the ESP32-P4 OTG-HS core (DT "espressif,buffer-dma").

    The DWC2 host driver cannot issue split transactions in descriptor DMA
    mode, so full/low-speed devices behind a high-speed hub (the CoreP4X
    USB-A port) fail with "SPLIT Transfers are not supported in Descriptor
    DMA mode" and error -12.  Buffer DMA handles splits.
    """
    p = linux_dir / "drivers" / "usb" / "dwc2" / "params.c"
    if not p.is_file():
        raise RuntimeError("dwc2: params.c not found")
    text = p.read_text(encoding="utf-8")
    marker = "espressif,buffer-dma"
    if marker in text:
        return
    old = ("\t/* TRM ch.54 USB 2.0 High-Speed OTG: scatter/gather DMA. */\n"
           "\tp->dma_desc_enable = true;\n"
           "\tp->host_ddma_no_sof = true;\n")
    new = ("\t/* TRM ch.54 USB 2.0 High-Speed OTG: scatter/gather DMA.  Descriptor\n"
           "\t * DMA cannot do split transactions, so boards with FS/LS devices\n"
           "\t * behind a high-speed hub select buffer DMA instead. */\n"
           "\tif (!device_property_read_bool(hsotg->dev, \"espressif,buffer-dma\")) {\n"
           "\t\tp->dma_desc_enable = true;\n"
           "\t\tp->host_ddma_no_sof = true;\n"
           "\t}\n")
    if old not in text:
        raise RuntimeError("dwc2: esp32p4 descriptor-DMA anchor not found in params.c")
    p.write_text(text.replace(old, new, 1), encoding="utf-8")


def patch_dwc2_esp32p4_pm(linux_dir: Path) -> None:
    """Quiesce ESP32-P4 DWC2 IRQ across suspend and clear stale MODEMIS on resume.

    The upstream ESP32-S31 suspend/resume guard in drivers/usb/dwc2/platform.c
    only matches "espressif,esp32s31-dwc2"; without it on ESP32-P4, powering
    down the PHY while IRQ 29 is active causes a 100k-IRQ MODEMIS storm on
    resume ("irq 29: nobody cared").
    """
    p = linux_dir / "drivers" / "usb" / "dwc2" / "platform.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    if '"espressif,esp32p4-dwc2"' in text:
        return
    old = (
        '\tbool is_esp32s31 = of_device_is_compatible(dev->of_node,\n'
        '\t\t\t\t\t\t  "espressif,esp32s31-dwc2");\n'
    )
    new = (
        '\tbool is_esp32s31 = of_device_is_compatible(dev->of_node,\n'
        '\t\t\t\t\t\t  "espressif,esp32s31-dwc2") ||\n'
        '\t\t\t   of_device_is_compatible(dev->of_node,\n'
        '\t\t\t\t\t\t  "espressif,esp32p4-dwc2");\n'
    )
    if text.count(old) != 2:
        raise RuntimeError(f"dwc2: platform.c esp32s31 PM anchor expected 2x, got {text.count(old)}x")
    p.write_text(text.replace(old, new), encoding="utf-8")


def patch_dw_mmc_no_async_pm(linux_dir: Path) -> None:
    """Disable async suspend on shared-slot dw_mmc hosts (mmc0 microSD + mmc1 C6).

    Both hosts share one physical SDMMC controller; concurrent async suspend
    can interleave CMD/IOS state between mmc0 and mmc1.
    """
    p = linux_dir / "drivers" / "mmc" / "host" / "dw_mmc.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")
    text = _sub_once(
        text, "device_disable_async_suspend(&mmc->class_dev);",
        "\tret = mmc_add_host(mmc);\n"
        "\tif (ret)\n"
        "\t\treturn ret;\n",
        "\tret = mmc_add_host(mmc);\n"
        "\tif (ret)\n"
        "\t\treturn ret;\n"
        "\tif (host->shared_slot) {\n"
        "\t\tdevice_disable_async_suspend(dev);\n"
        "\t\tdevice_disable_async_suspend(&mmc->class_dev);\n"
        "\t}\n",
        "dw_mmc disable async suspend on shared slot")
    p.write_text(text, encoding="utf-8")


def patch_esp32p4_dsi(linux_dir: Path) -> None:
    p = linux_dir / "drivers" / "video" / "fbdev" / "esp32p4-dsi.c"
    if not p.is_file():
        return
    text = p.read_text(encoding="utf-8")

    # 1. Panel profile header and regulator consumer API.
    inc_anchor = '#include "esp32p4-dsi-panel.h"\n'
    text = _sub_once(text, "esp32p4-dsi-st7102.h", inc_anchor,
                     inc_anchor + '#include "esp32p4-dsi-st7102.h"\n', "panel include")
    text = _sub_once(text, "<linux/regulator/consumer.h>",
                     "#include <linux/platform_device.h>\n",
                     "#include <linux/platform_device.h>\n#include <linux/regulator/consumer.h>\n",
                     "regulator include")

    # 2. Per-panel link rate / DPI clock. Every user of these macros has a
    #    local `dsi` in scope, so they are evaluated per device.
    if "dsi_is_corep4x(dsi) ? COREP4X_DSI_LANE_MBPS" not in text:
        for name, corep4x, default_re in (
            ("DSI_LANE_BIT_RATE_MBPS", "COREP4X_DSI_LANE_MBPS", r"\d+"),
            ("DSI_DPI_CLK_MHZ", "COREP4X_DPI_CLK_MHZ", r"\d+"),
            ("DSI_DPI_CLK_DIV", "COREP4X_DPI_CLK_DIV", r"\d+"),
        ):
            pat = re.compile(rf"^#define {name}[ \t]+({default_re})\b.*$", re.M)
            m = pat.search(text)
            if not m:
                raise RuntimeError(f"esp32p4-dsi.c define not found: {name}")
            text = (text[:m.start()]
                    + f"#define {name}\t\t(dsi_is_corep4x(dsi) ? {corep4x} : {m.group(1)})"
                    + text[m.end():])

    helper_anchor = "static inline u32 dsi_round_div(u64 num, u64 den)\n"
    text = _sub_once(
        text, "static inline bool dsi_is_corep4x(", helper_anchor,
        "/* M5Stack CoreP4X: 480x480 ST7102 panel on two lanes. */\n"
        "static inline bool dsi_is_corep4x(const struct esp32p4_dsi *dsi)\n"
        "{\n"
        "\treturn dsi->width == COREP4X_LCD_H_RES &&\n"
        "\t       dsi->height == COREP4X_LCD_V_RES;\n"
        "}\n\n" + helper_anchor,
        "dsi_round_div helper")

    # 3. Command-mode part of the ST7102 bring-up: only SWRESET. The vendor
    #    table runs once video is streaming (M5GFX initInCommandMode()=false).
    dcs_anchor = "static int dsi_panel_dcs_init(struct esp32p4_dsi *dsi)\n{\n"
    text = _sub_once(
        text, "CoreP4X ST7102: software reset", dcs_anchor,
        dcs_anchor
        + "\tif (dsi_is_corep4x(dsi)) {\n"
        + "\t\tint rc;\n\n"
        + "\t\t/* CoreP4X ST7102: software reset, then wait before DPI. */\n"
        + "\t\tdev_info(dsi->dev, \"initializing CoreP4X ST7102 480x480 MIPI-DSI panel\\n\");\n"
        + "\t\trc = dsi_dcs_write(dsi, 0x01, NULL, 0);\n"
        + "\t\tif (rc)\n"
        + "\t\t\treturn rc;\n"
        + "\t\tmsleep(COREP4X_ST7102_RESET_MS);\n"
        + "\t\treturn 0;\n"
        + "\t}\n",
        "dsi_panel_dcs_init")

    # 4. Porch timings.
    timing_old = (
        "\tdsi_set_horizontal_timing(dsi, DSI_HSA, DSI_HBP, dsi->width, DSI_HFP);\n"
        "\tdsi_set_vertical_timing(dsi, DSI_VSA, DSI_VBP, dsi->height, DSI_VFP);"
    )
    timing_new = (
        "\tif (dsi_is_corep4x(dsi)) {\n"
        "\t\tdsi_set_horizontal_timing(dsi, COREP4X_DPI_HSYNC_PULSE,\n"
        "\t\t\t\t\t  COREP4X_DPI_HSYNC_BACK, dsi->width,\n"
        "\t\t\t\t\t  COREP4X_DPI_HSYNC_FRONT);\n"
        "\t\tdsi_set_vertical_timing(dsi, COREP4X_DPI_VSYNC_PULSE,\n"
        "\t\t\t\t\tCOREP4X_DPI_VSYNC_BACK, dsi->height,\n"
        "\t\t\t\t\tCOREP4X_DPI_VSYNC_FRONT);\n"
        "\t} else {\n"
        "\t\tdsi_set_horizontal_timing(dsi, DSI_HSA, DSI_HBP, dsi->width, DSI_HFP);\n"
        "\t\tdsi_set_vertical_timing(dsi, DSI_VSA, DSI_VBP, dsi->height, DSI_VFP);\n"
        "\t}"
    )
    text = _sub_once(text, "COREP4X_DPI_HSYNC_PULSE", timing_old, timing_new, "timing")

    # 5. Video-mode part of the ST7102 bring-up, before DISPON.
    late_anchor = "int esp32p4_dsi_late_init(struct esp32p4_dsi *dsi)\n{\n"
    st7102_video_init = (
        "/* ST7102 vendor table, SLPOUT and MADCTL, sent as LP packets in video mode. */\n"
        "static int dsi_st7102_video_init(struct esp32p4_dsi *dsi)\n"
        "{\n"
        "\tconst u8 *p = corep4x_st7102_init_seq;\n"
        "\tconst u8 madctl = COREP4X_ST7102_MADCTL;\n"
        "\tint ret;\n\n"
        "\twhile (p[0]) {\n"
        "\t\tret = dsi_dcs_write(dsi, p[1], p[0] > 1 ? &p[2] : NULL, p[0] - 1);\n"
        "\t\tif (ret) {\n"
        "\t\t\tdev_err(dsi->dev, \"ST7102 cmd %#04x failed: %d\\n\", p[1], ret);\n"
        "\t\t\treturn ret;\n"
        "\t\t}\n"
        "\t\tp += p[0] + 1;\n"
        "\t}\n"
        "\tret = dsi_dcs_write(dsi, 0x11, NULL, 0);\t/* SLPOUT */\n"
        "\tif (ret)\n"
        "\t\treturn ret;\n"
        "\tmsleep(COREP4X_ST7102_SLPOUT_MS);\n"
        "\tret = dsi_dcs_write(dsi, 0x36, &madctl, 1);\t/* MADCTL */\n"
        "\tif (ret)\n"
        "\t\treturn ret;\n"
        "\tret = dsi_dcs_write(dsi, 0x29, NULL, 0);\t/* DISPON */\n"
        "\tif (ret)\n"
        "\t\treturn ret;\n"
        "\tmsleep(COREP4X_ST7102_DISPON_MS);\n"
        "\tdev_info(dsi->dev, \"ST7102 panel on\\n\");\n"
        "\treturn 0;\n"
        "}\n\n"
    )
    text = _sub_once(text, "static int dsi_st7102_video_init(", late_anchor,
                     st7102_video_init + late_anchor, "late_init helper")
    dispon_old = (
        "\t/* Match the IDF panel enable order: video first, then DCS DISPON. */\n"
        "\tret = dsi_dcs_write(dsi, 0x29, NULL, 0);\n"
    )
    dispon_new = (
        "\t/* Match the IDF panel enable order: video first, then DCS DISPON. */\n"
        "\tif (dsi_is_corep4x(dsi))\n"
        "\t\tret = dsi_st7102_video_init(dsi);\n"
        "\telse\n"
        "\t\tret = dsi_dcs_write(dsi, 0x29, NULL, 0);\n"
    )
    text = _sub_once(text, "ret = dsi_st7102_video_init(dsi);", dispon_old, dispon_new,
                     "late_init DISPON")

    # 7. rev3.x D-PHY PLL reference: XTAL 40 MHz selected through the new
    #    PERI_CLK_CTRL03 REFCLK_SRC_SEL[18:16]/REFCLK_DIV_NUM[26:19] fields
    #    (ESP-IDF esp_lcd_new_dsi_bus(): MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT =
    #    XTAL on v3). rev1.x keeps PLL_F20M via PERI_CLK_CTRL02.
    text = _sub_once(
        text, "#define DSI_PHY_REF_MHZ\t\t\t(esp32p4_clic_rev1 ? 20 : 40)",
        "#define DSI_PHY_REF_MHZ\t\t\t20\n",
        "/* PHY PLL reference: PLL_F20M on rev1.x, XTAL (40 MHz) on rev3.x. */\n"
        "#define DSI_PHY_REF_MHZ\t\t\t(esp32p4_clic_rev1 ? 20 : 40)\n",
        "PHY reference frequency")
    text = _sub_once(
        text, "REFCLK_SRC_SEL[18:16] = 0 (XTAL)",
        "\tdsi_update_bits(dsi->clkrst + HP_SYS_PERI_CLK_CTRL02, GENMASK(31, 30), 0);\n",
        "\tdsi_update_bits(dsi->clkrst + HP_SYS_PERI_CLK_CTRL02, GENMASK(31, 30), 0);\n"
        "\t/*\n"
        "\t * rev3.x: REFCLK_SRC_SEL[18:16] = 0 (XTAL), REFCLK_DIV_NUM[26:19] = 0\n"
        "\t * (divide by 1) in PERI_CLK_CTRL03; DSI_PHY_REF_MHZ follows.\n"
        "\t */\n"
        "\tif (!esp32p4_clic_rev1)\n"
        "\t\tdsi_update_bits(dsi->clkrst + HP_SYS_PERI_CLK_CTRL03,\n"
        "\t\t\t\tGENMASK(26, 16), 0);\n",
        "PHY reference select")

    # 8. rev3.x bridges raise DW-GDMA requests only once DPI output runs (the
    #    ESP-IDF DPI driver enables DMA and DPI back to back). The rev1
    #    "prefill the FIFO while DPI is idle" step never completes there.
    prefill_old = (
        "\t\t\t\t\tDSI_BRIDGE_PREFILL_WORDS,\n"
        "\t\t\t\t\t1, DSI_BRIDGE_PREFILL_US);\n"
        "\tif (ret) {\n"
    )
    text = _sub_once(
        text, "rev3: DPI started without FIFO prefill", prefill_old,
        "\t\t\t\t\tDSI_BRIDGE_PREFILL_WORDS,\n"
        "\t\t\t\t\t1, DSI_BRIDGE_PREFILL_US);\n"
        "\tif (ret && !esp32p4_clic_rev1) {\n"
        "\t\tdev_info(dsi->dev, \"rev3: DPI started without FIFO prefill (depth %u)\\n\",\n"
        "\t\t\t depth & GENMASK(13, 0));\n"
        "\t\tret = 0;\n"
        "\t}\n"
        "\tif (ret) {\n",
        "FIFO prefill")

    # 6. LCD supply (DT power-supply) must be on before the reset pulse.
    rst_anchor = '\tdsi->panel_reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);\n'
    text = _sub_once(
        text, 'devm_regulator_get_enable_optional(dev, "power")', rst_anchor,
        '\tret = devm_regulator_get_enable_optional(dev, "power");\n'
        "\tif (ret && ret != -ENODEV)\n"
        "\t\treturn ERR_PTR(ret);\n\n" + rst_anchor,
        "panel power regulator")

    p.write_text(text, encoding="utf-8")


SHARED_SLOT_HELPERS = """
/* corep4x: several mmc hosts on one physical slot. See dw_mci_queue_request(). */
static void dw_mci_shared_select(struct dw_mci_slot *slot)
{
	struct dw_mci *host = slot->host;
	u32 bits = (SDMMC_CLKEN_ENABLE | SDMMC_CLKEN_LOW_PWR) << slot->id;
	u32 clken = mci_readl(host, CLKENA) & ~bits;
	u32 shift = dw_mci_divider_shift(slot);
	u32 div = 0, reg;

	if (host->slot == slot && host->slot_routed)
		return;

	/*
	 * No SDMMC_CMD_PRV_DAT_WAIT here: a card that programs its flash holds
	 * DAT0 low for a long time and does not need the clock for that.
	 */
	mci_writel(host, CLKENA, clken);
	mci_send_cmd(slot, SDMMC_CMD_UPD_CLK, 0);
	host->drv_data->select_slot(host, slot->index);
	host->slot = slot;
	host->slot_routed = true;
	host->current_speed = slot->clock;
	if (!slot->clock)
		return;

	if (host->bus_hz != slot->clock)
		div = DIV_ROUND_UP(DIV_ROUND_UP(host->bus_hz, slot->clock), 2);
	reg = mci_readl(host, CLKDIV) & ~(0xff << shift);
	mci_writel(host, CLKDIV, reg | (div << shift));
	reg = mci_readl(host, CLKSRC) & ~(0x3 << (slot->id * 2));
	mci_writel(host, CLKSRC, reg | ((shift / 8) << (slot->id * 2)));
	mci_send_cmd(slot, SDMMC_CMD_UPD_CLK, 0);
	reg = mci_readl(host, CTYPE) &
	      ~((SDMMC_CTYPE_4BIT | SDMMC_CTYPE_8BIT) << slot->id);
	mci_writel(host, CTYPE, reg | (slot->ctype << slot->id));
	clken |= SDMMC_CLKEN_ENABLE << slot->id;
	if (!test_bit(DW_MMC_CARD_NO_LOW_PWR, &slot->flags))
		clken |= SDMMC_CLKEN_LOW_PWR << slot->id;
	mci_writel(host, CLKENA, clken);
	mci_send_cmd(slot, SDMMC_CMD_UPD_CLK, 0);
}

static void __dw_mci_enable_sdio_irq(struct dw_mci_slot *slot, int enb);

/* Between requests a low DAT1 of an SDIO card is its interrupt. */
static void dw_mci_sdio_level_check(struct dw_mci_slot *slot)
{
	struct dw_mci *host = slot->host;

	if (!host->shared_slot ||
	    !(mci_readl(host, INTMASK) & SDMMC_INT_SDIO(slot->sdio_id)) ||
	    host->drv_data->dat_level(host, slot->index, 1) != 0)
		return;
	__dw_mci_enable_sdio_irq(slot, 0);
	sdio_signal_irq(slot->mmc);
}

/* The controller is idle: listen to the SDIO card. Called with host->lock. */
static void dw_mci_shared_idle(struct dw_mci *host)
{
	unsigned int i;

	if (!host->shared_slot || host->slot->mmc->caps & MMC_CAP_SDIO_IRQ)
		return;
	for (i = 0; i < host->num_slots; i++) {
		struct dw_mci_slot *slot = host->slots[i];

		if (slot && slot->clock && slot->mmc->caps & MMC_CAP_SDIO_IRQ) {
			dw_mci_shared_select(slot);
			dw_mci_sdio_level_check(slot);
			return;
		}
	}
}

"""


SDMMC1_SELECT = """
/*
 * corep4x: microSD (1 bit) and the Stamp-AddOn C6 (SDIO, 4 bits) share SDMMC
 * slot 1. Both pin groups stay claimed; only the matrix selectors move, so
 * dw_mmc can switch between two requests in atomic context. DAT1..DAT3 inputs
 * always come from the C6 (the card has one data line).
 */
static struct p4_pinctrl *p4_sdmmc1_pc;

int esp32p4_sdmmc1_pin_level(unsigned int pin); /* for dw_mmc-pltfm.c */
int esp32p4_sdmmc1_select(bool sdio);

int esp32p4_sdmmc1_pin_level(unsigned int pin)
{
	struct p4_pinctrl *pc = READ_ONCE(p4_sdmmc1_pc);

	if (!pc)
		return -ENODEV;
	return !!(readl(pc->gpio + (pin >= 32 ? GPIO_IN1 : GPIO_IN)) &
		  BIT(pin % 32));
}

int esp32p4_sdmmc1_select(bool sdio)
{
	struct p4_pinctrl *pc = READ_ONCE(p4_sdmmc1_pc);
	unsigned int i;

	if (!pc)
		return -ENODEV;

	/* Idle side: CLK driven low, CMD and data released to their pull-ups. */
	writel(BIT(10), pc->gpio + GPIO_OUT_CLR);
	writel(BIT(10), pc->gpio + GPIO_ENABLE_SET);
	writel(BIT(43 - 32), pc->gpio + GPIO_OUT1_CLR);
	writel(BIT(43 - 32), pc->gpio + GPIO_ENABLE1_SET);
	if (sdio) {
		for (i = 0; i < 3; i++)
			writel(GPIO_OUT_SW_EN | GPIO_OUT_SW, pc->gpio +
			       GPIO_OUT_SEL(corep4x_sd1bit_pins[i]));
	} else {
		for (i = 0; i < ARRAY_SIZE(corep4x_sdmmc1_pins); i++)
			writel(GPIO_OUT_SW_EN | GPIO_OUT_SW, pc->gpio +
			       GPIO_OUT_SEL(corep4x_sdmmc1_pins[i]));
	}
	for (i = 1; i < 3; i++)
		writel(GPIO_IN_MATRIX | (sdio ? corep4x_sdmmc1_pins[i] :
						corep4x_sd1bit_pins[i]),
		       pc->gpio + GPIO_IN_SEL(sdmmc1_routes[i].in));
	for (i = 3; i < ARRAY_SIZE(corep4x_sdmmc1_pins); i++)
		writel(GPIO_IN_MATRIX | corep4x_sdmmc1_pins[i],
		       pc->gpio + GPIO_IN_SEL(sdmmc1_routes[i].in));
	if (sdio) {
		for (i = 0; i < ARRAY_SIZE(corep4x_sdmmc1_pins); i++)
			writel(sdmmc1_routes[i].out, pc->gpio +
			       GPIO_OUT_SEL(corep4x_sdmmc1_pins[i]));
	} else {
		for (i = 0; i < 3; i++)
			writel(corep4x_sd1bit_routes[i].out, pc->gpio +
			       GPIO_OUT_SEL(corep4x_sd1bit_pins[i]));
	}
	/* The matrix is written through a posted bus. */
	readl(pc->gpio + GPIO_OUT_SEL(43));
	return 0;
}

"""


def patch_sdmmc_shared_slot(linux_dir: Path) -> None:
    """Two mmc hosts (microSD, Stamp-AddOn C6) on the one SDMMC slot 1.

    Slot 0 has fixed pads that are used for other things on CoreP4X. With
    ``espressif,shared-slot`` both hosts use the registers of slot 1; the
    request queue of dw_mmc already serializes them, and before a request of
    the other host the pins, the divider and the bus width are switched. The
    idle controller always returns to the SDIO side to see its interrupts.
    """
    pin = linux_dir / "drivers/pinctrl/pinctrl-esp32p4-peripheral.c"
    host_c = linux_dir / "drivers/mmc/host/dw_mmc.c"
    host_h = linux_dir / "drivers/mmc/host/dw_mmc.h"
    pltfm = linux_dir / "drivers/mmc/host/dw_mmc-pltfm.c"
    if not (pin.is_file() and host_c.is_file()):
        return

    def edit(path: Path, marker: str, subs) -> None:
        text = path.read_text(encoding="utf-8")
        if marker in text:
            return
        for old, new in subs:
            if text.count(old) != 1:
                raise RuntimeError(
                    f"{path.name} shared-slot anchor ({text.count(old)}x): {old[:70]!r}")
            text = text.replace(old, new, 1)
        path.write_text(text, encoding="utf-8")

    gpio_get = "static int p4_gpio_get(struct gpio_chip *gc, unsigned int pin)\n"
    edit(pin, "esp32p4_sdmmc1_select", (
        (gpio_get, SDMMC1_SELECT.lstrip("\n") + gpio_get),
        ("\tpc->gpiochip = (struct gpio_chip) {\n",
         "\tWRITE_ONCE(p4_sdmmc1_pc, pc);\n"
         "\tpc->gpiochip = (struct gpio_chip) {\n"),
    ))
    edit(host_h, "shared_slot", (
        ("\tstruct device *(*slot_device)(struct dw_mci *host, unsigned int slot);\n",
         "\tstruct device *(*slot_device)(struct dw_mci *host, unsigned int slot);\n"
         "\t/* corep4x: route the shared physical slot; atomic context. */\n"
         "\tint (*select_slot)(struct dw_mci *host, unsigned int index);\n"
         "\tint (*dat_level)(struct dw_mci *host, unsigned int index,\n"
         "\t\t\t unsigned int line);\n"),
        ("\tu8\t\t\tslot_id;\n",
         "\tu8\t\t\tslot_id;\n"
         "\tbool\t\t\tshared_slot; /* all slots[] use registers of slot_id */\n"
         "\tbool\t\t\tslot_routed; /* host->slot owns the pins */\n"),
        ("\tint\t\t\tsdio_id;\n};\n",
         "\tint\t\t\tsdio_id;\n\tunsigned int\t\tindex; /* in host->slots[] */\n};\n"),
    ))
    edit(pltfm, "espressif,shared-slot", (
        ("\tif (!num_slots || num_slots > 2 || slot_id + num_slots > 2)\n",
         "\thost->shared_slot = num_slots > 1 &&\n"
         "\t\tof_property_read_bool(host->dev->of_node, \"espressif,shared-slot\");\n"
         "\tif (!num_slots || num_slots > 2 ||\n"
         "\t    (!host->shared_slot && slot_id + num_slots > 2))\n"),
        ("static const struct dw_mci_drv_data esp32p4_drv_data = {\n",
         "/* pinctrl-esp32p4-peripheral.c; slots[0] is microSD, slots[1] the C6. */\n"
         "int esp32p4_sdmmc1_select(bool sdio);\n"
         "int esp32p4_sdmmc1_pin_level(unsigned int pin);\n\n"
         "static int dw_mci_esp32p4_select_slot(struct dw_mci *host, unsigned int index)\n"
         "{\n\treturn esp32p4_sdmmc1_select(index == 1);\n}\n\n"
         "static int dw_mci_esp32p4_dat_level(struct dw_mci *host, unsigned int index,\n"
         "\t\t\t\t    unsigned int line)\n"
         "{\n\treturn esp32p4_sdmmc1_pin_level(index == 1 ? 45 + line : 8);\n}\n\n"
         "static const struct dw_mci_drv_data esp32p4_drv_data = {\n"
         "\t.select_slot = dw_mci_esp32p4_select_slot,\n"
         "\t.dat_level = dw_mci_esp32p4_dat_level,\n"),
    ))
    setup = "static void dw_mci_set_data_timeout(struct dw_mci *host,\n"
    edit(host_c, "shared_slot", (
        (setup, SHARED_SLOT_HELPERS.lstrip("\n") + setup),
        ("\tif (host->slot != slot) {\n\t\thost->slot = slot;\n",
         "\tif (host->shared_slot)\n\t\tdw_mci_shared_select(slot);\n"
         "\telse if (host->slot != slot) {\n\t\thost->slot = slot;\n"),
        ("\t\twait_event(host->idle_wait, !READ_ONCE(host->mrq));\n",
         "\t\twait_event(host->idle_wait, !READ_ONCE(host->mrq));\n"
         "\t\tif (host->shared_slot) {\n"
         "\t\t\tspin_lock_bh(&host->lock);\n"
         "\t\t\tdw_mci_shared_select(slot);\n"
         "\t\t\tspin_unlock_bh(&host->lock);\n\t\t}\n"),
        ("\t\tregs = mci_readl(slot->host, PWREN);\n\t\tregs &= ~(1 << slot->id);\n",
         "\t\tif (host->shared_slot)\n\t\t\tbreak;\n"
         "\t\tregs = mci_readl(slot->host, PWREN);\n\t\tregs &= ~(1 << slot->id);\n"),
        ("\t\tif (host->state == STATE_IDLE && !list_empty(&host->queue))\n"
         "\t\t\tdw_mci_start_next(host);\n",
         "\t\tif (host->state == STATE_IDLE && !list_empty(&host->queue))\n"
         "\t\t\tdw_mci_start_next(host);\n"
         "\t\telse if (host->state == STATE_IDLE)\n"
         "\t\t\tdw_mci_shared_idle(host);\n"),
        ("\t\telse\n\t\t\thost->state = STATE_IDLE;\n\t}\n\n\tspin_unlock(&host->lock);\n",
         "\t\telse\n\t\t\thost->state = STATE_IDLE;\n"
         "\t\tif (host->state == STATE_IDLE)\n\t\t\tdw_mci_shared_idle(host);\n"
         "\t}\n\n\tspin_unlock(&host->lock);\n"),
        ("\t__dw_mci_enable_sdio_irq(slot, 1);\n}\n",
         "\t__dw_mci_enable_sdio_irq(slot, 1);\n"
         "\t/* The interrupt is an edge: a DAT1 that is low again was missed. */\n"
         "\tdw_mci_sdio_level_check(slot);\n}\n"),
        ("\t\t\tif (!slot || !(pending & SDMMC_INT_SDIO(slot->sdio_id)))\n",
         "\t\t\tif (!slot || !(pending & SDMMC_INT_SDIO(slot->sdio_id)) ||\n"
         "\t\t\t    (host->shared_slot &&\n"
         "\t\t\t     !(slot->mmc->caps & MMC_CAP_SDIO_IRQ)))\n"),
        ("\tif (data->blocks * data->blksz < DW_MCI_DMA_THRESHOLD)\n"
         "\t\treturn -EINVAL;\n",
         "\t/*\n"
         "\t * corep4x: ESP-IDF always uses the IDMAC. The CPU cannot rely on the\n"
         "\t * FIFO after a DMA transfer: a CMD53 of 4 or 12 bytes hung in PIO mode.\n"
         "\t */\n"
         "\tif (data->blocks * data->blksz <\n"
         "\t    (host->shared_slot ? 4 : DW_MCI_DMA_THRESHOLD))\n"
         "\t\treturn -EINVAL;\n"),
        ("\tslot->id = host->slot_id + index;\n",
         "\tslot->id = host->slot_id + (host->shared_slot ? 0 : index);\n"
         "\tslot->index = index;\n"),
        ("\tdw_mci_get_cd(mmc);\n\n\tret = mmc_add_host(mmc);\n",
         "\t/* The reset sequence of the C6 takes 1.5 s; not in probe. */\n"
         "\tif (host->shared_slot && mmc->caps & MMC_CAP_SDIO_IRQ)\n"
         "\t\tmmc->caps2 |= MMC_CAP2_NO_PRESCAN_POWERUP;\n"
         "\tdw_mci_get_cd(mmc);\n\n\tret = mmc_add_host(mmc);\n"),
        ("\tunsigned int index = slot->id - host->slot_id;\n",
         "\tunsigned int index = slot->index;\n"),
    ))
    text = host_c.read_text(encoding="utf-8")
    busy = "\tstatus = mci_readl(slot->host, STATUS);\n"
    new = ("\tif (slot->host->shared_slot)\n"
           "\t\treturn slot->host->drv_data->dat_level(slot->host, slot->index, 0) == 0;\n"
           + busy)
    if new not in text:
        if text.count(busy) != 1:
            raise RuntimeError("dw_mmc.c shared-slot anchor not found: card_busy")
        host_c.write_text(text.replace(busy, new), encoding="utf-8")


def main() -> int:
    if len(sys.argv) not in (2, 3):
        sys.exit("Usage: wire-kernel-drivers.py <linux_src_dir> [dts_path]")
    linux_dir = Path(sys.argv[1])
    dts_src = Path(sys.argv[2]) if len(sys.argv) == 3 else None

    patch_pinctrl(linux_dir)
    patch_pinctrl_sd1bit(linux_dir)
    patch_sdmmc_shared_slot(linux_dir)
    patch_esp32p4fb(linux_dir)
    patch_esp32p4fb_user_mmap_flush(linux_dir)
    patch_esp32p4_mmu_lost_stores(linux_dir)
    patch_esp32p4_flash_cache(linux_dir)
    patch_esp32p4_dsi(linux_dir)
    patch_esp32p4_clkrst_lock(linux_dir)
    patch_slub_tiny_keep_empty(linux_dir)
    patch_small_buffers(linux_dir)
    patch_esp32p4_shared_va(linux_dir)
    patch_corep4x_dsi_vpad(linux_dir)
    patch_esp32p4_fb_pm(linux_dir)
    patch_esp32p4_rev3(linux_dir)
    patch_esp32p4_smp_rev3(linux_dir)
    patch_esp32p4_cpu_hotplug(linux_dir)
    patch_esp32p4_pmp32(linux_dir)
    patch_esp32p4_usbphy_rev3(linux_dir)
    patch_esp32p4_ahb_gdma_window(linux_dir)
    patch_esp32p4_irq_level_drop(linux_dir)
    patch_esp32p4_usj_hostless(linux_dir)
    patch_esp32p4_boot_crumb(linux_dir)
    patch_esp32p4_boot_chime(linux_dir)
    patch_dwc2_esp32p4_buffer_dma(linux_dir)
    patch_dwc2_esp32p4_pm(linux_dir)
    patch_dw_mmc_no_async_pm(linux_dir)

    for kcfg_rel, cfg_sym, bare_sym, anchor, kcfg_block, mk_rel, mk_line in WIRINGS:
        kcfg = linux_dir / kcfg_rel
        if kcfg.is_file():
            content = kcfg.read_text(encoding="utf-8")
            if f"config {bare_sym}" not in content:
                kcfg.write_text(insert_before_last(content, anchor, kcfg_block), encoding="utf-8")

        mk = linux_dir / mk_rel
        if mk.is_file():
            content = mk.read_text(encoding="utf-8")
            if cfg_sym not in content:
                if not content.endswith("\n"):
                    content += "\n"
                mk.write_text(content + mk_line, encoding="utf-8")

    if dts_src and dts_src.is_file():
        dts_dir = linux_dir / "arch" / "riscv" / "boot" / "dts" / "espressif"
        dts_dst = dts_dir / dts_src.name
        dts_dst.write_bytes(dts_src.read_bytes().replace(b"\r\n", b"\n"))
        dts_mk = dts_dir / "Makefile"
        dtb_name = dts_src.with_suffix(".dtb").name
        if dts_mk.is_file():
            content = dts_mk.read_text(encoding="utf-8")
            if dtb_name not in content:
                if not content.endswith("\n"):
                    content += "\n"
                dts_mk.write_text(
                    content + f"dtb-$(CONFIG_ARCH_ESPRESSIF) += {dtb_name}\n",
                    encoding="utf-8",
                )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
