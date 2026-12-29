# Linux for M5Stack CoreP4X + Faces 3

[English](./README.md)

**M5Stack CoreP4X**（ESP32-P4NRW32X rev v3.x）と **Faces Bottom3 + Faces Keyboard3** 向けのネイティブLinux 6.18（MMU-flavored、SMP）です。ESP32-P4からU-Boot SPL・U-Bootを経由し、フラッシュメモリの XIP カーネルと BusyBox ルートファイルシステムを起動します。

## 機能

動作確認済み:

- 480x480 フレームバッファコンソール表示
- Faces Keyboard3 入力（Direct モード、Shift / SYM / FN レイヤ）
- 2CPUによるSMP
- Faces Bottom3のバッテリーで稼動
- USB-CポートのUSB Serial/JTAGコンソール
- USB-Aホスト（USBメモリ: VFAT / exFAT / ext4、USBキーボード）
- microSD（SDMMC 1ビット接続）
- マイクロSD上のX11、タッチパネルによるポインタ操作（[docs/07](./docs/07-x11-tinyx-and-microsd.md)）
- オーディオ再生録音
- Stamp-AddOn C6 による Wi-Fi / Bluetooth LE（工場出荷 ESP-Hosted 2.x 対応、[docs/06](./docs/06-peripherals.md) §9）
- フラッシュ内蔵 SSH / SCP / SFTP（Dropbear + `gesftpserver`）
- ハードウェア Light Sleep（`echo mem > /sys/power/state`、タッチ／タイマー即復帰）および M5PM1 Deep Sleep スタンバイ（[docs/03](./docs/03-power-and-io-expander.md)）
- 2ペイン設定UI（`config-x11` / `config-tui`：Wi-Fi・Bluetooth・Display・Audio・System・Services・Power）

未確認: RTC、Ethernet、IMU。

## TODO

✅ 実機確認済み、🟡 一部対応または同梱のみで未確認、⬜ 未着手。

| 分類           | 項目                                                   | 状況 | 備考                      |
|----------------|--------------------------------------------------------|------|---------------------------|
| 起動           | ROM -> SPL -> U-Boot -> XIPカーネル & フラッシュメモリ | ✅   | rev v3.x 用SPL/U-Boot同梱 |
| 起動           | バッテリー稼動                                         | ✅   |                           |
| CPU            | 2CPU（SMP）                                            | ✅   | サスペンド向け LP-SRAM CPU1 ホットプラグ対応 |
| 表示           | 480x480 フレームバッファコンソール                     | ✅   |                           |
| 表示           | バックライト制御（`/sys/class/backlight`）             | ✅   | `config-x11` / `config-tui` から操作可能 |
| 表示           | 2Dアクセラレーション（PPA / 2D-DMA）                   | ⬜   |                           |
| 表示           | マイクロSD上のX11起動                                  | ✅   | `openrc x11`              |
| 入力           | Faces Keyboard3                                        | ✅   |                           |
| 入力           | タッチパネル                                           | ✅   | Light Sleep からの即復帰対応 |
| 入力           | USBキーボード / マウス（HID）                          | ✅   | USB-AはFull Speedで動作   |
| USB            | USB-Aホスト                                            | ✅   |                           |
| USB            | USB-Cデバイスモード                                    | ⬜   |                           |
| ストレージ     | マイクロSD（SPI）                                      | ✅   |                           |
| ストレージ     | マイクロSD（SDMMC）                                    | ✅   |                           |
| 音声           | 再生 / 録音                                            | ✅   |                           |
| ネットワーク   | Ethernet                                               | 🟡   |                           |
| ネットワーク   | Wi-Fi（Stamp-AddOn C6）                                | ✅   | `config-x11` / `config-tui` / `wifictl`、docs/06 §9 |
| ネットワーク   | Bluetooth LE（Stamp-AddOn C6）                         | ✅   | `hci0`＋`config-x11` / `config-tui` で BLE スキャン・電源切替（BlueZ なし、ESP-Hosted 2.x 対応） |
| ネットワーク   | SSH / SCP / SFTP                                       | ✅   | Dropbear + `gesftpserver`（フラッシュ）、`sftp`（microSD） |
| 内蔵モジュール | RTC                                                    | 🟡   |                           |
| 内蔵モジュール | IMU                                                    | 🟡   |                           |
| 内蔵モジュール | IR送受信                                               | ⬜   |                           |
| 電源           | M5PM1による電源オフ / Deep Sleep                       | ✅   | `poweroff`、M5PM1 L1 スタンバイ |
| 電源           | バッテリー電圧 / 給電元取得                            | 🟡   | M5PM1 sysfs（`vbat_mv`/`vin_mv`/`pwr_src`）、`power_supply` クラス未対応 |
| 電源           | サスペンド / CPUクロック制御                           | ✅   | ハードウェア Light Sleep（`mem`）＋ `cpufreq`（200/400 MHz） |
| システム       | 設定UI（`config-x11` / `config-tui`）                  | ✅   | 480x480 2ペイン GUI / TUI |
| システム       | Linux からのファームウェア更新                         | ⬜   |                           |
| システム       | マイクロSD上ファイルシステム                           | ✅   | X11イメージ（`make sd-image`） |

