<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Plattformübergreifender Steam-Remote-Play-Host für Linux & Windows — läuft direkt neben Steam.**

[English](README.md) · [Русский](README.ru.md) · [Español](README.es.md) · [Português](README.pt.md) · **Deutsch** · [日本語](README.ja.md) · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **Beta-Version (`0.2.0-beta.2`):** AnySteamLink befindet sich derzeit in der **Beta-Phase**. Es wurde **noch nicht vollständig** auf allen Linux-Distributionen, Desktop-Umgebungen, Windows-Systemen, GPUs und Endgeräten getestet. Bitte nur in einem **vertrauenswürdigen lokalen Netzwerk** verwenden, da Video- und Audiostreams unverschlüsselt übertragen werden.

---

## Überblick

**AnySteamLink** streamt Desktop, Spiele und eigene App-Profile direkt an **offizielle Steam-Link-Clients** (Android, iOS, Steam Deck, Smart TVs und kompatible Forks) — ohne Steam zu schließen und ohne einen separaten Client installieren zu müssen.

Entwickelt in **C++20** mit nativer **SDL2**-Oberfläche (keine Browser-WebUI), unterstützt **8 Sprachen**, helles/dunkles Design, **System-Tray** unter Linux & Windows sowie Hardware-/Software-Encoding bis hin zu **AV1** und **Vulkan PyroWave**.

---

## Screenshots

| Hauptfenster & Profile | Remote-Vollbild-Launcher |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Warum AnySteamLink statt Moonlight?

| Funktion | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **Client-Kompatibilität** | Läuft direkt mit der **offiziellen Steam-Link-App** (Android, iOS, Steam Deck, TV) | Erfordert die Installation des separaten Moonlight-Clients |
| **Koexistenz mit Steam** | **Läuft parallel zu Steam** auf demselben PC (`PC` und `PC (ASL)` erscheinen nebeneinander) | Ersetzt oder konkurriert mit Steam Remote Play |
| **Ultra-Low-Latency PyroWave** | Integrierter **Vulkan PyroWave**-Wavelet-Codec für minimale Latenz | Nicht unterstützt (nur H.264 / HEVC / AV1) |
| **Codecs & Farbe** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland & X11** | Natives **PipeWire ScreenCast** + optional **NvFBC** unter X11; `.deb`, `.rpm`, Arch-Pakete richten Rechte & Firewall automatisch ein | Je nach Distro manuelle Portal-/Headless- oder `cap_sys_admin`-Einrichtung |
| **Oberfläche & UX** | Native **C++20 + SDL2** Desktop-App, Hell/Dunkel-Theme, **8 Sprachen**, System-Tray | Browserbasierte WebUI zur Host-Konfiguration |
| **Remote-Launcher** | Integrierter Vollbild-**Remote-Launcher** mit PNG-Covern, Start-/Stopp-Befehlen & Arbeitsverzeichnis | Einfache App-Liste ohne SDL-Vollbild-Cover-Launcher |
| **Sicherheit & Zugriff** | 4-stellige Kopplung + optionaler **4–8-stelliger Verbindungs-PIN** mit Brute-Force-Sperre | Nur Kopplungs-PIN |
| **Audio** | Mono, Stereo, **5.1**, **7.1** (Opus/PCM) + Remote-Mikrofon-Sink (Linux) | Stereo / 5.1 / 7.1 |

---

## Hauptfunktionen

- **Video-Encoder:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / Software) + **Vulkan PyroWave**.
- **Farbe & Qualität:** HDR10 (HEVC / AV1, `BT.2020/PQ`), YUV 4:4:4 (PyroWave), adaptive Bitrate, Min-/Max-Bitrate, FPS-/Auflösungslimits, Latenz- und Qualitätsstufen.
- **Audio:** Opus / PCM bis **7.1** (`48 kHz`) sowie Remote-Mikrofon-Weiterleitung unter Linux.
- **Eingabe:** Maus, Tastatur, Touch, virtuelles Gamepad unter Linux (`uinput`) / Windows (`ViGEmBus`) und **Mobile-Touch**-Layout.
- **Erkennungsmodi:** Standard (UDP `27047` + geteiltes UDP `27036` mit Steam), `--with-steam` (`systemd-run` unter Linux), `--standalone` (direkt UDP `27036` bei geschlossenem Steam).
- **System-Tray:** Beim Schließen ins Tray minimieren, aktive Streams trennen, Fenster wieder öffnen oder komplett beenden.
- **8 Sprachen:** English, Русский, Español, Português (Brasil), Deutsch, 日本語, 简体中文, 한국어.

---

## Installation (`0.2.0-beta.2`)

Sobald die x86-64-Pakete veröffentlicht sind, können sie unter [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases) heruntergeladen werden. Führe die Installationsbefehle im Verzeichnis mit den heruntergeladenen Paketen aus.

### Linux (Native Pakete)
- **Debian / Ubuntu:** `sudo apt install ./anysteamlink_0.2.0~beta2-1_amd64.deb`
- **Fedora:** `sudo dnf install ./anysteamlink-0.2.0~beta2-1.x86_64.rpm`
- **Arch / CachyOS:** `sudo pacman -U ./anysteamlink-0.2.0beta2-1-x86_64.pkg.tar.zst`

### Windows 10 / 11 (x64)
- **Installer (empfohlen):** `AnySteamLink-Setup-x64.exe` — Installationspfad wählbar, Startmenü- & Desktop-Verknüpfungen, Dienst `AnySteamLinkDiscovery`, Windows-Firewall-Regeln und `Uninstall.exe`.
- **Portables Archiv:** `AnySteamLink-Windows-x64.zip` — entpacken und ohne Installation starten.

> **Gamepad unter Windows** — Installiere für einen virtuellen Xbox 360-Controller den optionalen Treiber [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0). Aktiviere die Fernsteuerung und das virtuelle Gamepad in den Einstellungen und verbinde den Client erneut. Maus und Tastatur funktionieren ohne Treiber. XInput unterstützt Vibration, aber keine Bewegungssensoren.

---

## Schnellstart & Kopplung

1. **AnySteamLink** starten (unter Wayland den Monitor im Systemdialog wählen).
2. **Steam Link** auf dem Endgerät öffnen und nach Hosts suchen (`<PC>` und **`<PC> (ASL)`**).
3. `<PC> (ASL)` auswählen, den **4-stelligen Code** in AnySteamLink eingeben und **Enter** drücken.
4. *(Optional)* **Verbindungs-PIN (4–8 Ziffern)** unter **Einstellungen → Netzwerk → Verbindungs-PIN** festlegen.

Konfiguration & Schlüssel (`0600`): `~/.config/anysteamlink/anysteamlink.ini` (Linux) bzw. `%LOCALAPPDATA%\AnySteamLink\anysteamlink.ini` (Windows).

---

## Aus dem Quellcode bauen

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure
python3 packaging/linux/build_packages.py
python3 packaging/windows/cross_linux.py
```
