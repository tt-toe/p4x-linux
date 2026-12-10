# 07. X11 (TinyX Xfbdev + dwm + st + FLTK) on a microSD Image

The flash rootfs slot is 3 MiB and static-pie only, so the X11 stack ships as
a separate microSD image. The base OS in flash mounts the card and `chroot`s
into it.

**Status:** this image has not been built or tested on hardware with the
current tree. Expect breakage.

## 1. Storage split

| Storage | Image | Content |
|---|---|---|
| internal 16 MiB flash | `p4-corep4x_full_flash.bin` | static-pie BusyBox base, kernel with fb mmap + ext4, `/etc/init.d/S20microsd`, `/usr/bin/startx-corep4x` |
| microSD | `corep4x-microsd.img` (MBR + one ext4 partition) | dynamically linked musl (`ld-musl-riscv32-sf.so.1`), `Xfbdev`, `dwm`, `st`, FLTK, fonts |

## 2. Kernel requirements

- `/dev/fb0` `mmap` with 50 ms periodic dcache write-back (`patch_esp32p4fb()`).
- `CONFIG_EXT4_FS`, `CONFIG_EXT4_USE_FOR_EXT2`, `CONFIG_MSDOS_PARTITION`.

## 3. Image contents (`configs/corep4x_x11_sd_defconfig`)

- `BR2_PACKAGE_XSERVER_XORG_SERVER_KDRIVE` (Xfbdev with evdev keyboard and touch)
- `dwm` 6.5 (`br2-external-corep4x/package/dwm`, no Xinerama, sized for 480x480)
- `st` 0.9.2 (`br2-external-corep4x/package/st`, DejaVu Sans Mono 14 px)
- `BR2_PACKAGE_FLTK`
- `xinit`, `xclock`, `xrdb`, `xsetroot`, `evtest`
- `overlay-sd/`: `/usr/bin/corep4x-x11-session`, `/etc/X11/xinitrc`
- `post-image-sd.sh` wraps `rootfs.ext4` in an MBR image (partition 1 at LBA 2048, type `0x83`)

## 4. Build, write, run

```sh
make -C src sd-image
# -> src/out-corep4x-x11-sd/images/corep4x-microsd.img
sudo dd if=src/out-corep4x-x11-sd/images/corep4x-microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
```

On the board, `S20microsd` mounts `/dev/mmcblk0p1` on `/mnt/sd`. Then run:

```sh
startx-corep4x
```

The script bind-mounts `/dev /proc /sys /tmp` into `/mnt/sd` and `chroot`s into
`/usr/bin/corep4x-x11-session`. That session finds the Faces Keyboard3 and CST3530
event devices and starts Xfbdev (480x480 RGB565) with dwm and st.
