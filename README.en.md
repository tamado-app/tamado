<p align="center">
  <a href="README.md">Русский</a> · <b>English</b>
</p>

<p align="center">
  <img src="docs/images/tamado-icon.png" alt="Tamado" width="108" />
</p>

<h1 align="center">Tamado</h1>

<p align="center">
  Lightweight native taskbar capsule and glass control center for <b>Windows 11</b>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Windows%2011-x64-0078D4?style=flat-square" alt="Windows 11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B20-Win32%20%2F%20Direct2D-5C6BC0?style=flat-square" alt="C++20 Win32 Direct2D" />
  <img src="https://img.shields.io/badge/RAM-~25%20MB-2E9E6B?style=flat-square" alt="RAM ~25 MB" />
  <img src="https://img.shields.io/badge/CPU-~0%25%20idle-2E9E6B?style=flat-square" alt="CPU ~0% idle" />
  <img src="https://img.shields.io/badge/License-GPL--3.0-475569?style=flat-square" alt="GPL-3.0" />
</p>

<p align="center">
  <a href="https://github.com/tamado-app/tamado/releases/latest"><img src="https://img.shields.io/badge/-Download%20Tamado-2563EB?style=for-the-badge" alt="Download Tamado" /></a>
  &nbsp;
  <a href="#support"><img src="https://img.shields.io/badge/-Support%20the%20Project-334155?style=for-the-badge" alt="Support the Project" /></a>
</p>

<p align="center">
  <sub>
    Direct links:
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.1.0/Tamado-1.1.0-win64-setup.exe">Installer (.exe)</a> ·
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.1.0/Tamado-1.1.0-win64-portable.zip">Portable (.zip)</a> ·
    No admin rights required ·
    <a href="https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt">SHA-256</a>
  </sub>
</p>

<p align="center">
  <img src="docs/images/showcase-hero.png" alt="Tamado — floating glass control center and Windows 11 taskbar capsule" width="900" />
</p>

> **Language note:** Tamado `v1.1.0` currently ships with a **Russian UI**. Full English localization is planned for an upcoming release.

---

**Tamado** (*tama* — pearl / capsule + *mado* — window) keeps your everyday essentials right on the Windows 11 taskbar: wireless battery levels, audio & media controls, live PC temperatures, Focus timer, and quick actions. Every module can be turned off — disabled blocks are neither shown nor polled in the background.

## Highlights

- **Taskbar Capsule:** sits cleanly next to the system tray (or across all monitors), showing device batteries, PC stats, live timers, and a reactive media equalizer. One-click mic mute, live webcam activity indicator, mouse-wheel volume control, and media gestures (**1× play/pause · 2× next · 3× previous**).
- **Wireless Batteries with Forecast:** tracks mice, keyboards, headsets, and gamepads over Bluetooth, through 2.4 GHz receivers of popular brands (Logitech, Razer, Attack Shark, VGN / VXE, AULA, Rapoo, and more; extended beta support for SteelSeries, Corsair, HyperX, ASUS ROG, and Glorious can be enabled in Settings), and AirPods / Beats (left, right, and case) — and learns to estimate remaining runtime in hours or days. Missing a device? One-click diagnostics export with no personal data.
- **Audio, Per-App Mixer & Mini-Player:** switch outputs and microphones in two clicks, adjust volume per app, and control playback with live album art.
- **Focus (Pomodoro) & Keep Awake:** built-in Pomodoro timer with a glass completion toast and soft chime, plus custom keep-awake / keep-display-on timers visible right in the capsule.
- **PC Telemetry & Quick Actions:** CPU, RAM, GPU usage & temperature, top processes on click, laptop display brightness & power modes, plus screenshot, screen recording, Bluetooth/Wi-Fi toggles, Task Manager, and custom app launchers.
- **Optional AI Usage Limits:** local quota tracking for **Codex**, **Gemini (Antigravity)**, and **OpenCode** with zero terminal flicker — automatically hidden if no supported AI CLI is installed.
- **Make It Yours:** 4 surface styles (**Quiet Glass**, **Liquid Glass**, **Native Windows 11**, **Clean Solid**), dark & light themes, 5 fonts, 3 icon packs, custom accent colors, and a live-search Settings window (`Ctrl+F`).

