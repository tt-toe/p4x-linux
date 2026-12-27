# AGENTS.md

Native Linux (6.18, MMU-flavored) for **M5Stack CoreP4X (C157, ESP32-P4NRW32X rev v3.2)**
with **Faces Bottom3 (A168) + Faces Keyboard3 (A003-V3)**. Base:
`GrieferPig/esp32-s31-linux` (fetched by `make bootstrap` into `esp32-s31-linux-main/`
at the commit pinned in `src/scripts/bootstrap.sh`; not committed, as it has no license). Board
drivers are adapted from `tsuyoshi-otake/m5stack-tab5-linux`.

Design references are in [`docs/`](./docs/). Read the relevant document before
changing a subsystem, and keep it in sync with the code.

## 1. Tree rules

| Path | Role | Edit? |
|---|---|---|
| `src/` | primary sources: drivers, DTS, overlays, configs, scripts, bundled SPL/U-Boot | **yes** |
| `br2-external-corep4x/` | Buildroot external layer generated from `src/` | **no**: regenerate with `make sync` |
| `esp32-s31-linux-main/` | upstream base | **no** (read-only) |
| `docs/` | design references | yes, together with code changes |
| `tests/` | host unit tests | yes |

1. Edit drivers, DTS, overlays and configs only in `src/`. Then run `make sync && make check-sync`.
2. Never hand-edit `br2-external-corep4x/board/m5stack-corep4x/patches/linux/*.patch`.
   Patch composition is defined by `PATCH_SPECS` in `src/scripts/sync-to-external.py`.
3. Kernel tree edits go in `src/scripts/wire-kernel-drivers.py`. It runs as a post-patch
   and pre-build hook, so every edit must be idempotent and must fail loudly
   when an anchor is missing.
4. `make -C src bootstrap && make -C src image` must always produce
   `p4-corep4x_full_flash.bin`.
5. After changing a driver, run `make test`.

## 2. Kernel porting rules (Tab5 Linux 7.2 NOMMU -> Linux 6.18 MMU)

- No physical-address casts. Use `devm_platform_ioremap_resource()` / `devm_ioremap()` for
  MMIO, and `dma_alloc_coherent()` or `dma_map_single()` + `dma_sync_*()` for DMA.
- RISC-V OF devices default to DMA-coherent. Nodes doing non-coherent DMA need
  `dma-noncoherent;`.
- 6.18 APIs: one-argument `i2c_driver.probe`, `void platform_driver.remove`,
  `devm_pwmchip_alloc()`.
- There is no ESP-IDF boot-shim. Linux drivers power up everything: M5IOE1 rails,
  LCD reset and backlight, ST7102 init, touch reset, USB VBUS. Order them with
  regulators/GPIOs and `-EPROBE_DEFER`.
- Userspace: musl static-pie, `-Wl,-z,max-page-size=0x10000 -Wl,-z,common-page-size=0x10000`.
  The VA space is about 28 MiB, so keep the BusyBox-based minimal rootfs (3 MiB SquashFS slot).

## 3. Hardware invariants

- **Do not change eFuses.** `USB_PHY_SEL = 1` is burned at the factory: debug USB-C =
  GPIO26/27, USB-C host = GPIO24/25.
- The Stamp-AddOn C6 is sold with ESP-Hosted 2.x. The driver must work with it ([`docs/06`](./docs/06-peripherals.md) §9.4).
- I2C0 (SCL GPIO9, SDA GPIO11) carries M5PM1 `0x6E`, M5IOE1 `0x4F`, ES8311 `0x18`,
  RX8130CE `0x32`, ES7210 `0x40`, CST3530 `0x58`, LSM6DS3TR-C `0x6A` and Faces
  Keyboard3 `0x08`. Keep it at 100 kHz.
- M5IOE1 is at `0x4F`, not `0x6F`. All L3B rails (LCD, touch, audio, USB VBUS,
  Ethernet/SD/IR) are behind it.
- Faces Keyboard3 uses Direct mode (`0xF0 = 0x01`). Use IRQ when DT `interrupts` is set,
  otherwise polling.
- ESP32-P4 rev v3.x:
  - Use only the SPL/U-Boot from `src/board/m5stack-corep4x/firmware/`. Never use the
    upstream rev1.3 firmware.
  - After changing U-Boot, regenerate `0001-esp32p4-rev3-corep4x.patch` and update both
    bundled binaries.
  - Kernel rev3 behavior is selected by DT `/chosen/espressif,chip-revision = <300>`.
- SMP: both cores run; never add `nosmp`. Do not drop any of these:
  - the CPU1 release sequence
  - building without Zcmp (`-march=..._zcb_zcmt`)
  - the CLIC level drop at IRQ entry
  - the 32-entry PMP
  - the SPL DCDC handover that waits for `DCM_CUR_ST == ON`
- Hostless boot must keep working: SPL, U-Boot and the kernel console must
  never block on USB Serial/JTAG when no host is attached. Test cold boots with
  the Faces Bottom3 switch OFF and USB unplugged ([`docs/02`](./docs/02-architecture-and-build.md) §3).

## 4. Commands

```sh
make sync          # src/ -> br2-external-corep4x/
make check-sync    # verify they match
make test          # host unit tests: Faces Keyboard3 (HZ = 100/250/1000), Japanese input, wifid, ESP-Hosted frames
make -C src bootstrap
make image         # src/out-corep4x/images/p4-corep4x_full_flash.bin
```

## 5. Documents

- [`docs/01-hardware-corep4x-and-faces3.md`](./docs/01-hardware-corep4x-and-faces3.md): components, I2C map, pin map, power topology
- [`docs/02-architecture-and-build.md`](./docs/02-architecture-and-build.md): boot chain, rev3 deltas, kernel patcher, hostless boot, flash layout, build and flash
- [`docs/03-power-and-io-expander.md`](./docs/03-power-and-io-expander.md): M5PM1 and M5IOE1
- [`docs/04-display-and-touch.md`](./docs/04-display-and-touch.md): ST7102 MIPI-DSI framebuffer, CST3530
- [`docs/05-faces3-keyboard-driver.md`](./docs/05-faces3-keyboard-driver.md): Faces Keyboard3 protocol, layers, tests
- [`docs/06-peripherals.md`](./docs/06-peripherals.md): microSD, RTC, Ethernet, USB host, audio, IMU, Wi-Fi/Bluetooth module
- [`docs/07-x11-tinyx-and-microsd.md`](./docs/07-x11-tinyx-and-microsd.md): X11 microSD image, speed
- [`docs/08-openrc-and-packages.md`](./docs/08-openrc-and-packages.md): OpenRC runlevels, package installation study
