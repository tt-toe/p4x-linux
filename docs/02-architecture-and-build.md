# 02. Architecture, Boot Chain and Build

## 1. System overview

```text
ESP32-P4 ROM
  | loads flash 0x2000
  v
U-Boot SPL (spl-p4-200.bin)  SRAM 0x4FF6B000; L2 cache, PSRAM, DCDC, clocks
  v
U-Boot (uboot-p4.bin)        SRAM 0x4FF40000; starts the power-on chime, shows the LCD boot logo,
  |                          boots the FIT at 0xF0000
  v
Linux 6.18 (xipImage, XIP from flash 0x200000), 32 MiB PSRAM at 0x48000000
  |  MMU-flavored: shared PSRAM remapper (64 KiB pages) + per-hart PMP (32 entries)
  |  SMP: both HP cores online
  |-- DTB     esp32p4-m5stack-corep4x-mmu.dtb (flash 0x1F0000)
  |-- rootfs  SquashFS, 64 KiB blocks (flash: next 64 KiB after the kernel), musl static-pie BusyBox
  |-- console USB Serial/JTAG (ttyGS0) + LCD fbcon (tty1)
  `-- board drivers: M5IOE1, M5PM1, ST7102 DSI fb, Faces Keyboard3, CST3530,
      SDMMC microSD, RX8130CE, IP101GRI EMAC, DWC2 USB host, I2S + ES8311/ES7210
