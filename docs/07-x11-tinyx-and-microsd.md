# 07. X11 (TinyX Xfbdev + dwm + st) on a microSD Image

The flash rootfs slot is 3 MiB, so the X11 stack ships as a separate microSD image. The
base OS in flash mounts the card at `/mnt/sd` and `chroot`s into it.

**Status:** runs on hardware: display, keyboard input and the touch panel as pointer.
Touch was checked with injected events and `/dev/fb0` read back.

## 1. Storage split

| Storage | Image | Content |
|---|---|---|
| internal 16 MiB flash | `p4-corep4x_full_flash.bin` | BusyBox base, OpenRC, `/usr/bin/startx-corep4x` |
| microSD | `corep4x-microsd.img` (MBR + one ext4 partition) | static-pie musl: `Xfbdev`, `dwm`, `st`, DejaVu Sans Mono |

## 2. Build, write, run

```sh
make -C src sd-image
# -> src/out-corep4x-x11-sd/images/corep4x-microsd.img
sudo dd if=src/out-corep4x-x11-sd/images/corep4x-microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
```

On the board (services and runlevels: [08](./08-openrc-and-packages.md)):

```sh
openrc x11               # start X; log in /run/x11.log
rc-service x11 stop      # stop X and release the card's bind mounts
```

`startx-corep4x` binds `/dev /dev/pts /proc /sys` and the flash BusyBox into the card, then
runs `/usr/bin/corep4x-x11-session` in it. st needs `/dev/pts` for its shell.

## 3. X server (`src/package/tinyx`)

- Xfbdev draws into a shadow pixmap and `pwrite()`s the damaged rows to `/dev/fb0`; the
  fb driver writes the cache back for the panel's DMA. Nothing maps the framebuffer.
- Keys come from the Linux console. `-mouse /dev/input/eventN` (CST3530) is an absolute
  pointer, `-mouse /dev/input/mice` serves USB mice.
- `0004-*.patch`: no second copy of the shadow, one write per band of damaged rows.
- `src/package/st/0001-*.patch`: st copies only changed rows, not its whole window.

## 4. Speed

| Measurement | Before | Now |
|---|---|---|
| X round trip (`XSync`) | 64 ms | 5 ms (80 MHz flash clock) |
| SD read | about 0.1 MB/s | 2.3 MB/s (SDMMC) |
| `st` appears after `openrc x11` | 18 s | 2-4 s |
| key to pixels, median | over 2 s | about 0.2 s |

RAM is the remaining limit: about 2 MB is available with X running, so program pages are
dropped and read again from the card, and single keys can still take 0.5 s or more. The
kernel's slab uses 11 MB because every cache needs at least one 64 KiB page.

Ideas not done, by expected effect: fewer kernel subsystems (slab), X programs in the
6 MB of unused flash, QIO flash mode, 40 MHz SD clock, 10 ms key and touch polling.
