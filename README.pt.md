<div align="center">

<img src="assets/ico_desktop_512_512.png" alt="AnySteamLink" width="128" height="128" />

# AnySteamLink

**Host multiplataforma de Steam Remote Play para Linux e Windows — funciona junto com o Steam.**

[English](README.md) · [Русский](README.ru.md) · [Español](README.es.md) · **Português** · [Deutsch](README.de.md) · [日本語](README.ja.md) · [简体中文](README.zh.md) · [한국어](README.ko.md)

[![Version](https://img.shields.io/badge/version-0.2.0--beta.1-orange)](https://github.com/Onizuk0/anysteamlink)
[![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20x64-blue)](https://github.com/Onizuk0/anysteamlink)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)](https://github.com/Onizuk0/anysteamlink)

</div>

> [!WARNING]
> **Versão Beta (`0.2.0-beta.1`):** O AnySteamLink está atualmente em **beta**. Ele ainda **não foi totalmente testado** em todas as distribuições Linux, ambientes gráficos, configurações do Windows, GPUs e dispositivos clientes. Use apenas em uma **rede local confiável**, pois vídeo e áudio são transmitidos sem criptografia.

---

## Visão geral

O **AnySteamLink** permite transmitir sua área de trabalho, jogos e perfis de aplicativos personalizados para **clientes oficiais do Steam Link** (Android, iOS, Steam Deck, Smart TVs e forks compatíveis) — sem fechar o Steam e sem precisar de outro aplicativo cliente.

Escrito em **C++20** com interface nativa em **SDL2** (sem WebUI no navegador), oferece suporte a **8 idiomas**, temas claro e escuro, **bandeja do sistema** no Linux e Windows e codificação por hardware/software até **AV1** e **Vulkan PyroWave**.

---

## Capturas de tela

| Janela principal e perfis | Inicializador remoto em tela cheia |
| :---: | :---: |
| <img src="assets/main_menu_screenshot.png" alt="AnySteamLink Main Menu" width="460" /> | <img src="assets/launcher_screenshot.png" alt="AnySteamLink Remote Launcher" width="460" /> |

---

## Por que AnySteamLink em vez de Moonlight?

| Recurso | **AnySteamLink** | Moonlight (+ Sunshine) |
| --- | --- | --- |
| **Compatibilidade de cliente** | Funciona direto no app **oficial Steam Link** (Android, iOS, Steam Deck, TV) | Exige instalar o cliente separado Moonlight |
| **Convivência com o Steam** | **Funciona junto com o Steam** no mesmo PC (`PC` e `PC (ASL)` aparecem lado a lado) | Substitui ou compete com o fluxo do Steam Remote Play |
| **PyroWave de latência ultrabaixa** | Codec wavelet **Vulkan PyroWave** integrado para latência mínima | Não suportado (apenas H.264 / HEVC / AV1) |
| **Codecs e cor** | **H.264, HEVC, AV1, PyroWave**, **HDR10 (`BT.2020/PQ`)**, **YUV 4:4:4** | H.264, HEVC, AV1, HDR, YUV 4:4:4 |
| **Linux Wayland e X11** | **PipeWire ScreenCast** nativo + **NvFBC** opcional no X11; pacotes `.deb`, `.rpm` e Arch configuram permissões e firewall automaticamente | Configuração manual de portal/headless ou `cap_sys_admin` dependendo da distro |
| **Interface e UX** | App nativo em **C++20 + SDL2**, temas claro/escuro, **8 idiomas**, bandeja do sistema | WebUI no navegador para configurar o host |
| **Inicializador remoto** | **Inicializador remoto** integrado em tela cheia com capas PNG, comandos de início/parada e pasta de trabalho | Lista simples de apps sem inicializador SDL com capas |
| **Segurança e acesso** | Pareamento de 4 dígitos + **PIN de conexão opcional (4–8 dígitos)** com bloqueio contra tentativas | Apenas PIN de pareamento |
| **Áudio** | Mono, Estéreo, **5.1**, **7.1** (Opus/PCM) + entrada de microfone remoto (Linux) | Estéreo / 5.1 / 7.1 |

---

## Principais recursos

- **Codecs de vídeo:** H.264, HEVC, AV1 (NVENC / VAAPI / QSV / AMF / software) + **Vulkan PyroWave**.
- **Cor e qualidade:** HDR10 (`BT.2020/PQ`), YUV 4:4:4, taxa de bits adaptável, limites mínimo e máximo, limites de FPS e resolução, predefinições de latência e qualidade.
- **Áudio:** Opus / PCM até **7.1** (`48 kHz`) e roteamento de microfone remoto no Linux.
- **Entrada:** mouse, teclado, toque, controle virtual no Linux (`uinput`) e layout **Mobile Touch**.
- **Modos de descoberta:** padrão (UDP `27047` + compartilhamento de UDP `27036`), `--with-steam` (`systemd-run` no Linux) e `--standalone` (UDP `27036` direto sem o Steam).
- **Bandeja do sistema:** minimizar para a bandeja ao fechar, desconectar transmissões ativas, reabrir a janela ou sair completamente.
- **8 idiomas:** English, Русский, Español, Português (Brasil), Deutsch, 日本語, 简体中文, 한국어.

---

## Instalação (`0.2.0-beta.1`)

Os pacotes x86-64 pré-compilados estão em [`build/dist/`](build/dist/):

### Linux (pacotes nativos)
- **Debian / Ubuntu:** `sudo apt install ./build/dist/anysteamlink_0.2.0~beta1-1_amd64.deb`
- **Fedora:** `sudo dnf install ./build/dist/anysteamlink-0.2.0~beta1-1.x86_64.rpm`
- **Arch / CachyOS:** `sudo pacman -U ./build/dist/anysteamlink-0.2.0beta1-1-x86_64.pkg.tar.zst`

### Windows 10 / 11 (x64)
- **Instalador (recomendado):** `build/dist/AnySteamLink-Setup-x64.exe` — escolha de pasta, atalhos no Menu Iniciar e Área de Trabalho, serviço `AnySteamLinkDiscovery`, regras no Firewall do Windows e `Uninstall.exe`.
- **Arquivo portátil:** `build/dist/AnySteamLink-Windows-x64.zip` — extraia e execute sem instalação.

> **Nota sobre Windows:** o controle virtual (`ViGEm`) ainda não foi implementado no Windows; mouse, teclado, áudio, DXGI Desktop Duplication (com HDR10 e fallback GDI), Vulkan PyroWave e bandeja funcionam normalmente.

---

## Início rápido e pareamento

1. Abra o **AnySteamLink** (no Wayland, selecione a tela no diálogo do sistema).
2. Abra o **Steam Link** no seu dispositivo e procure hosts. Você verá seu PC (Steam) e **`<PC> (ASL)`**.
3. Selecione `<PC> (ASL)`, digite o **código de 4 dígitos** no AnySteamLink e pressione **Enter**.
4. *(Opcional)* Defina um **PIN de conexão (4–8 dígitos)** em **Configurações → Rede → PIN de conexão**.

Configuração e chaves (`0600`): `~/.config/anysteamlink/anysteamlink.ini` (Linux) e `%LOCALAPPDATA%\AnySteamLink\anysteamlink.ini` (Windows).

---

## Compilação a partir do código-fonte

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure
python3 packaging/linux/build_packages.py
python3 packaging/windows/cross_linux.py
```
