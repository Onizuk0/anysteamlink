<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**支持 Linux 与 Windows 的跨平台 Steam Remote Play 宿主端 — 可与 Steam 同时运行。**

[English](README.md) · [Русский](README.ru.md) · [Español](README.es.md) · [Português](README.pt.md) · [Deutsch](README.de.md) · [日本語](README.ja.md) · **简体中文** · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **测试版（`0.2.0-beta.2`）：** AnySteamLink 目前处于 **Beta 测试阶段**，尚未在所有 Linux 发行版、桌面环境、Windows 配置、显卡和客户端设备上完成全面验证。由于音视频流未加密传输，请仅在**受信任的局域网**中使用。

---

## 简介

**AnySteamLink** 可将您的桌面、游戏以及自定义应用配置直接串流至**官方 Steam Link 客户端**（Android、iOS、Steam Deck、智能电视及兼容分支），无需关闭 Steam，也无需安装第三方客户端。

程序采用 **C++20** 与原生 **SDL2** 桌面界面（无需浏览器 WebUI），支持 **8 种语言**、深色/浅色主题、Linux 与 Windows **系统托盘**，并支持最高 **AV1** 和 **Vulkan PyroWave** 编码。

---

## 界面截图

| 主界面与配置方案 | 客户端全屏远程启动器 |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## 为什么选择 AnySteamLink 而不是 Moonlight？

| 特性 | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **客户端兼容性** | 直接兼容**官方 Steam Link 应用**（Android、iOS、Steam Deck、TV） | 需要单独安装 Moonlight 客户端 |
| **与 Steam 共存** | **可与 Steam 在同一台电脑上同时运行**（同时显示 `PC` 与 `PC (ASL)`） | 会替代或与 Steam Remote Play 流程冲突 |
| **超低延迟 PyroWave** | 内置 **Vulkan PyroWave** 小波编解码器，实现极低延迟 | 不支持（仅 H.264 / HEVC / AV1） |
| **编码与色彩** | **H.264、HEVC、AV1、PyroWave**、**HDR10 (HEVC / AV1, `BT.2020/PQ`)**、**YUV 4:4:4 (PyroWave)** | H.264、HEVC、AV1、HDR、YUV 4:4:4 |
| **Linux Wayland 与 X11** | 原生 **PipeWire ScreenCast** + X11 可选 **NvFBC**；`.deb`、`.rpm`、Arch 安装包自动配置权限与防火墙 | 需视发行版手动配置门户或 `cap_sys_admin` |
| **界面与体验** | 原生 **C++20 + SDL2** 桌面应用，深浅主题、**8 种语言**、系统托盘 | 依赖浏览器 WebUI 进行配置 |
| **远程应用启动器** | 内置全屏**远程启动器**，支持 PNG 封面、启动/退出命令和工作目录 | 基础应用列表，无集成封面全屏启动器 |
| **安全与访问控制** | 4 位配对码 + 可选 **4–8 位连接 PIN**（带防暴力破解锁定） | 仅配对 PIN |
| **音频** | 单声道、立体声、**5.1**、**7.1** (Opus/PCM) + 远程麦克风输出 (Linux) | 立体声 / 5.1 / 7.1 |

---

## 核心功能

- **视频编码器：** H.264、HEVC、AV1（NVENC / VAAPI / QSV / AMF / 软件）+ **Vulkan PyroWave**。
- **色彩与画质：** HDR10 (HEVC / AV1, `BT.2020/PQ`)、YUV 4:4:4 (PyroWave)、自适应码率、最低/最高码率限制、帧率与分辨率限制、编码延迟与画质预设。
- **音频：** Opus / PCM 最高 **7.1 声道** (`48 kHz`)，Linux 下支持远程麦克风路由。
- **输入控制：** 鼠标、键盘、触控、Linux 虚拟手柄 (`uinput`) / Windows (`ViGEmBus`) 以及 **Mobile Touch** 布局。
- **发现模式：** 默认（UDP `27047` + 通过 `asl-discovery` / Windows 服务共享 UDP `27036`）、`--with-steam`（Linux `systemd-run`）、`--standalone`（Steam 关闭时直接占用 UDP `27036`）。
- **系统托盘：** 关闭窗口时可选择最小化到托盘、快速断开当前串流、重新打开窗口或完全退出。

---

## 安装 (`0.2.0-beta.2`)

x86-64 安装包发布后可从 [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases) 下载。请在下载的安装包所在目录中运行安装命令。

### Linux（原生安装包）
- **Debian / Ubuntu：** `sudo apt install ./anysteamlink_0.2.0~beta2-1_amd64.deb`
- **Fedora：** `sudo dnf install ./anysteamlink-0.2.0~beta2-1.x86_64.rpm`
- **Arch / CachyOS：** `sudo pacman -U ./anysteamlink-0.2.0beta2-1-x86_64.pkg.tar.zst`

### Windows 10 / 11 (x64)
- **安装程序（推荐）：** `AnySteamLink-Setup-x64.exe` — 支持自定义安装路径、创建桌面与开始菜单快捷方式、注册 `AnySteamLinkDiscovery` 系统服务、配置防火墙规则并附带 `Uninstall.exe`。
- **便携压缩包：** `AnySteamLink-Windows-x64.zip` — 解压即可免安装运行。

> **Windows 虚拟手柄** — 要模拟一个 Xbox 360 手柄，请单独安装 [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0) 驱动程序，在设置中开启远程控制和虚拟手柄，然后重新连接客户端。键盘和鼠标无需此驱动程序。XInput 支持振动，不支持运动传感器。

---

## 快速开始与配对

1. 启动 **AnySteamLink**（Wayland 下请在系统弹窗中选择要共享的屏幕）。
2. 打开设备上的 **Steam Link** 并扫描主机，您将同时看到 `<PC>`（Steam）与 **`<PC> (ASL)`**。
3. 选择 `<PC> (ASL)`，在 AnySteamLink 中输入客户端显示的 **4 位配对码**并按 **Enter**。
4. *（可选）* 在 **设置 → 网络 → 连接 PIN** 中设置 **4–8 位连接密码**。

---

## 从源码构建

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure
python3 packaging/linux/build_packages.py
python3 packaging/windows/cross_linux.py
```