## ビルドに必要なもの

- Linux x86_64 のビルドホスト（Debian / Ubuntu または WSL2）、空きディスク約8GB
- パッケージ:
  ```sh
  sudo apt-get install -y build-essential git wget cpio unzip rsync bc file python3 libncurses-dev
  pip install esptool   # ESP32-P4 対応の esptool v4.8 以降
  ```
- M5Stack CoreP4X（オプション: Faces Bottom3 & Faces Keyboard3）
- データ通信対応のUSB-Cケーブル

## ビルドコマンド

```sh
make -C src bootstrap   # 固定バージョンのBuildroot・上流ベース・Linuxカーネルtarballを取得（初回のみ）
make image              # ソースを先行取得し、本体 16 MiB フラッシュ用イメージをビルド
make sd-image           # ソースを先行取得し、オプションの X11 microSD イメージをビルド
```

上記コマンドでツールチェーン・カーネル・rootfs のダウンロードとビルドを実施、完成物は以下のイメージです:

```
src/out-corep4x/images/p4-corep4x_full_flash.bin
src/out-corep4x-x11-sd/images/p4-corep4x_microsd.img
```

GitHub（`codeload.github.com`）の `429 Too Many Requests` を避けるため、`bootstrap` / `image` では Linux カーネルを shallow `git fetch --depth 1` + `git archive` で先行取得し、`BR2_WGET` で HTTP 429/5xx を自動リトライ、さらにコンパイル開始前に全パッケージのソースを一括取得します。複数のチェックアウト間でダウンロードキャッシュを共有したい場合は `BR2_DL_DIR`（既定: `src/cache/downloads/buildroot`）を指定してください:

```sh
export BR2_DL_DIR="$HOME/.cache/corep4x-buildroot-dl"
make image
```

その他のコマンド:
- `make source`: コンパイルせずに Buildroot の全パッケージソースを `BR2_DL_DIR` へ先行ダウンロード
- `make test`: キーボードドライバ・日本語入力・Wi-Fi・設定UIのホスト単体テスト
- `make check-sync`: 生成されるBuildrootとの同期確認
- `make -C src help`: ターゲット一覧

ESP32-P4 rev v3.x用のビルド済みSPL/U-Bootは `src/board/m5stack-corep4x/firmware/` にあります。
ソースから作り直すときはBuildrootのツールチェーンを使うため、`make image` を実行した後に `src/board/m5stack-corep4x/firmware/build-firmware.sh` を実行してください。

## CoreP4X への導入

ソースからビルドせずに、リリース済みイメージ（v0.2）をダウンロードして書き込むこともできます:

- **本体 16 MiB フラッシュ用イメージ（必須）**:
  [p4-corep4x_full_flash.bin](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_full_flash.bin)
- **microSD 用 X11 イメージ（任意: X11 / dwm / st / OpenSSH / ALSA）**:
  [p4-corep4x_microsd.img](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_microsd.img)

**Windows・macOS・Linux それぞれの詳細な導入手順は [INSTALL.ja.md](./INSTALL.ja.md) を参照してください。**

Linux での簡易手順:

