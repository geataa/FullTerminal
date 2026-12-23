<p align="center">
  <img src="resources/app.png" alt="FullTerminal Logo" width="128" height="128" />
</p>

<h1 align="center">FullTerminal</h1>

<p align="center">
  <b>Native Windows &amp; Linux Terminal, SSH/SFTP Hub, Kubernetes Switcher, Database &amp; SQL Workspace</b><br>
  <i>Built with Pure C++20, Direct2D / OpenGL Hardware Acceleration, and Zero Web Bloatware.</i>
</p>

<p align="center">
  <img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=c%2B%2B">
  <img alt="Renderer" src="https://img.shields.io/badge/Renderer-Direct2D%20%7C%20OpenGL-45B5AC?style=flat-square">
  <img alt="Platforms" src="https://img.shields.io/badge/Platform-Windows%2010%2F11%20%7C%20Debian%20%7C%20Ubuntu-0078D6?style=flat-square">
  <img alt="License" src="https://img.shields.io/badge/License-MIT-green?style=flat-square">
  <a href="https://github.com/geataa/FullTerminal/releases"><img alt="Release" src="https://img.shields.io/badge/Release-v1.4.2-blue?style=flat-square"></a>
  <img alt="Built with Claude, Antigravity and Codex" src="https://img.shields.io/badge/Built%20with-Claude%20%7C%20Antigravity%20%7C%20Codex-8A2BE2?style=flat-square">
</p>

<p align="center">
  <img src="docs/screenshots/fullterminal_preview.png" alt="FullTerminal Desktop Preview" width="100%" />
</p>

---

## ⚡ Overview

**FullTerminal** is a single-binary, cross-platform native terminal emulator, remote server manager (SSH / SFTP), Kubernetes cluster switcher, native database & SQL workspace, and local AI agent workspace built from a single unified `main` branch for both **Windows 10/11 (`x64`)** and **Debian / Ubuntu Linux (`amd64` / `x86_64`)**.

* **Windows (`FullTerminal.exe`)**: Engineered in **C++20** with hardware-accelerated **Direct2D / DirectWrite** text rendering on D3D11/DirectComposition, native **ConPTY**, named-pipe background session daemon, and Windows DPAPI secret protection.
* **Linux (`fullterminal`, `.deb`, `AppImage`)**: Engineered in **C++20** with **OpenGL (32-bit ARGB GLX)** rendering, **FreeType2 / Fontconfig** typography & color emoji fallback, native **POSIX PTY + UNIX socket** session persistence, and XInput2 global Visor hotkeys.

---

## 📦 Installation & Supported Platforms

