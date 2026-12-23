# 07. X11 (TinyX Xfbdev + dwm + st) on a microSD Image

The flash rootfs slot is 3 MiB, so the X11 stack ships as a separate microSD image. The
base OS in flash mounts the card at `/mnt/sd` and `chroot`s into it.

**Status:** runs on hardware: display, keyboard input and the touch panel as pointer.
Touch was checked with a finger: corners, centre, a drag and two quick taps, seen by `xev`.

## 1. Storage split

| Storage | Image | Content |
|---|---|---|
| internal 16 MiB flash | `p4-corep4x_full_flash.bin` | BusyBox base, OpenRC, `/usr/bin/startx-corep4x` |
| microSD | `corep4x-microsd.img` (MBR + one ext4 partition) | static-pie musl: `Xfbdev`, `dwm`, `st`, the programs in §2.1, DejaVu Sans Mono, a kanji font and dictionary (§5) |

## 2. Build, write, run

```sh
make -C src sd-image
# -> src/out-corep4x-x11-sd/images/corep4x-microsd.img
sudo dd if=src/out-corep4x-x11-sd/images/corep4x-microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
```

This replaces the partition table; see [08](./08-openrc-and-packages.md) §2 for `/data`.

X starts at boot. By hand (services and runlevels: [08](./08-openrc-and-packages.md)):

```sh
openrc x11               # start X; log in /run/x11.log
rc-service x11 stop      # stop X and release the card's bind mounts
```

`startx-corep4x` binds `/dev /dev/pts /proc /sys` and the flash BusyBox into the card, then
runs `/usr/bin/corep4x-x11-session` in it. dwm, st and their programs run as `user`
([08](./08-openrc-and-packages.md) §2.3). st needs `/dev/pts` for its shell.

### 2.1 Programs (`src/configs/corep4x_x11_sd_defconfig`)

| Kind | Programs |
|---|---|
| Terminals | `st` (starts with X), `xterm` (about 10 s to its prompt) |
| Applications | `xcalc`, `xclock`, `xeyes`, `xlogo`, `xmessage` |
| Settings | `xset`, `xsetroot`, `xrdb`, `xmodmap` |
| Inspection | `xdpyinfo`, `xprop`, `xwininfo`, `xev`, `xlsfonts`, `xkill` |

Start them from st, for example `xcalc &`. Run one at a time: with X and one program
about 2 MB of RAM is left. xcalc's pi and root keys show wrong glyphs, because the Adobe
symbol font is not installed.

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

## 5. Japanese input in st

`st` has a small SKK-style input built in (`src/package/st/skk.c`, drawn by
`0002-japanese-input.patch`). There is no input server, so it works only in `st`, not in
xterm or on the console. Ctrl is the Alt key of Faces Keyboard3.

| Key | Action |
|---|---|
| Ctrl-Space | input on / off |
| Ctrl-J | input on; accept the shown text |
| lower-case romaji | hiragana (`nn`, `n'` = ん, `z/` = ・, `zh zj zk zl` = arrows) |
| Shift + first letter, then Space | convert: `Kanji` Space -> 漢字 |
| Shift again at the okurigana | convert at once: `KaKu` -> 書く |
| Space / `x` | next / previous candidate |
| Enter, or just go on typing | accept |
| Ctrl-G, Esc | cancel |
| `q` | hiragana <-> katakana; after a capital: `Terebiq` -> テレビ |
| `/` | English headword; `l` = ASCII, `L` = full width |

- The cursor is green for hiragana, yellow for katakana, cyan for full width.
- A word without (more) candidates opens `[登録 ...]`: type the word, Enter stores it.
- Learned words: `~/.skk-jisyo` (UTF-8, on `/data`, at most 256 KB).
- System dictionary: `SKK-JISYO.L` (package `skk-jisyo`, GPL-2.0+), converted by
  `mkskkdict.py` to a sorted file with a block index. A lookup reads the index and one
  16 KiB block; nothing of it stays in memory.
- Font: `18x18ja` from X.Org font-misc-misc, exactly two cells of DejaVu Sans Mono 15. The
  fontconfig file on the card accepts it although bitmap fonts are off.
- `LANG=C.UTF-8` lets the BusyBox shell edit lines by character. BusyBox `vi` works on bytes
  and is not usable for Japanese text.
- `make test` checks the input logic on the host. `SKK_JISYO_L=FILE` adds the full dictionary.