<p align="center">
  <img src="docs/images/showcase-themes-capsule.png" alt="Tamado visual themes and taskbar capsule states" width="900" />
</p>

<p align="center">
  <img src="docs/images/showcase-settings.png" alt="Tamado Settings window with live search and preview" width="900" />
</p>

---

## Installation & Updates

1. **Standard Installer ([Tamado-1.1.0-win64-setup.exe](https://github.com/tamado-app/tamado/releases/download/v1.1.0/Tamado-1.1.0-win64-setup.exe)):**
   - Installs without UAC into `%LOCALAPPDATA%\Tamado\`.
   - Adds a Start Menu shortcut, optional autostart, and clean uninstallation via Windows *Installed apps*.
2. **Portable Mode ([Tamado-1.1.0-win64-portable.zip](https://github.com/tamado-app/tamado/releases/download/v1.1.0/Tamado-1.1.0-win64-portable.zip)):**
   - Extract the `Tamado` folder anywhere and run `Tamado.exe`.
   - All settings stay inside `.\data\` thanks to the bundled `tamado.portable` marker.

> **Windows SmartScreen note:** Because Tamado is a free open-source release without a paid commercial code-signing certificate, Windows may show *"Windows protected your PC"* on first run. Click **More info → Run anyway**, verify hashes in [SHA256SUMS.txt](https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt), or build directly from source below.

**Updates:** optional silent daily check under **Settings → General → Updates**. Downloads verify **SHA-256** automatically and install strictly on your click.

---

## Privacy

- **Zero telemetry** or background analytics.
- **No UAC** and **no kernel drivers**.
- Update checks talk strictly to official GitHub HTTPS endpoints; exported settings never include tokens or keys.

---

<details>
<summary><b>For Developers: Architecture & Building from Source</b></summary>

- **Stack:** pure **C++20 + Win32 + software Direct2D/DirectWrite** — no Electron, WebView2, WinUI 3, `SetParent` injection into `explorer.exe`, or kernel drivers (`WinRing0` / `PawnIO`).
- **UAC-free Windows APIs:** Core Audio (`IAudioSessionManager2`, `IPolicyConfig`), WinRT SMTC, Windows Media Foundation (`MFCreateSensorActivityMonitor`), `Windows.Devices.Radios`, BLE GATT Battery Service + Bluetooth Classic + Logitech HID++ 2.0, WDDM/NVML + AMD ADLX / Intel Level Zero (temperature read-out only), and hidden-desktop `ConPTY`.
- **Architecture:** [docs/02-architecture.md](docs/02-architecture.md) · **Design System:** [DESIGN.md](DESIGN.md).

**Build requirements:** Windows 11 (x64), Visual Studio 2022 / 2026 (*Desktop development with C++*, MSVC + CMake + Ninja).

```powershell
# Release build and automated tests (runs on an isolated hidden desktop)
pwsh -NoProfile -File scripts/check.ps1

# Package release artifacts (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.1.0
```

</details>

---

<a id="support"></a>
## Support the Project

Tamado is a free, open-source project with no ads or subscriptions. If it makes your Windows 11 setup calmer and faster, you can support its development:

<p>
  <a href="https://yoomoney.ru/fundraise/1M8EUAGGFMB.261218"><img src="https://img.shields.io/badge/-Support%20via%20YooMoney-7C3AED?style=for-the-badge" alt="Support via YooMoney" /></a>
  &nbsp;
  <a href="https://github.com/tamado-app/tamado"><img src="https://img.shields.io/badge/-Star%20on%20GitHub%20%E2%AD%90-334155?style=for-the-badge" alt="Star on GitHub" /></a>
</p>

- Star the repository and share Tamado with anyone who enjoys lightweight native Windows tools.
- Found a bug or have an idea? Open an issue in [Issues](https://github.com/tamado-app/tamado/issues).

---

## License

Open-source under **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE). Bundled open-source fonts and icon subsets are listed in [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