1. CoreP4X の **USB-C ポート (Data/Pwrin)** を PC に接続すると、USB Serial/JTAG デバイスとして認識されます（通常 `/dev/ttyACM0`）。`sudo chmod 666 /dev/ttyACM0` を実行するか、自身を `uucp` / `dialout` グループに追加してアクセス権限を得ます。
2. フラッシュイメージ書き込み:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - `esptool` は USB Serial/JTAG 経由で自動的にダウンロードモードに入ります。失敗する場合は、電源ボタン長押し等でダウンロードモードに入れてから再実行してください（環境によっては `--no-stub --baud 115200` を指定）。
3. *(任意)* `p4-corep4x_microsd.img` を microSD カード（2 GB 以上）へ書き込み、CoreP4X へ挿入します:
   ```sh
   sudo dd if=p4-corep4x_microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
   ```
4. 書き込み後、リセット（リセットボタン押し、または USB ケーブルの抜き差し）すると約 10 秒で Linux が起動します。

## 使い方

- **画面**: `tty1` にログイン画面が出ます。`user` か `root` でログインします（パスワードなし。`passwd` で設定できます）。Faces Keyboard3で入力します（USB-Aへ接続したキーボードでも可）。
  - `aA`: Shift（1回押すと次の1文字だけ、2回押すとロック）
  - `SYM`: 数字と記号
  - `FN`: 矢印・Tab・Esc・Home/End/PgUp/PgDn・括弧類
  - `ALT`: Ctrlとして動作
- **シリアルコンソール接続**: ホスト上で `/dev/ttyACM0` を開き（例: `tio /dev/ttyACM0`）、`root` か `user` でログインします（パスワードなし）。
- **バッテリー駆動**: Faces Bottom3背面のスイッチをONにし、CoreP4Xの電源ボタンを1回押すと外部電源なしで起動します。完全に電源を切るときは背面スイッチをOFFにします。
- **音声**:
  ```sh
  arecord -D hw:0,0 -f S16_LE -r 16000 -c 2 -d 5 /dev/rec.wav
  aplay   -D hw:0,0 /dev/rec.wav
  amixer -c0 cset name='DAC Playback Volume' 191        # 0 dB
  amixer -c0 cset name='ADC MIC1 Capture Volume' 6      # マイクゲイン 18 dB
  ```
  ルートファイルシステムは読み取り専用のSquashFSです。`/etc` の変更はフラッシュに、`/root`・`/home`・`/data` はmicroSDに保存されます。`/tmp` はRAM（4 MB）です。[docs/08](./docs/08-openrc-and-packages.md) §2を参照してください。
- **設定UI**: コンソール／シリアルから `config-tui` を実行するか、X11 右上の `Config` ボタン（または `Alt+w` / `Alt+c`）から `config-x11` を起動できます。
- **バックライト調整**: `/sys/class/backlight/backlight/brightness`（または `config-x11` / `config-tui` の Display タブ）

## ドキュメント

- インストール手順（Windows / macOS / Linux）: [`INSTALL.ja.md`](./INSTALL.ja.md)
- 開発者・AIエージェント向けの設計資料: [`docs/`](./docs/)
- リポジトリの運用ルール: [`AGENTS.md`](./AGENTS.md)

## ライセンス

GPL-2.0（[`LICENSE`](./LICENSE)） - Copyright (C) 2026 TTT.

## 謝辞

本プロジェクトは以下のプロジェクトを参照しています。作者の皆様に感謝します。

- **[GrieferPig/esp32-s31-linux](https://github.com/GrieferPig/esp32-s31-linux)**:
  ESP32-P4向けMMU-flavored Linux、Buildroot統合、U-Boot SPL / U-Boot、カーネル基盤を利用しています。
- **[tsuyoshi-otake/m5stack-tab5-linux](https://github.com/tsuyoshi-otake/m5stack-tab5-linux)**:
  M5Stack Tab5向けのESP32-P4ボードドライバ、キーボード・フレームバッファ・マイクロSD・音声のドライバの移植元です。SMPに必要なCLIC調整は[m5stamp-p4-c6-linux](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux)によるものです。
- ハードウェア資料として、M5Stack（M5GFX、M5IOE1、M5Faces、M5CoreP4X-UserDemo）、EspressifのESP-IDFを参照しました。
