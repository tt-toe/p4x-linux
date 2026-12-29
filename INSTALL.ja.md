# インストールガイド（Windows / macOS / Linux）

[English](./INSTALL.md)

このガイドでは、**M5Stack CoreP4X + Faces 3** 向けのビルド済みイメージをダウンロードし、**Windows**・**macOS**・**Linux** から書き込む手順を説明します。

## 1. イメージのダウンロード（v0.2）

GitHub Releases からビルド済みイメージをダウンロードします。

| イメージ | 必須 | 用途 | ダウンロード |
|---|---|---|---|
| `p4-corep4x_full_flash.bin` | **必須** | 本体 16 MiB SPI フラッシュ用（SPL、U-Boot、Linux 6.18 XIP カーネル、BusyBox rootfs、Wi-Fi/BLE、Dropbear SSH/SCP/SFTP） | [v0.2 をダウンロード](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_full_flash.bin) |
| `p4-corep4x_microsd.img` | 任意（推奨） | microSD カード用（X11 / TinyX `Xfbdev`、`dwm`、`st`、`config-x11`、OpenSSH クライアント、ALSA ツール、日本語入力） | [v0.2 をダウンロード](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_microsd.img) |

> **補足:** `p4-corep4x_full_flash.bin` のみでもフレームバッファコンソールおよびシリアルコンソールで Linux が起動します。`p4-corep4x_microsd.img` を書き込んだ microSD カード（2 GB 以上）を挿入すると、起動時に X11（`dwm` + `st`）が自動起動します。

## 2. 準備するもの

- **M5Stack CoreP4X**（任意: Faces Bottom3 & Faces Keyboard3）
- **データ通信対応の USB-C ケーブル**（CoreP4X の **USB-C ポート (Data/Pwrin)** に接続）
- *（任意）* **microSD カード**（2 GB 以上）とカードリーダー
- **Python 3** および **`esptool`**（ESP32-P4 対応の v4.8 以降）

---

## 3. Windows での手順

### 3.1 `esptool` のインストール