```

## 2. ESP32-P4 rev3.x support

CoreP4X carries ESP32-P4NRW32X **rev v3.2**. The upstream
`esp32-s31-linux-firmware` P4 SPL/U-Boot only accept rev1.3. Never use the
upstream `BR2_PACKAGE_P4_FIRMWARE` binaries on this board.

| Item | rev1.3 (upstream) | rev3.x (CoreP4X) |
|---|---|---|
| L2 cache | top of HP SRAM, 512 KiB | bottom of HP SRAM (`0x4FF00000`), 256 KiB; ROM data from `0x4FFA96B8` |
| Firmware SRAM window | U-Boot `0x4FF00000`, SPL `0x4FF2B000` | U-Boot `0x4FF40000`, SPL `0x4FF6B000` |
| CLIC | non-standard (`mintstatus` CSR `0x346`) | standard (`mintstatus` `0xFB1`, `mintthresh` `0x347`) |
| DSI D-PHY PLL reference | PLL_F20M | XTAL 40 MHz (`PERI_CLK_CTRL03`) |
| DSI bridge | FIFO prefill while DPI is stopped | no DMA request until DPI starts (skip prefill wait) |
| CPU1 start | ROM app-CPU hook | clean reset + CPU1 L1 ICache invalidate before release |
| PMP entries | 16 | 32 |
| AHB-GDMA window | `0x48000000`..`0x4FF3FFFF` | `0x40000000`..`0x4FFC0000` (covers the SRAM DMA pool) |
| USB OTG-HS PHY host pull-downs | hardwired | software (`LP_SYS 0x50110204` bits 1/2) |

The kernel selects rev3 behavior from DT `/chosen/espressif,chip-revision = <300>`.

### 2.1 SPL / U-Boot (`src/board/m5stack-corep4x/firmware/`)

- `0001-esp32p4-rev3-corep4x.patch` is applied to the pinned
  `GrieferPig/u-boot-esp32-s31` commit `23252746`. `build-firmware.sh` rebuilds the
  bundled `spl-p4-200.bin` and `uboot-p4.bin`; it needs the Buildroot toolchain
  in `src/out-corep4x/host/`. After any U-Boot change, commit the regenerated
  patch **and** both binaries.
- `build-firmware.sh` checks out a clean tree in `src/cache/p4-firmware-src/`
  (pinned commit + patch). For iterative SPL/U-Boot work, edit that tree and
  run `src/tools/build-p4-boot.sh` (output: `src/cache/p4-firmware-src/build-dev/`).
  Do not rerun `build-firmware.sh` with unsaved edits: it resets the tree.
  Regenerate the patch with `git -C src/cache/p4-firmware-src/u-boot-esp32-s31 diff HEAD`
  (new files must be `git add -N`'d first), then copy `build-dev/spl-p4-200.bin` and
  `build-dev/u-boot.bin` over the bundled `spl-p4-200.bin` / `uboot-p4.bin`.
- `board/espressif/esp32p4/rev3.config`: rev3 memory layout, `CONFIG_BOOTDELAY=0`,
  `CONFIG_ESP32P4_COREP4X_BOOT_CHIME=y`, `CONFIG_ESP32P4_COREP4X_BOOT_LOGO=y`.
- `board/espressif/esp32p4/boot-chime.c`: power-on chime from `board_late_init()`, see
  [06](./06-peripherals.md) §7.1.
- `board/espressif/esp32p4/boot-lcd.c`: ST7102 bring-up and "CoreP4X Linux" logo from
  `board_late_init()`, see [04](./04-display-and-touch.md) §5.1. `corep4x-io.c` holds the
  bit-banged I2C0 and M5IOE1 helpers shared by both.
- `spl_nor.c` runs the cache's flash port at 80 MHz DIO (SPLL / 6). The kernel executes in
  place, so this sets the speed of everything: with the ROM's clock a 4 MiB read took
  1.89 s instead of 0.44 s and an X11 round trip 64 ms instead of 5 ms.
- If `build-p4-boot.sh` stops at a missing file under another checkout path, `build-dev`
  is stale: build with `OUT=<new empty directory>`.
- The SPL/U-Boot console goes to UART0 and is mirrored to USB Serial/JTAG
  (CoreP4X USB-C, `/dev/ttyACM0` on the host).
- `post-image.sh` packs with `board/m5stack-corep4x/pack-fit.py --sram-base 0x4ff40000`.

### 2.2 Kernel patching (`src/scripts/wire-kernel-drivers.py`)

The script runs as both `LINUX_POST_PATCH_HOOKS` and `LINUX_PRE_BUILD_HOOKS`.
Every edit must be idempotent: use `_sub_once()` with a unique marker, and
raise if an anchor is missing.

| Function | Purpose |
|---|---|
| `patch_pinctrl()` | CoreP4X pin groups (I2C0/1, EMAC, I2S0, SDMMC1) |
| `patch_pinctrl_sd1bit()` | pin group for microSD on SDMMC slot 1 |
| `patch_sdmmc_shared_slot()` | microSD and Stamp-AddOn C6 take turns on SDMMC slot 1 (see 06 §9.3) |
| `patch_esp32p4_mmu_lost_stores()` | reading `/proc/PID/cmdline` (`ps`, `pidof`) dropped stores of a process running on the other hart; revoke its writable alias before cache maintenance, and do not invalidate live vmalloc pages |
| `patch_esp32p4fb()` | framebuffer mmap + periodic dcache write-back |
| `patch_esp32p4_rev3()` | rev3 cache/irqchip selection, USB Serial/JTAG boot console (`p4usj`) |
| `patch_esp32p4_smp_rev3()` | CPU1 release: set `HP_SYS_CLKRST_CPU_WAITI_CTRL0` (`0x500E60F4`) bits 0/1, hold CORE1 in reset, invalidate CPU1 ICache via ROM `Cache_Invalidate_All(BIT(1))`; build with `-march=..._zcb_zcmt` (no Zcmp: P4 hardware erratum) |
| `patch_esp32p4_pmp32()` | `P4_PMP_SLOTS = 32`, `pmpaddr0..31` / `pmpcfg0..7`; rev1 limited to 16 |
| `patch_esp32p4_irq_level_drop()` | after saving the frame at IRQ entry, `mret` to drop `mintstatus.mil` to 0; without it a CPU that leaves an IRQ through a context switch stays at level 0xff, misses IPIs and hangs `flush_icache_all` |
| `patch_esp32p4_usbphy_rev3()` | OTG-HS PHY host pull-downs (`espressif,esp32p4-rev3-usb-phy`) |
| `patch_esp32p4_ahb_gdma_window()` | widen the AHB-GDMA window to the IDF default |
| `patch_esp32p4_usj_hostless()` | USB Serial/JTAG console drops output when no host drains it (see 3) |
| `patch_esp32p4_boot_crumb()` | `p4_boot_crumb()` progress markers in LP SRAM (see 3.2) |
| `patch_esp32p4_boot_chime()` | `p4_boot_chime_wait()` in `esp32p4_debug.c`, called before the AHB-GDMA, I2S0, ES8311 and amplifier drivers reset their hardware (see 06 §7.1) |
| `patch_corep4x_dsi_vpad()` | send two black lines after the 480 visible ones so extra ST7102 rows repeat black (see 04 §1) |
| `patch_dwc2_esp32p4_buffer_dma()` | DT `espressif,buffer-dma` selects DWC2 buffer DMA (split transactions for FS/LS devices behind a hub, see 06 §5) |
| `patch_esp32p4_dsi()` | ST7102 panel profile and rev3 DSI deltas |
| `patch_esp32p4_cpu_hotplug()` | CPU1 offline/online via LP SRAM WFI parking (`0x50108080`) + IPI doorbell wake, `p4_timer_dying_cpu()`, `IRQCHIP_SKIP_SET_WAKE` |
| `patch_esp32p4_fb_pm()` | `esp32p4-fb` suspend/resume (ST7102 `0x28`/`0x10` + DSI stop, resume without wiping fb) |
| `patch_dwc2_esp32p4_pm()` | disable DWC2 IRQ across PHY powerdown and clear stale `GINTSTS_MODEMIS` on `espressif,esp32p4-dwc2` |
| `patch_dw_mmc_no_async_pm()` | disable async PM on shared-slot `dw_mmc` hosts (`mmc0`/`mmc1`) |

Kconfig/Makefile entries for the drivers under `src/` are added from the
`WIRINGS` table in the same script.

### 2.3 SPL DCDC handover (`spl_psram.c`, `power_hp_dcdc()`)

On rev ≥ 3.01 the SPL moves the core supply to the internal DCDC, following ESP-IDF
`bootloader_hardware_init()` / `rtc_clk_init()`:

1. Enable brown-out reset (`LP_ANA` FIB_ENABLE bit1 clear, BOD_MODE1_CNTL bit31).
2. DIG_REG: force RTC/DIG DREG, clear XPD; BIAS: clear OR_FORCE_XPD bits; DREG_1P1 = 10.
3. `FB_RES_FORCE_PD`, `ON_REQ`; **poll `PMU_DCM_CTRL.DCM_CUR_ST` until ON (`0x10`)**, then wait 1 ms.
   On a cold power-on the DCM goes OFF (1) -> `0x20` -> ON after about 370 µs.
   Switching the feedback before ON wedges the core; a warm reset never shows this.
4. `LP_SYS_CTRL.LP_FIB_SEL = 0xEF`, clear `FB_RES_FORCE_PD`, wait 10 µs, regulator XPD off, analog trims.

An unstable core supply corrupts XIP fetches under dual-core load. Do not
reorder this sequence.

## 3. Hostless (battery) boot

All boot stages must work with no USB host attached:

| Layer | Mechanism |
|---|---|
| SPL / U-Boot | Before the first USB Serial/JTAG write, `p4_usj_host_present()` (`arch-esp32p4/usj.h`) samples the SOF frame counter (`+0x24`). If it does not advance, the USB mirror is disabled; otherwise a bounded wait would outlast the RWDT (~4.5 s) and cause a reset loop. |
| Kernel console | `esp32_acm.c` latches "stalled" when the FIFO does not drain within 50 ms (100 ms re-check timer) and then discards output; `put_char_sync` is bounded. |

To test a cold boot, set the Faces Bottom3 switch OFF, unplug USB, wait at
least 5 s, then power on with the power button (battery) or by plugging USB.
With the switch ON, every USB-triggered reset is a warm reset.

### 3.1 Reset causes (`LP_CLKRST + 0x10`, bits [12:7])

`0x01` power-on, `0x07` HP WDT, `0x0F` brown-out, `0x10` RWDT, `0x12` super WDT,
`0x17` USB-UART chip reset.

### 3.2 Boot breadcrumbs (LP SRAM, survive warm resets)

At start-up the SPL prints the previous boot's record (`P4SPL: previous boot crumb`, `stage history`, `reset cause history`, `prev DCM`).

| Address | Content |
|---|---|
| `0x5010FFF0` | `0xB007CCSS`: CC = boot counter, SS = last stage reached |
| `0x5010FFF4` | last four reset causes (one byte each) |
| `0x5010FFF8` | last four final stages |
| `0x5010FFD8` | boot chime flag: `0xC4E1B007` while the U-Boot chime may still play, cleared by Linux |
| `0x5010FFDC`..`0x5010FFEC` | DCDC handover: DCM-ON wait (µs), `DCM_CTRL` before/after ON_REQ/after wait, `DCM_WAIT_DELAY` |

| SS | Stage |
|---|---|
| `01`..`04` | SPL start, HW init, SPL active, cache init |
| `05` / `06` / `07` | SPL USB mirror gave up / serial mirror gave up / no host detected |
| `10`..`1d` | DCDC handover (`13`: after DCM-ON wait; `1b`/`1c`/`1d`: feedback switch steps) |
| `19` / `1a` / `20` | AXI clock / MPLL / PSRAM ready |
| `30` / `40` | FIT load / enter U-Boot |
| `50` / `51` / `56` / `57` / `5f` | U-Boot board_init / late_init / USB mirror gave up / no host / jump to Linux |
| `60` / `80` / `70` | kernel setup_arch / Faces Keyboard3 attached / ST7102 panel on |

## 4. Flash layout (16 MiB flash, compact image)

| Offset | Size | Content | Use |
|---|---|---|---|
| `0x002000` | up to `0x0EE000` | `spl-p4-200.bin` | ROM -> SRAM `0x4FF6B000` |
| `0x0F0000` | 64 KiB | FIT manifest | checked by SPL/U-Boot |
| `0x100000` | 172 KiB | `uboot-p4.bin` | SRAM `0x4FF40000` |
| `0x1F0000` | 64 KiB | DTB | copied to PSRAM by U-Boot |
| `0x200000` | up to 10 MiB | `xipImage` | XIP at `0x40200000` |
| kernel end, 64 KiB aligned | up to 3 MiB | `rootfs.squashfs` | read-only; the DT physmap window is the next power of two and must end below `0xC00000`: with this kernel the rootfs must stay ≤ 2 MiB (`pack-fit.py` checks) |

The DTB and kernel offsets are shared by `pack-fit.py` and U-Boot's
`psram-handoff.h`. The rootfs has no fixed slot: `pack-fit.py` puts it on the
first 64 KiB boundary after the kernel, writes that address into the packed
DTB's `rootfs@40c00000` `reg` (the node name is only a placeholder), and
records it in `p4-layout.txt`. `p4-corep4x_full_flash.bin` ends at the rootfs
(about 10 MiB) instead of being padded to 16 MiB; the rest of the flash is
unused.

### 4.1 Writable area: last 4 MiB (`0xC00000`..`0xFFFFFF`)

`esp32p4-flash.c` registers it as MTD `config` (`/dev/mtd1`, `/dev/mtdblock1`, 8 KiB erase
blocks). `pack-fit.py` fails if the image reaches it, so writing a new image keeps its
contents; `esptool erase-flash` does not.

The kernel executes from the same flash, which cannot be read during an erase or program.
Each operation stops both harts with `stop_machine()` and runs `p4_flash_ram()` from PSRAM.
Rules for that function:

- No calls, and no constants or jump tables in flash. Even `writel()` calls a function in
  flash. `check-flash-ram.py` checks the linked kernel and fails the image build.
- It refuses addresses below `0xC00000`.

Measured on the board: at most 3.2 ms per stop when idle, 41 ms during boot (including the
wait for both harts); 4 MiB rewritten in 17 s with X running. The maxima are in
`/sys/module/esp32p4_flash/parameters/`.

## 5. Source layout and the two-tree rule

```text
p4x-linux/
├── AGENTS.md                  agent rules
├── Makefile                   sync / check-sync / test / image
├── docs/                      design references (this directory)
├── esp32-s31-linux-main/      upstream base, fetched by `make bootstrap` (read-only, not committed)
├── src/                       primary sources (edit here)
│   ├── Makefile               bootstrap / sync / config / linux / image / sd-image
│   ├── scripts/               bootstrap.sh, sync-to-external.py, wire-kernel-drivers.py
│   ├── configs/               corep4x_defconfig, corep4x_x11_sd_defconfig
│   ├── board/m5stack-corep4x/ linux.fragment, post-build.sh, post-image*.sh, pack-fit.py, firmware/
│   ├── dts/                   esp32p4-m5stack-corep4x-mmu.dts
│   ├── overlay/, overlay-sd/  rootfs overlays
│   ├── tools/                 host helpers: serial console, file push, partial flash, U-Boot dev build
│   ├── drivers/               net/esp-hosted, gpio-m5ioe1, m5pm1-pmic, faces3-kbd, cst3530, spi-esp32p4-fastbb, esp32p4-dsi-st7102.h
│   └── sound/soc/codecs/      es7210.c
├── br2-external-corep4x/      generated Buildroot external layer (do not edit by hand)
│   └── board/m5stack-corep4x/patches/linux/0001..0007-*.patch
└── tests/                     host unit tests
```

- Edit only in `src/`, then run `make sync` and `make check-sync`.
- `br2-external-corep4x/` is generated by `src/scripts/sync-to-external.py`.
  Its `PATCH_SPECS` manifest defines each kernel patch: new files, Kconfig
  and Makefile snippets. To add a driver, add a `PatchSpec` there and a
  `WIRINGS` entry in `wire-kernel-drivers.py`, then enable it in `linux.fragment`.
- Buildroot loads both external trees:
  `BR2_EXTERNAL=esp32-s31-linux-main/buildroot-external:br2-external-corep4x`.
  The upstream tree provides the P4 musl static-pie toolchain, the `-static-pie` /
  64 KiB page flags and the base board files.

## 6. Build

Host packages (Debian/Ubuntu): `build-essential git wget cpio unzip rsync bc file python3 libncurses-dev`, plus `esptool` for flashing.

```sh
make -C src bootstrap   # fetch Buildroot (cb857ba4), upstream base, and pre-fetch Linux kernel tarball
make source             # optional: pre-download all Buildroot package sources into BR2_DL_DIR
make image              # sync, pre-download sources, then build src/out-corep4x/images/p4-corep4x_full_flash.bin
make -C src sd-image    # optional X11 microSD image (see 07)
```

`src/Makefile` sanitizes `PATH` for Buildroot, which matters on WSL.

To avoid GitHub `codeload.github.com` `429 Too Many Requests` failures on fresh builds:

- `src/scripts/fetch-linux.sh` (invoked by `bootstrap`, `source`, `linux`, and `image`) populates `BR2_DL_DIR/linux/<sha>.tar.gz` via shallow `git fetch --depth 1` + `git archive` when the tarball is not already cached.
- Both defconfigs configure `BR2_WGET` with `--retry-on-http-error=429,500,502,503,504 --waitretry=60 -t 5`.
- `image` and `sd-image` run Buildroot's `source` target before compiling so any download error fails immediately.
- To reuse downloads across multiple checkouts, override `BR2_DL_DIR` (defaults to `src/cache/downloads/buildroot`):
  ```sh
  export BR2_DL_DIR="$HOME/.cache/corep4x-buildroot-dl"
  make image
  ```

### 6.1 Incremental kernel work

`linux-rebuild` does not re-apply `patches/linux/*.patch`. After changing a
file under `src/drivers` or `src/sound`, copy it into
`src/out-corep4x/build/linux-custom/` (or rebuild from scratch). Run
`linux-reconfigure` after `linux.fragment` changes. If a new Kconfig symbol
was missing from the tree during configure, run `linux-reconfigure` again
once the hook has added it.

```sh
cd src && PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  make -C buildroot O=$PWD/out-corep4x \
  BR2_EXTERNAL=$PWD/../esp32-s31-linux-main/buildroot-external:$PWD/../br2-external-corep4x \
  BR2_DL_DIR=$PWD/cache/downloads/buildroot linux-rebuild
make image   # repack
```

## 7. Flashing

```sh
esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
  write-flash 0x0 src/out-corep4x/images/p4-corep4x_full_flash.bin
```

To flash parts only, cut slices out of the full image: SPL `0x2000`,
FIT manifest + U-Boot + DTB `0xF0000`..`0x200000`, kernel and rootfs from
`0x200000` (the rootfs offset is in `p4-layout.txt`). The DTB carries the
rootfs offset, so rewrite it whenever the kernel size changes. Write them with
`--no-stub --after no-reset` if the stub is unreliable. Console: USB-C,
115200 8N1 (baud is ignored by USB Serial/JTAG).

### 7.1 Host helpers (`src/tools/`)

All use `/dev/ttyACM0` (pyserial) unless noted; `PORT=` overrides it in the shell scripts.

| Script | Purpose |
|---|---|
| `p4-run.py CMD...` | run commands at the shell, wait for each to finish (`TMO=` seconds) |
| `p4-shell.py CMD...` | run commands with a fixed wait (`WAIT=` seconds) |
| `p4-push.py SRC DST` | copy a host file to the target over the console (chunked base64) |
| `p4-capture.py [PORT] [SECS]` | reset the chip via RTS and capture the boot log |
| `p4-hostless-boot.py [PORT] [SECS]` | reset, keep the port closed for SECS (no host draining USB), then query boot progress |
| `p4-flash-boot.sh` | repack FIT from `out-corep4x/images`, flash SPL/U-Boot/DTB slices (`KERNEL=1`, `ROOTFS=1` add slots), capture log |
| `p4-flash-spl.sh [BIN]` | flash only the SPL (default `build-dev/spl-p4-200.bin`), capture log |
| `build-p4-boot.sh` | incremental SPL/U-Boot build, see §2.1 |
