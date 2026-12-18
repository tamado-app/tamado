<p align="center">
  <a href="README.md">Русский</a> · <b>English</b>
</p>

<p align="center">
  <img src="docs/images/tamado-icon.png" alt="Tamado" width="104" />
</p>

<h1 align="center">Tamado</h1>

<p align="center">
  Lightweight native taskbar capsule &amp; glass control center for <b>Windows 11</b>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Windows%2011-x64-0078D4?style=flat-square" alt="Windows 11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B20-Win32%20%2F%20Direct2D-5C6BC0?style=flat-square" alt="C++20 Win32" />
  <img src="https://img.shields.io/badge/RAM-~25%20MB%20idle-2E9E6B?style=flat-square" alt="RAM ~25 MB" />
  <img src="https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square" alt="GPL-3.0" />
</p>

<p align="center">
  <img src="docs/images/showcase-hero.png" alt="Tamado — floating glass control center and Windows 11 taskbar capsule" width="900" />
</p>

> **Language note:** Tamado `v1.0.0` ships with a **Russian user interface**. Full English UI localization is planned for a future release.

---

**Tamado** (*tama* — pearl / capsule + *mado* — window) is written in pure **C++20 + Win32 + software Direct2D/DirectWrite** — with no Electron, WebView2, WinUI 3, administrator privileges (UAC), or kernel drivers.

- **Tiny footprint:** **~25 MB RAM** idle (≤ 45 MB budget), **≤ 60 MB** with popup and Settings open, **~0% CPU** at rest.
- **Single native process:** `Tamado.exe`, zero injection (`SetParent`) into `explorer.exe`, and zero modification of the Windows system tray.
- **Modular:** every block can be toggled off — disabled modules are neither rendered nor polled in the background.
- **Supported OS:** **Windows 11 (64-bit, 22H2+)**.

---

## Key Features

### Taskbar Capsule (Multi-Monitor Ready)
- 4-zone layout (`Quick Buttons · Devices & PC · AI / Timers · Player`) with stable width and zero layout jitter.
- Automatically fits next to the system tray or on the left corner; **All monitors** mode mirrors the capsule to secondary taskbars with independent DPI, auto-hide, and per-monitor fullscreen hiding.
- **Instant capsule controls:** microphone mute, live webcam activity indicator (Windows Media Foundation, no UAC), customizable quick-action slots (including **Handy** dictation preset or any `.exe`), and a dedicated right-side media button with gestures (**1× play/pause · 2× next · 3× previous**).
- **Live timers in the capsule:** compact pill with `MM:SS` countdown (< 1 hour) and a subtle progress bar for **Focus** and **Keep Awake**.
- **Scroll wheel over the capsule** adjusts master volume smoothly without opening the popup.

### Floating Control Center
- **Wireless battery & smart forecast:** Bluetooth Classic, Bluetooth LE (GATT Battery Service), and Logitech HID++ 2.0 (Bolt / Unifying / Lightspeed) with a self-learning remaining runtime estimate.
- **Audio, per-app mixer & mini-player:** UAC-free output/microphone switching, smooth volume slider, per-app session mixer, and Windows SMTC mini-player with live album art and subtle ambient tinting.
- **PC telemetry:** CPU (frequency-aware), RAM, GPU (`%`, temperature, and VRAM via standard Windows APIs — no kernel drivers), network, disks, and top processes on click; laptop display brightness and Windows power modes (`Quiet / Balanced / Performance`).
- **Focus (Pomodoro) & Keep Awake:**
  - **Focus:** `15 / 25 / 45 / 50 min` presets + custom duration stepper, live countdown ring (`Pause / +5m / Stop`), glass completion toast (`5m break / +5m / Done`), and configurable chime (`Soft chime / System / Silent`).
  - **Keep Awake:** `30m / 1h / 2h / Indefinite` + custom timer (`15m–12h`), with `Keep display on` and `Show in capsule` toggles.
- **Quick actions:** Keep Awake, Focus, Screenshot, Screen Recording (native Windows 11 Snipping Tool via `Win + Shift + R`), Task Manager, live **Bluetooth** and **Wi-Fi** radio toggles without UAC (`Windows.Devices.Radios`), and custom `.exe` launchers with native icons.
- **AI usage limits (optional):** local quota tracking for **Codex**, **Gemini (Antigravity)**, and **OpenCode** via hidden `ConPTY` (zero terminal flicker), auto-discovery, and one-click setup; hidden automatically if no supported AI CLI is installed.

### Visual Craft & Settings
- **4 surface styles:** **Quiet Glass** (clean live blur without Microsoft's grey veil), **Liquid Glass** (subtle edge refraction), **Native Windows 11**, and **Clean Solid**.
- Dark & light themes (plus High Contrast fallback), **5 fonts** (`Segoe UI Variable`, `Inter`, `Golos Text`, `Onest`, `IBM Plex Sans`), **3 text sizes**, **3 icon packs** (`Phosphor`, `Lucide`, `Fluent`), and custom accent colors.
- Unified canvas Settings window with live search (`Ctrl+F`), live capsule/popup preview, and secret-free config export/import.

<p align="center">
  <img src="docs/images/showcase-themes-capsule.png" alt="Tamado visual themes and taskbar capsule states" width="900" />
</p>

<p align="center">
  <img src="docs/images/showcase-settings.png" alt="Tamado Settings window with live search and preview" width="900" />
</p>

---

## Installation & Portable Mode

Download the latest release from [GitHub Releases](https://github.com/tamado-app/tamado/releases):

1. **User-level Installer (`Tamado-1.0.0-win64-setup.exe`):**
   - Zero UAC required — installs into `%LOCALAPPDATA%\Tamado\`.
   - Creates a Start Menu shortcut, optional autostart, and clean uninstallation via Windows *Installed apps*.
2. **Portable Archive (`Tamado-1.0.0-win64-portable.zip`):**
   - Extract anywhere and run `Tamado.exe`.
   - The `tamado.portable` marker next to the executable keeps all settings and battery forecast data inside `.\data\`.

> **Windows SmartScreen note:** Because Tamado is a free open-source release without a commercial EV code-signing certificate, Windows may show *"Windows protected your PC"* on first run. Click **More info → Run anyway**, verify the checksum against `SHA256SUMS.txt`, or build directly from source below.

### Updates
Optional daily update check (or manual check) under **Settings → General → Updates**. Downloads happen strictly over HTTPS from official GitHub domains with mandatory **SHA-256** verification (`SHA256SUMS.txt`) and install only on your explicit click.

---

## Building from Source

Requirements: **Windows 11 (x64)**, Visual Studio 2022 / 2026 with *Desktop development with C++* (MSVC + CMake + Ninja).

```powershell
# Release build and automated tests (runs on an isolated hidden desktop)
pwsh -NoProfile -File scripts/check.ps1

# Package release artifacts (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.0.0
```

---

## Privacy & Security

- **Zero telemetry** or analytics.
- **No UAC** and **no kernel drivers**.
- Secrets are stored exclusively via Windows Credential Manager / per-user DPAPI; exported configs never include tokens or keys.

---

## Support the Project {#support}

If Tamado makes your Windows 11 workflow calmer and faster:
- Star ⭐ the [tamado-app/tamado](https://github.com/tamado-app/tamado) repository and share it with others.
- Report bugs or suggest improvements in [Issues](https://github.com/tamado-app/tamado/issues).

---

## License

Licensed under the **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE). Bundled open-source fonts and icon subsets are listed in [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
