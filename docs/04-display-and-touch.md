# 04. Display (ST7102 480x480 MIPI-DSI) and Touch (CST3530)

## 1. Overview

| Item | Value |
|---|---|
| Panel | ST7102, 480x480, MIPI-DSI 2 lanes, RGB565 |
| Init | kernel `esp32p4-dsi` / `esp32p4fb` (no boot-shim, no `simplefb`) |
| Power / reset / backlight | M5IOE1 `PYG10` (LCD_PWR_EN), `PYG11` (LCD_RST), `PYG9` (BL PWM) |
| fbcon font | `FONT_8x16` -> 60 columns x 30 rows |
| Framebuffer | 480*480*2 = 460,800 B (512 KiB, 64 KiB aligned) in PSRAM |

## 2. ST7102 panel

The panel profile is `src/drivers/video/fbdev/esp32p4-dsi-st7102.h`. The
`patch_esp32p4_dsi()` function in `wire-kernel-drivers.py` wires it into the
base `esp32p4-dsi.c` / `esp32p4fb.c`. Init data comes from M5GFX
(`esp32p4_board_data.hpp` `specs::corep4x`, `Panel_ST7102.hpp`).

1. **Power and reset**: `power-supply` (`vcc_lcd`, via
   `devm_regulator_get_enable_optional(dev, "power")`; defers until M5IOE1 is up),
   then `LCD_RST` low 100 ms -> high, wait 120 ms.
2. **DSI host**: 2 lanes at 600 Mbps/lane, RGB565, DPI clock 24 MHz (PLL_F240M / 10).
   Porches: HSA/HBP/HFP = 2/40/40, VSA/VBP/VFP = 4/17/189, 482 active lines incl. two black pad lines (562x692 total, about 61.7 Hz).
   **Panel geometry (measured with line-index test images):** the ST7102 shows
   `17 - VBP` extra rows above framebuffer line 0, and they repeat the last lines of
   the previous frame.
   - With VBP 16, line 479 also appeared at the top, so the cursor blinked there.
   - With VBP 15, lines 479 and 480 both appeared at the top.
   - The driver uses VBP 17 and sends `COREP4X_LCD_V_PAD` (2) black lines after the
     480 visible ones (`patch_corep4x_dsi_vpad()`, `dsi_scan_lines()`). Any extra
     panel row at an edge therefore repeats black.
   - VSA/VBP/VACT/VFP = 4/17/482/189, still 692 lines in total.
   - The pad lines are in the spare tail of the `corep4x_fb_mem` region and are not
     part of `fb0`.
   PHY LDO: channel 3, 2500 mV.
3. **DCS**: in command mode `0x01` (SWRESET) + 120 ms. After DPI video starts, send the vendor
   table over LP packets: page unlock `0x99 71 02 A2/A3/A4`, then gamma/GIP, 20 commands
   in total. Then `0x11` (sleep out, 120 ms), `0x36` MADCTL = `0x00`, `0x29` (display on, 20 ms).
   M5GFX uses MADCTL `0x03` plus a 180° software rotation. Linux uses `0x00`.
4. **rev3 deltas**:
   - The D-PHY PLL reference is XTAL 40 MHz (`PERI_CLK_CTRL03` `REFCLK_SRC_SEL[18:16] = 0`,
     `REFCLK_DIV_NUM[26:19] = 0`); compute M/N against 40 MHz.
   - Start DPI without waiting for the FIFO prefill: the bridge issues no DMA
     requests before DPI starts.
5. **Backlight**: the fb node needs `backlight = <&backlight>`. Without it
   `esp32p4_dsi_create()` returns `-EINVAL` and nothing is displayed. The driver
   calls `backlight_enable()` after DISPON.
6. **Clock registers**: `HP_SYS_CLKRST` is shared with the clock driver, and the microSD
   probes at the same time on the other core. Both use `esp32p4_clkrst_lock`
   (`patch_esp32p4_clkrst_lock()`). Without it a boot stopped once in about 65 after
   "phy ldo"; that the missing lock was the cause is likely but not proven.

DT rules:

- The fb node compatible must be only `"espressif,esp32p4-idf-framebuffer"`.
  Adding `"simple-framebuffer"` lets simplefb bind first, and DSI is then never driven.
- Keep `CONFIG_FB_SIMPLE` disabled.
- The fb node needs `dma-noncoherent;`.

