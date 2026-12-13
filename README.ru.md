<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Кроссплатформенный хост Steam Remote Play для Linux и Windows — работает одновременно со Steam.**

[English](README.md) · **Русский** · [Español](README.es.md) · [Português](README.pt.md) · [Deutsch](README.de.md) · [日本語](README.ja.md) · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **Бета-версия (`0.2.0-beta.2`):** AnySteamLink сейчас находится в стадии **бета-тестирования**. Программа ещё **не проверена до конца** на всех дистрибутивах Linux, окружениях рабочего стола, конфигурациях Windows, видеокартах и клиентских устройствах. Используйте её только в **доверенной локальной сети**, так как видео и звук передаются без шифрования.

---

## Обзор

**AnySteamLink** позволяет транслировать рабочий стол, игры и пользовательские профили приложений в **официальные клиенты Steam Link** (Android, iOS, Steam Deck, Smart TV и совместимые форки) — не закрывая Steam и без установки отдельного клиента.

Программа написана на **C++20** с нативным интерфейсом на **SDL2** (без браузерного WebUI), поддерживает **8 языков**, тёмную и светлую темы, работу в **системном трее** на Linux и Windows, а также аппаратное и программное кодирование вплоть до **AV1** и **Vulkan PyroWave**.

---

## Скриншоты

| Главное окно и профили | Удалённый лаунчер на клиенте |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Чем AnySteamLink лучше Moonlight?

| Возможность | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **Совместимость с клиентами** | Работает напрямую с **официальным приложением Steam Link** (Android, iOS, Steam Deck, TV) | Требует установки отдельного клиента Moonlight |
| **Работа рядом со Steam** | **Работает одновременно со Steam** на одном ПК (`PC` и `PC (ASL)` видны рядом) | Заменяет собой или конфликтует с рабочим процессом Steam Remote Play |
| **Сверхнизкая задержка PyroWave** | Встроенный вейвлет-кодек **Vulkan PyroWave** для минимальной задержки | Не поддерживается (только H.264 / HEVC / AV1) |
| **Кодеки и цвет** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (HEVC / AV1, `BT.2020/PQ`)**, **YUV 4:4:4 (PyroWave)** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland и X11** | Нативный **PipeWire ScreenCast** + опционально **NvFBC** на X11; пакеты `.deb`, `.rpm`, Arch сами настраивают права и фаервол | Ручная настройка портала/headless или `cap_sys_admin` в зависимости от дистрибутива |
| **Интерфейс и удобство** | Нативное приложение на **C++20 + SDL2**, тёмная/светлая темы, **8 языков**, системный трей | Конфигурация через веб-интерфейс в браузере |
| **Лаунчер приложений** | Встроенный полноэкранный **удалённый лаунчер** с PNG-обложками, командами запуска/выхода и рабочими папками | Простой список приложений без встроенного SDL-лаунчера с обложками |
| **Безопасность и доступ** | 4-значное сопряжение + опциональный **PIN подключения (4–8 цифр)** с защитой от перебора | Только PIN при сопряжении |
| **Звук** | Моно, Стерео, **5.1**, **7.1** (Opus/PCM) + выход удалённого микрофона (Linux) | Стерео / 5.1 / 7.1 |

---

## Основные возможности

- **Видеокодеки:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / программный режим) + **Vulkan PyroWave**.
- **Цвет и качество:** HDR10 (HEVC / AV1, `BT.2020/PQ`), режим YUV 4:4:4 (PyroWave), адаптивный битрейт, настраиваемые минимум и потолок битрейта, лимиты FPS и разрешения, пресеты задержки и качества.
- **Звук:** Opus / PCM до **7.1** (`48 кГц`), а также маршрутизация удалённого микрофона на Linux.
- **Управление:** мышь, клавиатура, сенсорное управление, виртуальный геймпад на Linux (`uinput`) / Windows (`ViGEmBus`) и поддержка раскладки **Mobile Touch**.
- **Режимы поиска:**
  - **Обычный:** слушает UDP `27047` и делит UDP `27036` со Steam через `asl-discovery` (Linux) или службу `AnySteamLinkDiscovery` (Windows).
  - `--with-steam`: запрашивает временный приёмник на сеанс через `systemd-run` на Linux.
  - `--standalone`: напрямую занимает UDP `27036`, когда Steam закрыт.
- **Системный трей:** сворачивание в трей при закрытии окна, быстрое отключение активной трансляции, открытие окна и полный выход (KDE/GNOME/Budgie/XFCE/Hyprland через StatusNotifierItem и Windows через `Shell_NotifyIconW`).
- **8 языков интерфейса:** English, Русский, Español, Português (Brasil), Deutsch, 日本語, 简体中文, 한국어.

---

## Установка (`0.2.0-beta.2`)

Готовые пакеты x86-64 после публикации можно скачать в [GitHub Releases](https://github.com/Onizuk0/anysteamlink/releases). Выполняйте команды установки из папки со скачанными пакетами.

### Linux (нативные пакеты)
Пакеты автоматически настраивают `cap_net_raw` для `asl-discovery`, права на `/dev/uinput` и правила `ufw` / `firewalld`:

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
- **Установщик (рекомендуется):** `AnySteamLink-Setup-x64.exe` — выбор пути установки, ярлыки на рабочем столе и в меню «Пуск», регистрация службы `AnySteamLinkDiscovery` для работы рядом со Steam, правила брандмауэра Windows и `Uninstall.exe`.
- **Portable-архив:** `AnySteamLink-Windows-x64.zip` — распакуйте и запускайте без установки (для работы рядом со Steam без службы установщика используйте режим без Steam или зарегистрируйте службу).

> **Геймпад в Windows** — Для эмуляции одного геймпада Xbox 360 отдельно установи драйвер [ViGEmBus 1.22.0](https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0). В разделе **Настройки → Управление** включи **Удалённое управление** и **Виртуальный геймпад**, затем переподключи клиент. ASL работает с драйвером напрямую. Для клавиатуры и мыши он не нужен. Вибрация поддерживается, гироскоп и акселерометр через XInput не передаются.

---

## Быстрый старт и сопряжение

1. Запустите **AnySteamLink** (под Wayland выберите экран/монитор в системном диалоге).
2. Откройте **Steam Link** на телефоне, планшете, ТВ или консоли и запустите поиск ПК.
   - В списке появятся ваш ПК (Steam) и **`<ПК> (ASL)`** (AnySteamLink).
3. Выберите `<ПК> (ASL)`, введите показанный клиентом **4-значный код** в окно AnySteamLink и нажмите **Enter**.
4. *(По желанию)* Задайте **PIN подключения (4–8 цифр)** в **Настройки → Сеть → PIN подключения**, чтобы запрашивать пароль при каждом старте трансляции.

Настройки и ключи сопряжения хранятся локально с правами `0600`:
- **Linux:** `~/.config/anysteamlink/anysteamlink.ini`
- **Windows:** `%LOCALAPPDATA%\AnySteamLink\anysteamlink.ini`

---

## Сборка из исходников

### Linux
```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```
Сборка пакетов `.deb`, `.rpm` и `.pkg.tar.zst`:
```sh
python3 packaging/linux/build_packages.py
```

### Windows (кросс-сборка из Linux или MSYS2)
```sh
# Из Linux (MinGW-w64):
python3 packaging/windows/cross_linux.py

# Нативно на Windows (MSYS2 UCRT64):
packaging\windows\build.cmd
```