Python 3（[python.org](https://www.python.org/) または Microsoft Store。インストーラでは *「Add python.exe to PATH」* にチェック）をインストールした後、**PowerShell** または **コマンドプロンプト** で以下を実行します。

```powershell
pip install esptool
```

### 3.2 `p4-corep4x_full_flash.bin` の書き込み

1. CoreP4X の **USB-C ポート (Data/Pwrin)** を PC に接続します。
2. **デバイスマネージャー** → **ポート (COM と LPT)** を開き、**USB シリアル デバイス** の COM 番号を確認します（例: `COM5`）。
3. PowerShell / コマンドプロンプトで `esptool` を実行します:
   ```powershell
   esptool --chip esp32p4 --port COM5 --baud 460800 write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - `COM5` は実際の COM ポート番号に置き換えてください。
   - スタブ転送でエラーやタイムアウトになる場合は、`--no-stub --baud 115200` を付けて再実行してください:
     ```powershell
     esptool --chip esp32p4 --port COM5 --baud 115200 --no-stub write-flash 0x0 p4-corep4x_full_flash.bin
     ```
   - 自動でダウンロードモードに入らない場合は、電源ボタンを長押ししてダウンロードモードに入れてから再実行してください。
4. 書き込みが完了したら、リセットボタンを押すか USB-C ケーブルを抜き差しして起動します。

### 3.3 `p4-corep4x_microsd.img` の書き込み（任意）

> **注意:** イメージを書き込むと、選択した microSD カード上の既存データはすべて消去されます。書き込み先ドライブを必ず確認してください。

以下のいずれかのイメージ書き込みツールを使用します。

- **[Raspberry Pi Imager](https://www.raspberrypi.com/software/)**:
  1. **OS を選ぶ** → **カスタムイメージを使う** → `p4-corep4x_microsd.img` を選択。
  2. **ストレージを選ぶ** → 対象の microSD カードを選択。
  3. **次へ** → OS カスタマイズは **いいえ** → **はい** で書き込み。
- **[balenaEtcher](https://etcher.balena.io/)** または **[Rufus](https://rufus.ie/)**:
  1. `p4-corep4x_microsd.img` を選択（Rufus でモード確認が出た場合は *DD イメージ* を選択）。
  2. 対象の microSD カードを選択して書き込みます。

書き込み後、安全に取り外して CoreP4X に挿入します。

### 3.4 シリアルコンソール接続（任意）

**PuTTY**、**Tera Term**、または `python -m serial.tools.miniterm COM5 115200` で同じ COM ポート（ボーレート `115200`、8N1）を開きます。

---

## 4. macOS での手順

### 4.1 `esptool` のインストール

Homebrew または `pip3` でインストールします。

```sh
brew install esptool
# または: pip3 install esptool
```

### 4.2 `p4-corep4x_full_flash.bin` の書き込み

1. CoreP4X の **USB-C ポート (Data/Pwrin)** を Mac に接続します。
2. シリアルデバイス名を確認します:
   ```sh
   ls /dev/cu.usbmodem*
   ```
   `/dev/cu.usbmodem1101` のように表示されます。
3. フラッシュへ書き込みます:
   ```sh
   esptool --chip esp32p4 --port /dev/cu.usbmodem1101 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - 必要に応じて `--no-stub --baud 115200` を指定してください。
4. リセットボタンを押すか USB-C ケーブルを抜き差しして起動します。

### 4.3 `p4-corep4x_microsd.img` の書き込み（任意）

**Raspberry Pi Imager** や **balenaEtcher**（Windows と同手順）のほか、ターミナルから `dd` で書き込めます。

1. microSD カードを挿入し、ディスク番号（例: `/dev/disk4`）を確認します:
   ```sh
   diskutil list
   ```
   > **注意:** 内蔵ディスクを上書きしないよう、ディスク番号を慎重に確認してください。
2. アンマウントし、raw デバイス（`/dev/rdiskN` の方が高速）へ書き込みます:
   ```sh
   diskutil unmountDisk /dev/disk4
   sudo dd if=p4-corep4x_microsd.img of=/dev/rdisk4 bs=4m
   sync
   diskutil eject /dev/disk4
   ```
3. microSD カードを CoreP4X に挿入します。

### 4.4 シリアルコンソール接続（任意）

```sh
screen /dev/cu.usbmodem1101 115200
# 終了: Ctrl-A → K → Y
# または: brew install tio && tio /dev/cu.usbmodem1101
```

---

## 5. Linux での手順

### 5.1 `esptool` のインストール

```sh
pip install esptool
# ディストリビューションのパッケージが v4.8 以降であればそちらも利用可能
```

### 5.2 `p4-corep4x_full_flash.bin` の書き込み

1. CoreP4X の **USB-C ポート (Data/Pwrin)** を PC に接続します（通常 `/dev/ttyACM0` として認識されます）。
2. ポートへのアクセス権限を付与します:
   ```sh
   sudo chmod 666 /dev/ttyACM0
   # 恒久的に権限を付与する場合は dialout または uucp グループへ追加して再ログイン:
   # sudo usermod -aG dialout "$USER"   # Debian / Ubuntu
   # sudo usermod -aG uucp "$USER"      # Arch Linux
   ```
3. フラッシュへ書き込みます:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - スタブ転送が失敗する環境では `--no-stub --baud 115200` を指定してください。
4. リセットボタンを押すか USB-C ケーブルを抜き差しして起動します。

### 5.3 `p4-corep4x_microsd.img` の書き込み（任意）

1. microSD カードを挿入し、デバイス名（例: `/dev/sdb` や `/dev/mmcblk0`）を確認します:
   ```sh
   lsblk -o NAME,SIZE,MODEL,TRAN
   ```
   > **注意:** パーティション（`/dev/sdb1`）ではなくディスク全体（`/dev/sdb`）を指定し、対象が microSD カードであることを必ず確認してください。
2. 自動マウントされているパーティションをアンマウントしてから書き込みます:
   ```sh
   sudo umount /dev/sdX* 2>/dev/null || true
   sudo dd if=p4-corep4x_microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
   ```
   *（Raspberry Pi Imager や balenaEtcher などの GUI ツールも利用できます。）*
3. microSD カードを取り外して CoreP4X に挿入します。

### 5.4 シリアルコンソール接続（任意）

```sh
tio /dev/ttyACM0
# または: screen /dev/ttyACM0 115200
```

---

## 6. 初回起動とセットアップ

1. CoreP4X をリセットまたは電源投入すると、約 10 秒で Linux が起動します。
   - microSD なし: 480×480 画面（`tty1`）および USB-C シリアルコンソール（`ttyGS0`）にログインプロンプトが表示されます。
   - microSD あり: X11（`dwm` + `st` 端末）が自動起動します。
2. **ログイン**: `user` または `root` でログインします（初期パスワードなし。`passwd` で設定できます）。
3. **各種設定**:
   - X11 上: 画面右上の `Config` ボタンをタップ（または `Alt+w` / `Alt+c`）して `config-x11` を開きます。
   - コンソール／シリアル上: `config-tui` を実行します。
   - Wi-Fi、Bluetooth LE、画面輝度、音量、ホスト名・タイムゾーン、サービス、スリープ設定、CPU ガバナを設定できます。
4. **永続 `/data` パーティションの作成（任意・microSD 利用時）**:
   microSD カードの 1 GiB 以降の空き領域を永続データ保存領域 `/data` として使う場合は、CoreP4X 上で `root` として以下を実行します:
   ```sh
   corep4x-data-setup create
   ```
   詳細は [docs/08-openrc-and-packages.md](./docs/08-openrc-and-packages.md) §2 を参照してください。