## 3. Cache coherency

DW-GDMA and the DSI bridge read the PSRAM framebuffer non-coherently.

- After `fb_fillrect` / `fb_copyarea` / `fb_imageblit` / `fb_write`, the driver writes
  back the touched range (`dma_sync_single_for_device()`).
- `/dev/fb0` supports `mmap` (`remap_pfn_range`). While a mapping exists, a 50 ms
  `delayed_work` writes back the whole framebuffer (`patch_esp32p4fb()`).
- The DW-GDMA LLI is re-armed every frame (the hardware clears the valid bits).
  This prevents white or cyan flashes under heavy console output.

## 4. CST3530 touch (`src/drivers/input/touchscreen/cst3530.c`)

| Item | Value |
|---|---|
| I2C | `i2c0` `0x58` |
| IRQ | GPIO1 (LPG1), not wired in the DTS: polled every 20 ms |
| Registers | 32-bit big-endian addresses; a command is a write of the address alone |
| Reset | M5IOE1 `PYG8`, active-low: 10 ms low -> 50 ms high at probe |
| Reports | MT type B (up to 5 points), `ABS_MT_POSITION_X/Y` 0..479, `BTN_TOUCH`, `ABS_X/Y` |
| X11 | absolute pointer, `BTN_TOUCH` = button 1; Xfbdev grabs the event node ([07](./07-x11-tinyx-and-microsd.md) §3) |

Protocol (from M5GFX `Touch_CST3530`; the CST328 one with 16-bit addresses and `0xD000`
does not work: every read returns `0xff`):

1. After reset: `D0000400`, 20 ms, `D0000400`, 20 ms, `D0000000`, `D0000C00`, `D0000100`.
   Without these commands every read returns `0xff`; the driver then sends them again.
2. Read 9 bytes from `D0070000`. Byte 3 = number of keys (high nibble) and points (low
   nibble). 5-byte records follow from byte 4, keys first; read the rest without an address.
3. Record: X low, Y low, pressure, X high (low nibble) / Y high (high nibble), contact ID
   (low nibble) / state (high nibble, 0 = lifted).
4. Write `D00002AB` after every report.

## 5. Boot logo

### 5.1 U-Boot (`board/espressif/esp32p4/boot-lcd.c`)

U-Boot proper brings up the panel and shows "CoreP4X Linux v0" (U-Boot's 8x16
font, scaled 3x, centred) about 0.55 s after it starts, long before Linux probes
the display. The register sequence ports the Linux driver's CoreP4X path:

1. `corep4x_boot_lcd_power()` runs before the chime: M5IOE1 `PYG10` (LCD power) on,
   `PYG11` (reset) low, backlight PWM off. The 100 ms reset pulse overlaps the chime
   setup.
2. `corep4x_boot_lcd()`:
   - PHY LDO unit 2 at 2.5 V, using the same eFuse calibration as Linux.
   - DSI/GDMA bus clocks and resets; DSI host bring-up with 2 lanes at 600 Mbit/s
     (40 MHz XTAL x 30 / 2).
   - Reset release, then 120 ms; SWRESET, then 120 ms.
   - DPI init with the `esp32p4-dsi-st7102.h` timings (copied as `corep4x-st7102.h`).
3. The framebuffer is the Linux `corep4x_fb_mem` region at `0x49000000`, written back
   from the L1/L2 cache. DW-GDMA channel 0 scans it out in auto-reload mode.
4. The panel is turned on: ST7102 vendor table, SLPOUT, MADCTL, DISPON; then the
   backlight goes to 50 %.

The DSI register structs are the ESP-IDF headers the kernel uses, copied to
`arch/riscv/include/asm/arch-esp32p4/dsi/`.

Bit-banged I2C and M5IOE1 access are shared with the chime in `corep4x-io.c`.

The VDMA keeps scanning out after U-Boot jumps to Linux, so the logo stays on screen
until the Linux driver resets the panel (about 4.5 s). Linux then re-initializes
the panel and fbcon starts drawing text (§5.2).

Kconfig: `CONFIG_ESP32P4_COREP4X_BOOT_LOGO` (set in `rev3.config`).

### 5.2 Linux

`CONFIG_LOGO` is off. When the DSI driver starts the stream (about 4.9 s), it clears
the framebuffer, which erases the U-Boot logo. fbcon then uses the whole 480x480
screen for text.
