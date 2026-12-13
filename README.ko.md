<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Linux 및 Windows용 크로스 플랫폼 Steam Remote Play 호스트 — Steam과 동시에 실행됩니다.**

[English](README.md) · [Русский](README.ru.md) · [Español](README.es.md) · [Português](README.pt.md) · [Deutsch](README.de.md) · [日本語](README.ja.md) · [简体中文](README.zh.md) · **한국어**

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **베타 버전 (`0.2.0-beta.2`):** AnySteamLink는 현재 **베타** 단계입니다. 모든 Linux 배포판, 데스크톱 환경, Windows 구성, GPU 및 클라이언트 기기에서 완전히 검증되지 않았습니다. 영상과 오디오는 암호화 없이 전송되므로 **신뢰할 수 있는 로컬 네트워크**에서만 사용하세요.

---

## 개요

**AnySteamLink**는 Steam을 종료하거나 별도 클라이언트를 설치할 필요 없이 **공식 Steam Link 클라이언트**(Android, iOS, Steam Deck, 스마트 TV 및 호환 포크)로 데스크톱, 게임, 사용자 지정 앱 프로필을 스트리밍할 수 있는 호스트입니다.

**C++20**과 네이티브 **SDL2** 인터페이스(브라우저 WebUI 없음)로 제작되었으며, **8개 언어**, 다크/라이트 테마, Linux 및 Windows **시스템 트레이**, 최대 **AV1** 및 **Vulkan PyroWave** 인코딩을 지원합니다.

---

## 스크린샷

| 메인 창 및 프로필 | 원격 전체 화면 런처 |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Moonlight 대비 AnySteamLink의 장점

| 기능 | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **클라이언트 호환성** | **공식 Steam Link 앱**(Android, iOS, Steam Deck, TV)에서 바로 작동 | 별도의 Moonlight 클라이언트 설치 필요 |
| **Steam과 공존** | **같은 PC에서 Steam과 동시에 실행** (`PC`와 `PC (ASL)`이 나란히 표시) | Steam Remote Play 워크플로를 대체하거나 충돌 |
| **초저지연 PyroWave** | 최소 지연을 위한 내장 **Vulkan PyroWave** 웨이블릿 코덱 | 미지원 (H.264 / HEVC / AV1만 지원) |
| **코덱 및 색상** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland 및 X11** | 네이티브 **PipeWire ScreenCast** + X11 **NvFBC**; `.deb`, `.rpm`, Arch 패키지가 권한과 방화벽을 자동 설정 | 배포판에 따라 포털 또는 `cap_sys_admin` 수동 설정 필요 |
| **인터페이스 및 UX** | 네이티브 **C++20 + SDL2** 앱, 라이트/다크 테마, **8개 언어**, 시스템 트레이 | 브라우저 기반 WebUI 설정 |
| **원격 앱 런처** | PNG 커버, 실행/종료 명령, 작업 폴더를 지원하는 내장 전체 화면 **원격 런처** | 커버가 포함된 SDL 전체 화면 런처 없는 기본 앱 목록 |
| **보안 및 접근 제어** | 4자리 페어링 + 무차별 대입 잠금 기능이 있는 선택형 **4–8자리 연결 PIN** | 페어링 PIN만 지원 |
| **오디오** | 모노, 스테레오, **5.1**, **7.1** (Opus/PCM) + 원격 마이크 싱크 (Linux) | 스테레오 / 5.1 / 7.1 |

---

## 주요 기능

- **비디오 인코더:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / 소프트웨어) + **Vulkan PyroWave**.
- **색상 및 화질:** HDR10 (HEVC / AV1, `BT.2020/PQ`), YUV 4:4:4 (PyroWave), 적응형 비트레이트, 최소/최대 비트레이트, FPS 및 해상도 제한, 인코딩 지연/화질 프리셋.
- **오디오:** Opus / PCM 최대 **7.1 채널** (`48 kHz`) 및 Linux 원격 마이크 라우팅.
- **입력:** 마우스, 키보드, 터치, Linux 가상 게임패드 (`uinput`) / Windows (`ViGEmBus`), **Mobile Touch** 레이아웃.
- **검색 모드:** 기본 (UDP `27047` + `asl-discovery` / Windows 서비스로 UDP `27036` 공유), `--with-steam` (Linux `systemd-run`), `--standalone` (Steam 종료 시 UDP `27036` 직접 사용).
- **시스템 트레이:** 닫기 시 트레이로 최소화, 활성 스트림 연결 해제, 창 다시 열기, 완전 종료.

---

## 설치 (`0.2.0-beta.2`)

x86-64 패키지는 공개 후 [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases)에서 다운로드할 수 있습니다. 설치 명령은 다운로드한 패키지가 있는 폴더에서 실행하세요.

### Linux (네이티브 패키지)
- **Debian / Ubuntu:** `sudo apt install ./anysteamlink_0.2.0~beta2-1_amd64.deb`
- **Fedora:** `sudo dnf install ./anysteamlink-0.2.0~beta2-1.x86_64.rpm`
- **Arch / CachyOS:** `sudo pacman -U ./anysteamlink-0.2.0beta2-1-x86_64.pkg.tar.zst`

### Windows 10 / 11 (x64)
- **설치 프로그램 (권장):** `AnySteamLink-Setup-x64.exe` — 설치 경로 선택, 시작 메뉴/바탕 화면 바로가기, `AnySteamLinkDiscovery` 서비스 등록, Windows 방화벽 규칙, `Uninstall.exe` 포함.
- **포터블 압축 파일:** `AnySteamLink-Windows-x64.zip` — 압축 해제 후 설치 없이 바로 실행 가능.

> **Windows 게임패드** — Xbox 360 컨트롤러 한 대를 에뮬레이트하려면 [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0) 드라이버를 별도로 설치하세요. 설정에서 원격 제어와 가상 게임패드를 켜고 다시 연결하세요. 마우스와 키보드에는 드라이버가 필요하지 않습니다. XInput은 진동을 지원하며 모션 센서는 지원하지 않습니다.

---

## 빠른 시작 및 페어링

1. **AnySteamLink**를 실행합니다(Wayland에서는 시스템 대화상자에서 화면 선택).
2. 기기에서 **Steam Link**를 열고 호스트를 검색하면 `<PC>`(Steam)와 **`<PC> (ASL)`**이 함께 표시됩니다.
3. `<PC> (ASL)`을 선택하고 클라이언트에 표시된 **4자리 코드**를 AnySteamLink에 입력한 뒤 **Enter**를 누릅니다.
4. *(선택 사항)* **설정 → 네트워크 → 연결 PIN**에서 **4–8자리 PIN**을 설정할 수 있습니다.

---

## 소스에서 빌드

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure
python3 packaging/linux/build_packages.py
python3 packaging/windows/cross_linux.py
```