### Windows (`x64`)
* **Portable executable**: Download `FullTerminal.exe` or `FullTerminal-v*-windows-x64.zip` from [GitHub Releases](https://github.com/geataa/FullTerminal/releases) and run from any writable folder. Settings live in the adjacent `portable_data` directory.
* DPAPI-encrypted credentials and MCP tokens are tied to the Windows user account.

### Debian / Ubuntu Linux (`x86_64` / `amd64`)
All heavy client engines (**OpenSSL 3.6.5**, **PostgreSQL `libpq` 18.7**, **MariaDB Connector/C 3.4.11**, **FreeTDS 1.5.21**, **SQLite 3.54.1**, **zlib 1.4**) are **statically compiled** into both `FullTerminal.exe` and `fullterminal`.

| Distribution / Platform | Artifact | Notes |
| :--- | :--- | :--- |
| **Windows 10 (1809+) / 11** | `FullTerminal.exe` / Portable `.zip` | Single portable executable, static CRT, no runtime dependencies. |
| **Debian 12+ / Ubuntu 22.04+** | `fullterminal_*_amd64.deb` | `sudo apt install ./fullterminal_1.4.2_amd64.deb` (config in `~/.config/fullterminal/`). |
| **Any Linux x64 Desktop** | `FullTerminal-*-x86_64.AppImage` | `chmod +x` and run; create adjacent `portable_data/` for portable mode. |
| **Portable Linux Folder** | `FullTerminal-*-linux-x64-portable.tar.gz` | Extract and run `./FullTerminal` with local `portable_data/`. |

---

## 🌟 Key Features

### 🚀 GPU Text Rendering Engine
* **Windows**: Direct3D 11 & Direct2D / DirectWrite with subpixel anti-aliasing and vsync presentation.
* **Linux**: OpenGL 3.3+ & GLX 32-bit ARGB pipeline with FreeType2 + Fontconfig glyph shaping, Noto Color Emoji rendering, and dock-aware borderless window management (`_NET_WORKAREA` / `_GTK_WORKAREAS_D*`).
* **Standards Compliant**: VT100 / VT220 / xterm-256color, truecolor (24-bit RGB), semantic shell integration (`OSC 133`), and interactive hyperlinks (`OSC 8`).

### 🪟 Dynamic Tiling Split Panes (Herdr Architecture)
* Split any terminal tab vertically (`Ctrl+Shift+D`) or horizontally (`Ctrl+Shift+E`), zoom panes (`Ctrl+Shift+Z`), and cycle focus (`Ctrl+Alt+Arrows`).
* Preserves custom and primary tab names across pane splits, focus changes, and restarts.

### 👻 Desktop Transparency & Quake / Visor Console
* Adjustable terminal canvas opacity (**10% – 100%**) across normal, maximized, and Visor windows while keeping text, cursor, SFTP panels, and modals crisp.
* Global single-key (`F12`), modifier+key, or **2-key global hotkeys** (`RegisterHotKey` + low-level hook on Windows; XInput2 raw events on Linux), interactive bottom-edge resize, parametric **Auto-hide when focus is lost**, and **Launch on Startup** (`--startup`).

### 🌐 SSH Hub, Persistent SFTP & Kubernetes Switcher
* Visual SSH host inventory with `ProxyJump`, tag filtering, identity management, and `HashKnownHosts` verification.
* Dual-pane persistent SFTP explorer with 30-second directory caching, clickable column sorting (`▲` / `▼`), `+ File` / `+ Folder` modals, external drag-and-drop / file picker upload HUD, and full keyboard navigation. Deleting and overwriting always ask first, folders are deleted with their contents (with progress and cancel), and downloads replace the local file only when complete.
* Kubernetes multi-YAML import, scrollable cluster switcher, per-tab `KUBECONFIG` isolation, and 1-click `kubectl apply -f -` snippet streaming.

### 🗄️ Native Databases and SQL Workspaces
* Embedded static engines for **SQLite 3.54.1**, **PostgreSQL (`libpq` 18.7)**, **MySQL / MariaDB (`Connector/C` 3.4.11)**, and **SQL Server (`FreeTDS` 1.5.21)**, plus optional external **ODBC** on Windows.
* **4-mode TLS selector** (**Auto / Prefer**, **Disabled**, **Require (Self-signed)**, **Verify CA**), automatic PostgreSQL default database resolution, live schema filtering, in-place database switching, parameterized table CRUD with savepoints, and charts.
* SQL editor with highlighting, line numbers, encrypted per-connection history, and a statement time limit: `Ctrl+Enter` runs the statement at the caret, `F5` the selection, `Ctrl+Shift+Enter` everything, `Esc` cancels.
* Filter operators, row count and paging, indexes / foreign keys / DDL view, JSON cell inspector, and streaming export of all rows to CSV, JSON, or SQL. Plain reads stop at the grid limit, so multi-million-row tables open at once.

### 🔄 Persistent Background PTY Daemon, Session Recording & MCP Bridge
* Keeps local shells alive across GUI restarts (`--daemon`) via Windows named pipes or Linux UNIX sockets (`0600`), replaying up to **256 KiB** of scrollback.
* Session recording and replay in `.ftrec` and Asciinema v2 `.cast` formats (`--replay`).
* **16 MCP tools & native Prompts** over stdio (`--mcp`) and authenticated loopback HTTP (`--mcp-http`) for SSH Vault & keygen, snippets, Kubernetes YAML/kubeconfigs, SSH tunnels, SQL databases, visual pane orchestration with live GUI sync, **16-language AI Connection Prompt**, **Agent Approval Ribbon** (`Ctrl+Shift+Y` / `Ctrl+Shift+N`), and **16-language UI**.

---

## 🔨 Building & Testing from Source (Unified `main` Branch)

### Windows (MSVC / CMake / Ninja)
Prerequisites: **Windows 10/11 SDK**, **Visual Studio 2022** (Desktop development with C++), **Git**, **CMake**, and **Python 3** (tests only).
```bat
:: Build static native clients + FullTerminal.exe (outputs to FullTerminal.exe)
build.bat

:: Run full Windows CTest suite (20 suites under build\tests)
tests\run_all_tests.bat
```

### Linux / WSL2 (Debian / Ubuntu)
Prerequisites:
```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential pkg-config cmake bison flex m4 perl curl \
  libx11-dev libxi-dev libgl1-mesa-dev libfreetype6-dev libfontconfig1-dev \
  xvfb xauth mesa-utils libgl1-mesa-dri fonts-ubuntu fonts-noto-color-emoji \
  python3 python3-pil file libfuse2 openssh-client
```
Build, test, and package:
```bash
# Build static native DB/TLS clients + build/fullterminal + portable dist
make -j$(nproc)

# Run Linux test suite (under Xvfb if headless / WSL)
xvfb-run -a -s "-screen 0 1600x1000x24 +extension GLX +render -noreset" make -j$(nproc) test

# Build .deb, AppImage, Portable tarball, and SHA256SUMS into dist/
make release
```

---

## ⌨️ Essential Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl + Shift + T` | Open new tab (Default Profile) |
| `Ctrl + Shift + W` | Close active pane or active tab |
| `Ctrl + Shift + D` / `E` | Split active tab vertically / horizontally |
| `Ctrl + Shift + Z` | Toggle pane zoom (maximize active pane) |
| `Ctrl + Alt + Arrows` | Cycle focus between split panes |
| `Ctrl + Shift + I` | Toggle Broadcast Input Mode (all panes) |
| `Ctrl + Shift + M` | Toggle quick slide drawer |
| `Ctrl + Shift + C` / `V` | Copy selection / Paste with safety strip |
| `Ctrl + +` / `-` / `0` | Zoom terminal font in / out / reset (`11 pt`) |
| `Ctrl + Shift + B` / `H` / `S` | Toggle sidebar / Hosts screen / Settings screen |
| `Ctrl + Shift + R` | Start / Stop terminal session recording |
| `Ctrl + Shift + Up / Down` | Jump to previous / next command prompt (OSC 133) |
| `F12` | Toggle Quake / Visor console drop-down |
| `Double-Click Tab` | Rename tab (preserved across pane splits) |
| `Drag & Drop Tab` | Reorder top tabs smoothly (press `Esc` to cancel; order persists in session) |

---

## 🎮 Also From SkySoft / geataa

> By day, I work full-time as a software engineer. Evenings and weekends are dedicated to my passion for indie game development. In the spare moments left over from crafting games, I build tailored, ultra-lightweight native tools like FullTerminal through modern **vibe coding** with AI.
>
> When I'm not writing native tools, check out the game worlds I'm bringing to life on **Steam**, **iOS**, and **Android**:

### 🖥️ PC Games on Steam

<div align="center">

#### 🧗 [BouncyClimb](https://store.steampowered.com/app/4787630/)
*A high-octane, physics-defying multiplayer climbing and platforming adventure! Race against your friends, scale hazardous heights, and master the bounce.*

[![Play BouncyClimb on Steam](https://img.shields.io/badge/Steam-BouncyClimb-1b2838?style=for-the-badge&logo=steam&logoColor=white)](https://store.steampowered.com/app/4787630/)

---

#### 🍸 [Neon Angora](https://store.steampowered.com/app/4447940/)
*A groundbreaking social simulation and nightclub roleplaying experience powered by Local LLM AI. No canned dialogue trees—speak your mind, influence dynamic NPCs, uncover secrets, and experience a living story that reacts to who you choose to be.*

[![Play Neon Angora on Steam](https://img.shields.io/badge/Steam-Neon%20Angora-1b2838?style=for-the-badge&logo=steam&logoColor=white)](https://store.steampowered.com/app/4447940/)

</div>

---

### 📱 Mobile Games (Free on iOS & Android Closed Beta)

Both mobile titles are **free to play on iPhone (App Store)** and currently in **Android Closed Testing** on Google Play. If you have an Android device, joining with your Google Play Gmail account and staying opted in for **14 days** helps tremendously toward the public Play Store launch!

<div align="center">

#### 🌿 [Hedge & Haven](https://apps.apple.com/app/id6831953060)
*A cozy yet clever 3D tactical puzzle game! Strategically place limited fences across terraced 3D gardens to protect your sleeping friend from nocturnal creatures and carve out the largest possible safe haven.*

[![Download Hedge & Haven on the App Store](https://img.shields.io/badge/App_Store-Free_on_iOS-0D96F6?style=for-the-badge&logo=apple&logoColor=white)](https://apps.apple.com/app/id6831953060)

**🤖 Android Closed Beta (2 quick steps):**
1. [Join the Testers Google Group](https://groups.google.com/g/hedgehaven-testers/about)
2. [Opt in & Download on Google Play](https://play.google.com/apps/testing/com.ilterurgup.hedgeandhaven)

---

#### 🧟 [FingerRace: Zombie Road](https://apps.apple.com/app/id6834077431)
*A fast-paced, zombie-packed old-school arcade racing game! Dodge hazards, smash through hordes of the undead, and chase high scores in pure retro arcade style.*

[![Download FingerRace: Zombie Road on the App Store](https://img.shields.io/badge/App_Store-Free_on_iOS-0D96F6?style=for-the-badge&logo=apple&logoColor=white)](https://apps.apple.com/app/id6834077431)

**🤖 Android Closed Beta (2 quick steps):**
1. [Join the Testers Google Group](https://groups.google.com/g/fingerrace-testers/about)
2. [Opt in & Download on Google Play](https://play.google.com/apps/testing/com.ilterurgup.fingerrace)

</div>

---

## 📄 License

FullTerminal is distributed under the **[MIT License](LICENSE)**. You are completely free to use, modify, distribute, and integrate it into private or commercial environments.

<p align="center">
  Crafted with passion, C++20, and Vibe Coding by <b>SkySoft / geataa</b>.
</p>
