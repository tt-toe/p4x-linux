# 08. OpenRC Runlevels and Package Installation

## 1. OpenRC

BusyBox init stays PID 1 and `/etc/inittab` calls OpenRC 0.56 (`src/package/openrc-static`).
All OpenRC tools are linked into one static binary, `/usr/libexec/rc/rc-multicall`
(about 0.4 MB); separate static tools would not fit the 3 MiB rootfs slot.

| Runlevel | Services | Entered |
|---|---|---|
| `sysinit` | none | boot |
| `boot` | `hostname`, `corep4x` (clock, backlight, audio via `corep4x-cfg` ALSA ioctl) | boot |
| `default` | `syslogd` (`/run/messages`), `microsd`, `data`, `wifi`, `sleepd` (2-stage sleep), `sshd` (Dropbear SSH/SCP + `gesftpserver` SFTP) | `openrc default` (stops X) |
| `x11` | `default` + `x11` | boot, in the background |
| `shutdown` | `killprocs` | `reboot`, `poweroff` |

```sh
rc-status -a                 # all runlevels and states
openrc default               # stop X; "openrc x11" starts it again
rc-service crond start       # crond and klogd are installed, not started by default
```

- `rc-update add|del SERVICE RUNLEVEL` on the board is kept (§2). The defaults are in
  `src/board/m5stack-corep4x/post-build.sh`. To boot without X, use `rc-update del x11 x11`.
- Every process costs about 0.3 MB and every file in `/run` 64 KB (64 KiB pages). Keep
  `default` short.
- "clock skew detected" at boot means the RTC is not set: `date -s ...; hwclock -w -u`.

## 2. Writable storage

Settings are always on the flash, with or without a card. User files are on the card.

| Path | Where |
|---|---|
| `/etc` (changes only), `/var/lib` | flash, JFFS2 on `/flash` |
| `/data`, `/root`, `/home` | microSD partition 2, or RAM |
| `/tmp` (4 MB), `/run`, `/var/log` | RAM, lost at power-off (the X session has its own `/tmp` on the card) |

### 2.1 `/etc` and `/var/lib` on the flash

`/etc/inittab` runs `corep4x-flash mount` before OpenRC. It mounts the MTD partition
`config` ([02](./02-architecture-and-build.md) §4.1) on `/flash`, puts `/flash/etc` over
the image's `/etc` with overlayfs, and binds `/flash/var-lib` to `/var/lib`.

```sh
corep4x-flash status    # space, and the files that differ from the image
corep4x-flash reset     # drop all changes in /etc at the next boot
corep4x-flash format    # erase an area that does not mount
```

- A file changed on the board hides the same file of a new image. After flashing an image
  with a new `/etc`, look at `status`, or `reset`.
- `/etc/inittab` is read before the mount: change it in `src/overlay/`. It always gives a
  login on the LCD and the serial console, so a broken `/etc` can be repaired with `reset`.
- If nobody can log in any more (broken `passwd`, forgotten root password), erase the area
  from the host; this also drops `/var/lib`:
  `esptool --chip esp32p4 --port /dev/ttyACM0 erase-region 0xc00000 0x400000`
- If the area cannot be mounted, the image's `/etc` is used and `/var/lib` is in RAM.
- The microSD X session has its own `/etc` on the card, except the accounts (§2.3).
- Do not put data here: 4 MiB, and every write stops both cores for up to about 40 ms.

### 2.2 `/data` on the card

The `data` service mounts `/data` and binds `/root` and `/home` to it. The X
session sees the same directories.

| Situation | `/data` | Kept after power-off |
|---|---|---|
| microSD card with partition 2 | ext4 on `/dev/mmcblk0p2` | yes |
| no card, or no partition 2 | tmpfs, 4 MB | no |

`corep4x-data-setup create` makes partition 2 once, in the unallocated space from 1 GiB to
the end of the card. It needs `mke2fs` from the current card image, stops X while it runs,
and refuses to touch a card that holds anything unexpected there.

**After writing `p4-corep4x_microsd.img` to the card again, run `corep4x-data-setup create`
again.** The image replaces the partition table but does not reach 1 GiB, so the command
only puts the entry back and keeps the files. Files in partition 1 are lost, as before.

### 2.3 Accounts

| Account | Password | Used for |
|---|---|---|
| `root` | none | administration: `su -`, or log in as `root` |
| `user` (1000; groups `video`, `audio`) | none | the X session, daily work |

- Defined in `src/board/m5stack-corep4x/users.txt`. Set passwords with `passwd` on the
  board (`passwd`, and as root `passwd root`): until then anyone at the keyboard, and any
  program of `user` with a terminal, can become root.
- `passwd`, `group` and `shadow` on the card are links to `/etc/flash`, a bind mount of the
  flash `/etc`, so both systems share the accounts. `startx-corep4x` makes the links.
- X programs run as `X_USER` from `/etc/conf.d/x11` (`X_USER=root` for the old behaviour).
  Xfbdev runs as root.
- `adduser NAME` as root adds more. The `data` service creates missing homes under `/home`.
- There is no udev: the `corep4x` service gives `/dev/fb0` and the backlight to `video`
  and `/dev/snd/*` to `audio`. Boot-time ES8311/ES7210 volume setup runs via `corep4x-cfg`'s
  direct ALSA ioctls (no `amixer` needed in flash); `amixer` and `aplay` live on the microSD card.


## 3. Installing packages (study, not implemented)

Binary packages from other distributions are not expected to work: programs must be
static-pie, soft-float rv32 without Zcmp, with 64 KiB segment alignment. Packages therefore
have to come from this tree's Buildroot toolchain.

| Option | Assessment |
|---|---|
| Add the package to `corep4x_x11_sd_defconfig`, rewrite the card | works today; replaces the whole card |
| **Own `.ipk` feed + `opkg` on the card** | recommended next step: Buildroot has `opkg`; install root is the ext4 card, the flash root stays read-only |
| Copy single static binaries to `/mnt/sd/usr/bin` | works today; no dependencies or removal |
| `apk`, `dpkg`, Alpine/Debian/OpenWrt feeds | no matching binaries expected; not verified |
| Build on the board | not realistic with 32 MiB RAM |

Open points for `opkg`: its size when linked statically, RAM use while unpacking, a script
that packs a Buildroot package's files as `.ipk`, and signing. Start with local files on
the card or a USB drive; Ethernet is not verified yet.
