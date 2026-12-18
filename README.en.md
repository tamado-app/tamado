<p align="center">
  <a href="README.md">Русский</a> · <b>English</b>
</p>

<p align="center">
  <img src="docs/images/tamado-icon.png" alt="Tamado" width="108" />
</p>

<h1 align="center">Tamado</h1>

<p align="center">
  Lightweight native taskbar capsule &amp; glass control center for <b>Windows 11</b>
</p>

<p align="center">
  <a href="https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-setup.exe">
    <img src="https://img.shields.io/badge/%E2%AC%87%20Download%20for%20Windows%2011-v1.0.0-2563EB?style=for-the-badge" alt="Download Tamado for Windows 11" />
  </a>
  &nbsp;
  <a href="https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-portable.zip">
    <img src="https://img.shields.io/badge/Portable%20Archive-.zip-334155?style=for-the-badge" alt="Portable Archive (.zip)" />
  </a>
</p>

<p align="center">
  <sub>
    Windows 11 (64-bit) · No admin rights required · Free &amp; Open Source (GPL-3.0) ·
    <a href="https://github.com/tamado-app/tamado/releases/latest">All releases &amp; SHA-256</a>
  </sub>
</p>

<p align="center">
  <img src="docs/images/showcase-hero.png" alt="Tamado — floating glass control center and Windows 11 taskbar capsule" width="900" />
</p>

<p align="center">
  <b>~25 MB RAM idle</b> · <b>~0% CPU at rest</b> · <b>Single native binary, zero UAC</b> · <b>Zero telemetry</b>
</p>

> **Language note:** Tamado `v1.0.0` currently ships with a **Russian UI**. Full English localization is planned for an upcoming release.

---

**Tamado** (*tama* — pearl / capsule + *mado* — window) keeps your everyday essentials right on the Windows 11 taskbar: wireless battery levels, audio & media controls, live PC temperatures, Focus timer, and quick actions. Every module can be turned off — disabled blocks are neither shown nor polled in the background.

## Highlights

- **Taskbar Capsule:** sits cleanly next to the system tray (or across all monitors), showing device batteries, PC stats, live timers, and a reactive media equalizer. One-click mic mute, live webcam activity indicator, mouse-wheel volume control, and media gestures (**1× play/pause · 2× next · 3× previous**).
- **Wireless Batteries with Forecast:** tracks Bluetooth mice, keyboards, headsets, and Logitech receivers — and learns to estimate remaining runtime in hours or days.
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

1. **Standard Installer ([Tamado-1.0.0-win64-setup.exe](https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-setup.exe)):**
   - Installs without UAC into `%LOCALAPPDATA%\Tamado\`.
   - Adds a Start Menu shortcut, optional autostart, and clean uninstallation via Windows *Installed apps*.
2. **Portable Mode ([Tamado-1.0.0-win64-portable.zip](https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-portable.zip)):**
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
- **UAC-free Windows APIs:** Core Audio (`IAudioSessionManager2`, `IPolicyConfig`), WinRT SMTC, Windows Media Foundation (`MFCreateSensorActivityMonitor`), `Windows.Devices.Radios`, BLE GATT Battery Service + Bluetooth Classic + Logitech HID++ 2.0, WDDM/NVML/ADL, and hidden-desktop `ConPTY`.
- **Architecture:** [docs/02-architecture.md](docs/02-architecture.md) · **Design System:** [DESIGN.md](DESIGN.md).

**Build requirements:** Windows 11 (x64), Visual Studio 2022 / 2026 (*Desktop development with C++*, MSVC + CMake + Ninja).

```powershell
# Release build and automated tests (runs on an isolated hidden desktop)
pwsh -NoProfile -File scripts/check.ps1

# Package release artifacts (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.0.0
```

</details>

---

## Support the Project {#support}

If Tamado makes Windows 11 calmer and faster for you:
- Star ⭐ the [tamado-app/tamado](https://github.com/tamado-app/tamado) repository and share it with others.
- Found a bug or have an idea? Open an issue in [Issues](https://github.com/tamado-app/tamado/issues).

---

## License

Open-source under **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE). Bundled open-source fonts and icon subsets are listed in [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
