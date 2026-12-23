# 08. OpenRC Runlevels and Package Installation

## 1. OpenRC

BusyBox init stays PID 1 and `/etc/inittab` calls OpenRC 0.56 (`src/package/openrc-static`).
All OpenRC tools are linked into one static binary, `/usr/libexec/rc/rc-multicall`
(about 0.4 MB); separate static tools would not fit the 3 MiB rootfs slot.

| Runlevel | Services | Entered |
|---|---|---|
| `sysinit` | none | boot |
| `boot` | `hostname`, `corep4x` (clock, backlight, audio) | boot |
| `default` | `syslogd` (`/run/messages`), `microsd` | boot, in the background |
| `x11` | `default` + `x11` | `openrc x11` |
| `shutdown` | `killprocs` | `reboot`, `poweroff` |

```sh
rc-status -a                 # all runlevels and states
openrc x11                   # switch runlevel; "openrc default" goes back
rc-service crond start       # crond and klogd are installed, not started by default
```

- The root is read-only, so `rc-update` cannot change runlevels on the board. Edit
  `src/board/m5stack-corep4x/post-build.sh` (and the last `openrc` line of
  `src/overlay/etc/inittab` to boot into `x11`).
- Every process costs about 0.3 MB and every file in `/run` 64 KB (64 KiB pages). Keep
  `default` short.
- "clock skew detected" at boot means the RTC is not set: `date -s ...; hwclock -w -u`.

## 2. Installing packages (study, not implemented)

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
