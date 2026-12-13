<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Host multiplataforma de Steam Remote Play para Linux y Windows: funciona junto con Steam.**

[English](README.md) · [Русский](README.ru.md) · **Español** · [Português](README.pt.md) · [Deutsch](README.de.md) · [日本語](README.ja.md) · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **Versión Beta (`0.2.0-beta.2`):** AnySteamLink se encuentra actualmente en fase **beta**. Todavía **no se ha probado por completo** en todas las distribuciones de Linux, entornos de escritorio, configuraciones de Windows, GPU y dispositivos cliente. Úsalo solo en una **red local de confianza**, ya que el vídeo y el audio se transmiten sin cifrar.

---

## Descripción general

**AnySteamLink** te permite transmitir tu escritorio, juegos y perfiles de aplicaciones personalizados a los **clientes oficiales de Steam Link** (Android, iOS, Steam Deck, Smart TV y forks compatibles), sin cerrar Steam y sin necesitar otra aplicación cliente.

Está escrito en **C++20** con una interfaz nativa en **SDL2** (sin WebUI en el navegador), admite **8 idiomas**, temas oscuro y claro, integración con la **bandeja del sistema** en Linux y Windows, y codificación por hardware o software hasta **AV1** y **Vulkan PyroWave**.

---

## Capturas de pantalla

| Ventana principal y perfiles | Lanzador remoto a pantalla completa |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## ¿Por qué AnySteamLink frente a Moonlight?

| Característica | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **Compatibilidad de clientes** | Funciona directamente con la app **oficial de Steam Link** (Android, iOS, Steam Deck, TV) | Requiere instalar el cliente independiente Moonlight |
| **Convivencia con Steam** | **Funciona junto con Steam** en el mismo PC (`PC` y `PC (ASL)` aparecen lado a lado) | Reemplaza o compite con el flujo de Steam Remote Play |
| **PyroWave de latencia ultrabaja** | Códec wavelet **Vulkan PyroWave** integrado para mínima latencia | No compatible (solo H.264 / HEVC / AV1) |
| **Códecs y color** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland y X11** | **PipeWire ScreenCast** nativo + **NvFBC** opcional en X11; paquetes `.deb`, `.rpm` y Arch configuran permisos y firewall automáticamente | Configuración manual de portal/headless o `cap_sys_admin` según la distro |
| **Interfaz y experiencia** | App nativa en **C++20 + SDL2**, temas claro/oscuro, **8 idiomas**, bandeja del sistema | WebUI en navegador para configurar el host |
| **Lanzador remoto** | **Lanzador remoto** integrado a pantalla completa con portadas PNG, comandos de inicio/cierre y carpetas de trabajo | Lista básica de apps sin lanzador SDL con portadas |
| **Seguridad y acceso** | Emparejamiento de 4 dígitos + **PIN de conexión opcional (4–8 dígitos)** con bloqueo ante intentos fallidos | Solo PIN de emparejamiento |
| **Audio** | Mono, Estéreo, **5.1**, **7.1** (Opus/PCM) + micrófono remoto (Linux) | Estéreo / 5.1 / 7.1 |

---

## Características principales

- **Códecs de vídeo:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / software) + **Vulkan PyroWave**.
- **Color y calidad:** HDR10 (HEVC / AV1, `BT.2020/PQ`), YUV 4:4:4 (PyroWave), tasa de bits adaptativa, límites mínimo/máximo, límites de FPS y resolución, preajustes de latencia y calidad.
- **Audio:** Opus / PCM hasta **7.1** (`48 kHz`) y enrutamiento de micrófono remoto en Linux.
- **Control:** ratón, teclado, control táctil, mando virtual en Linux (`uinput`) / Windows (`ViGEmBus`) y soporte de **Mobile Touch**.
- **Modos de detección:**
  - **Predeterminado:** escucha en UDP `27047` y comparte UDP `27036` con Steam mediante `asl-discovery` (Linux) o el servicio `AnySteamLinkDiscovery` (Windows).
  - `--with-steam`: solicita un receptor temporal de sesión en Linux mediante `systemd-run`.
  - `--standalone`: usa UDP `27036` directamente cuando Steam está cerrado.
- **Bandeja del sistema:** minimizar a la bandeja al cerrar, desconectar transmisiones activas, reabrir la ventana o salir por completo.
- **8 idiomas:** English, Русский, Español, Português (Brasil), Deutsch, 日本語, 简体中文, 한국어.

---

## Instalación (`0.2.0-beta.2`)

Descarga los paquetes x86-64 desde [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases) cuando estén disponibles. Ejecuta los comandos de instalación desde la carpeta donde descargaste los paquetes.

### Linux (paquetes nativos)
Los paquetes configuran automáticamente `cap_net_raw` en `asl-discovery`, permisos de `/dev/uinput` y reglas de `ufw` / `firewalld`:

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
- **Instalador (recomendado):** `AnySteamLink-Setup-x64.exe` — permite elegir la ruta de instalación, crea accesos directos en el menú Inicio y escritorio, registra el servicio `AnySteamLinkDiscovery`, añade reglas en el Firewall de Windows e incluye `Uninstall.exe`.
- **Archivo portable:** `AnySteamLink-Windows-x64.zip` — descomprime y ejecuta sin instalar.

> **Mando en Windows** — Para emular un mando Xbox 360, instala el controlador opcional [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0). Activa el control remoto y el mando virtual en los ajustes y vuelve a conectar el cliente. El ratón y el teclado funcionan sin el controlador. XInput admite vibración y carece de sensores de movimiento.

---

## Inicio rápido y emparejamiento

1. Inicia **AnySteamLink** (en Wayland, elige la pantalla en el diálogo del sistema).
2. Abre **Steam Link** en tu dispositivo y busca hosts. Aparecerán tu PC (Steam) y **`<PC> (ASL)`**.
3. Selecciona `<PC> (ASL)`, introduce el **código de 4 dígitos** mostrado en el cliente y pulsa **Enter**.
4. *(Opcional)* Configura un **PIN de conexión (4–8 dígitos)** en **Ajustes → Red → PIN de conexión**.

Configuración y claves (`0600`):
- **Linux:** `~/.config/anysteamlink/anysteamlink.ini`
- **Windows:** `%LOCALAPPDATA%\AnySteamLink\anysteamlink.ini`

---

## Compilar desde el código fuente

```sh
# Linux
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# Paquetes Linux (.deb / .rpm / .pkg.tar.zst)
python3 packaging/linux/build_packages.py

# Windows (compilación cruzada desde Linux o nativa en MSYS2)
python3 packaging/windows/cross_linux.py
```
