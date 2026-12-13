<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Cross-platform Steam Remote Play host for Linux & Windows — runs right alongside Steam.**

**English** · [Русский](README.ru.md) · [Español](README.es.md) · [Português](README.pt.md) · [Deutsch](README.de.md) · [日本語](README.ja.md) · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **Beta Release (`0.2.0-beta.2`):** AnySteamLink is currently in **beta**. It has **not yet been fully tested** across all Linux distributions, desktop environments, Windows setups, GPUs, and client devices. Please use it only on a **trusted local network**, as video and audio streams are transmitted unencrypted.

> **Development Note (Project Using AI and Vibe-Coded):**
> AnySteamLink is a Vibe-Coded project developed iteratively using AI, combined with testing on actual hardware and an automated test suite.

---

## Overview

**AnySteamLink** lets you stream your desktop, games, and custom application profiles to **official Steam Link clients** (Android, iOS, Steam Deck, Smart TVs, and compatible forks) — without closing Steam and without needing a separate client app.

It is written in **C++20** with a native **SDL2** desktop interface (no browser-based WebUI), supports **8 languages**, dark/light themes, **system tray** integration on Linux and Windows, and hardware/software encoding up to **AV1** and **Vulkan PyroWave**.

---

## Screenshots

| Main Window & Profiles | Remote Fullscreen Launcher |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Why AnySteamLink vs. Moonlight?

| Feature | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **Client compatibility** | Works directly with the **official Steam Link** app (Android, iOS, Steam Deck, TV) | Requires installing the separate Moonlight client |
| **Coexistence with Steam** | **Runs alongside Steam** on the same PC (`PC` and `PC (ASL)` appear side by side) | Replaces or competes with Steam Remote Play workflow |
| **Ultra-low-latency PyroWave** | Built-in **Vulkan PyroWave** wavelet codec for minimal latency | Not supported (H.264 / HEVC / AV1 only) |
| **Codecs & Color** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland & X11** | Native **PipeWire ScreenCast** + optional **NvFBC** on X11; `.deb`, `.rpm`, Arch packages auto-configure permissions & firewall | Manual portal/headless or `cap_sys_admin` setup depending on distro |
| **Interface & UX** | Native **C++20 + SDL2** desktop app, dark/light themes, **8 languages**, system tray | Browser-based WebUI for host configuration |
| **Remote App Launcher** | Built-in fullscreen **Remote Launcher** with custom PNG covers, start/stop commands & working dirs | Basic app list without integrated SDL fullscreen cover launcher |
| **Security & Access** | 4-digit device pairing + optional **4–8 digit Connection PIN** with brute-force lockout | PIN pairing only |
| **Audio** | Mono, Stereo, **5.1**, **7.1** surround (Opus/PCM) + remote microphone sink (Linux) | Stereo / 5.1 / 7.1 |

---

## Key Features

- **Video Encoders:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / software fallback) + **Vulkan PyroWave**.
- **Color & Quality:** HDR10 (HEVC / AV1, `BT.2020/PQ`), YUV 4:4:4 (PyroWave) mode, adaptive bitrate, configurable bitrate floor/cap, FPS & resolution limits, encoding latency & quality presets.
- **Audio:** Opus / PCM up to **7.1 surround** (`48 kHz`), plus remote microphone sink routing on Linux.
- **Input:** Mouse, keyboard, touch controls, virtual gamepad on Linux (`uinput`) / Windows (`ViGEmBus`), and **Mobile Touch** layout support.
- **Discovery Modes:**
  - **Default:** Listens on UDP `27047` and shares UDP `27036` with Steam via `asl-discovery` (Linux) or `AnySteamLinkDiscovery` service (Windows).
  - `--with-steam`: Requests a temporary session-scoped LAN receiver on Linux via `systemd-run`.
  - `--standalone`: Uses standard UDP `27036` directly when Steam is closed.
- **System Tray:** Minimize to tray on close, disconnect active streams, reopen window, or quit completely (KDE/GNOME/Budgie/XFCE/Hyprland via StatusNotifierItem, and Windows via `Shell_NotifyIconW`).
- **8 UI Languages:** English, Русский, Español, Português (Brasil), Deutsch, 日本語, 简体中文, 한국어.

---

## Installation (`0.2.0-beta.2`)

Download the x86-64 packages from [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases) when available. Run the installation commands from the directory containing the downloaded packages.

### Linux (Native Packages)
Packages automatically configure `cap_net_raw` on `asl-discovery`, `/dev/uinput` permissions, and `ufw` / `firewalld` rules:

- **Debian / Ubuntu:**
  ```sh
  sudo apt install ./anysteamlink_0.2.0~beta2-1_amd64.deb
  ```
- **Fedora:**
  ```sh
  sudo dnf install ./anysteamlink-0.2.0~beta2-1.x86_64.rpm
  ```
- **Arch / CachyOS:**
  ```sh
  sudo pacman -U ./anysteamlink-0.2.0beta2-1-x86_64.pkg.tar.zst
  ```

### Windows 10 / 11 (x64)
- **Installer (Recommended):** `AnySteamLink-Setup-x64.exe` — lets you choose the install path, creates Start Menu & Desktop shortcuts, registers the `AnySteamLinkDiscovery` service for running alongside Steam, adds Windows Firewall rules, and includes `Uninstall.exe`.
- **Portable Archive:** `AnySteamLink-Windows-x64.zip` — extract and run without installation (note: running alongside Steam without the installer service requires running standalone or registering the helper).

> **Windows gamepad** — To emulate one Xbox 360 controller, install the optional [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0) driver separately and enable **Settings → Controls → Remote control → Virtual gamepad**. Reconnect the client. ASL talks to the driver directly. Keyboard and mouse work without it. XInput supports vibration but has no motion sensors.

---

## Quick Start & Pairing

1. Launch **AnySteamLink** (on Wayland, select the screen/monitor in the system portal dialog).
2. Open **Steam Link** on your phone, tablet, TV, or handheld and scan for hosts.
   - You will see your PC (Steam) and **`<PC> (ASL)`** (AnySteamLink).
3. Select `<PC> (ASL)`, enter the **4-digit pairing code** shown on the client into AnySteamLink, and press **Enter**.
4. *(Optional)* Set a **4–8 digit Connection PIN** in **Settings → Network → Connection PIN** to require a PIN on every stream start.

Configuration and pairing keys are stored locally with `0600` permissions:
- **Linux:** `~/.config/anysteamlink/anysteamlink.ini`
- **Windows:** `%LOCALAPPDATA%\AnySteamLink\anysteamlink.ini`

---

## Building from Source

### Linux
```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```
To build `.deb`, `.rpm`, and `.pkg.tar.zst` packages:
```sh
python3 packaging/linux/build_packages.py
```

### Windows (Cross-compile from Linux or MSYS2)
```sh
# From Linux (MinGW-w64):
python3 packaging/windows/cross_linux.py

# Native on Windows (MSYS2 UCRT64):
packaging\windows\build.cmd
```
