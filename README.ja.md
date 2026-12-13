<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Linux・Windows 対応のクロスプラットフォーム Steam Remote Play ホスト — Steam と同時に動作します。**

[English](README.md) · [Русский](README.ru.md) · [Español](README.es.md) · [Português](README.pt.md) · [Deutsch](README.de.md) · **日本語** · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **ベータ版 (`0.2.0-beta.2`)：** AnySteamLink は現在 **ベータ版** です。すべての Linux ディストリビューション、デスクトップ環境、Windows 環境、GPU、クライアント端末での動作が完全に検証されているわけではありません。映像と音声は暗号化されずに送信されるため、**信頼できるローカルネットワーク**でのみご使用ください。

---

## 概要

**AnySteamLink** は、デスクトップ画面、ゲーム、カスタムアプリプロファイルを**公式 Steam Link クライアント**（Android、iOS、Steam Deck、スマート TV、互換フォーク）へ直接配信できるホストアプリです。Steam を終了したり、別のクライアントアプリを入れたりする必要はありません。

**C++20** とネイティブ **SDL2** UI（ブラウザ WebUI 不要）で開発されており、**8言語**、ダーク／ライトテーマ、Linux・Windows の**システムトレイ**、そして **AV1** や **Vulkan PyroWave** まで対応しています。

---

## スクリーンショット

| メイン画面とプロファイル | リモート・フルスクリーンランチャー |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Moonlight との比較

| 機能 | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **クライアント互換性** | **公式 Steam Link アプリ**（Android / iOS / Steam Deck / TV）でそのまま動作 | 別途 Moonlight クライアントのインストールが必要 |
| **Steam との共存** | **同じ PC 上で Steam と同時稼働**（`PC` と `PC (ASL)` が並んで表示） | Steam Remote Play のワークフローを置き換える形になる |
| **超低遅延 PyroWave** | 最小遅延向けの **Vulkan PyroWave** ウェーブレットコーデックを内蔵 | 非対応（H.264 / HEVC / AV1 のみ） |
| **コーデック・色空間** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland & X11** | ネイティブ **PipeWire ScreenCast** + X11 向け **NvFBC**；`.deb` / `.rpm` / Arch パッケージが権限とファイアウォールを自動設定 | ディストリビューションによりポータルや `cap_sys_admin` の手動設定が必要 |
| **UI と操作性** | ネイティブ **C++20 + SDL2** アプリ、明/暗テーマ、**8言語**、システムトレイ | ブラウザベースの WebUI で設定 |
| **リモートランチャー** | PNG カバー、起動・終了コマンド、作業ディレクトリ対応のフルスクリーン**リモートランチャー**内蔵 | カバー付き SDL フルスクリーンランチャーなしの簡易リスト |
| **セキュリティ** | 4桁ペアリング + ブルートフォース保護付きの**接続 PIN（4〜8桁）** | ペアリング PIN のみ |
| **オーディオ** | モノラル / ステレオ / **5.1** / **7.1** (Opus/PCM) + リモートマイク出力 (Linux) | ステレオ / 5.1 / 7.1 |

---

## 主な機能

- **映像エンコーダー:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / ソフトウェア) + **Vulkan PyroWave**。
- **画質・カラー:** HDR10 (HEVC / AV1, `BT.2020/PQ`)、YUV 4:4:4 (PyroWave)、アダプティブビットレート、最小/最大ビットレート、FPS・解像度上限、遅延・画質プリセット。
- **音声:** Opus / PCM 最大 **7.1ch** (`48 kHz`)、Linux リモートマイクシンク対応。
- **入力:** マウス、キーボード、タッチ、Linux 仮想ゲームパッド (`uinput`) / Windows (`ViGEmBus`)、**Mobile Touch** レイアウト。
- **検出モード:** 通常（UDP `27047` + `asl-discovery` / Windows サービスによる UDP `27036` 共有）、`--with-steam`（Linux `systemd-run`）、`--standalone`（Steam 停止時の UDP `27036` 直接使用）。
- **システムトレイ:** 閉じる時にトレイへ最小化、配信切断、ウィンドウ再表示、完全終了。

---

## インストール (`0.2.0-beta.2`)

x86-64 パッケージは公開後に [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases) からダウンロードできます。インストールコマンドは、ダウンロードしたパッケージのあるディレクトリで実行してください。

### Linux（ネイティブパッケージ）
- **Debian / Ubuntu:** `sudo apt install ./anysteamlink_0.2.0~beta2-1_amd64.deb`
- **Fedora:** `sudo dnf install ./anysteamlink-0.2.0~beta2-1.x86_64.rpm`
- **Arch / CachyOS:** `sudo pacman -U ./anysteamlink-0.2.0beta2-1-x86_64.pkg.tar.zst`

### Windows 10 / 11 (x64)
- **インストーラー（推奨）:** `AnySteamLink-Setup-x64.exe` — インストール先選択、スタートメニュー・デスクトップショートカット、`AnySteamLinkDiscovery` サービス登録、Windows ファイアウォール設定、`Uninstall.exe`。
- **ポータブル ZIP:** `AnySteamLink-Windows-x64.zip` — 解凍してインストール不要で実行可能。

> **Windows のゲームパッド** — Xbox 360 コントローラーを 1 台エミュレートするには、別途 [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0) をインストールし、設定でリモート操作と仮想ゲームパッドを有効にして再接続してください。マウスとキーボードにはドライバーは不要です。XInput は振動に対応し、モーションセンサーには対応していません。

---

## クイックスタートとペアリング

1. **AnySteamLink** を起動します（Wayland ではシステムダイアログで画面を選択）。
2. 端末で **Steam Link** を開き、ホストを検索します（`<PC>` と **`<PC> (ASL)`** が表示されます）。
3. `<PC> (ASL)` を選び、クライアントに表示された **4桁のコード** を AnySteamLink に入力して **Enter** を押します。
4. *(任意)* **設定 → ネットワーク → 接続 PIN** で **4〜8桁の PIN** を設定できます。

---

## ソースからのビルド

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure
python3 packaging/linux/build_packages.py
python3 packaging/windows/cross_linux.py
```
