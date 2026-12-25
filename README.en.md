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
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-setup.exe">Installer (.exe)</a> ·
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-portable.zip">Portable (.zip)</a> ·
    No admin rights required ·
    <a href="https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt">SHA-256</a>
  </sub>
</p>

<p align="center">
  <img src="docs/images/en/showcase-hero.png" alt="Tamado — floating glass control center and Windows 11 taskbar capsule" width="900" />
</p>

---

**Tamado** (*tama* — pearl / capsule + *mado* — window) keeps your everyday essentials right on the Windows 11 taskbar: wireless battery levels, audio & media controls, live PC temperatures, Focus timer, and quick actions. Every module can be turned off — disabled blocks are neither shown nor polled in the background.

## Highlights

- **Taskbar Capsule:** sits cleanly next to the system tray (or across all monitors), showing device batteries, PC stats, live timers, and a reactive media equalizer. One-click mic mute, live webcam activity indicator, mouse-wheel volume control, and media gestures (**1× play/pause · 2× next · 3× previous**).
- **Wireless Batteries with Forecast:** tracks mice, keyboards, headsets, and gamepads over Bluetooth and Bluetooth LE (including Logitech BLE `HID++` and ZMK split keyboards), through 2.4 GHz receivers of popular brands (Logitech, Razer, Attack Shark, VGN / VXE, AULA, Rapoo, and more; extended beta support for SteelSeries, Corsair, HyperX, ASUS ROG, and Glorious can be enabled in Settings), plus AirPods / Beats and popular non-Apple TWS earbuds (Google Fast Pair, Samsung Galaxy Buds, OPPO / OnePlus / Realme, Sony, JBL, Anker Soundcore, Huawei) with `L · R · Case` chips — and learns to estimate remaining runtime in hours or days. Rename, hide, or remove any device; export privacy-safe diagnostics in one click.
- **Audio, Per-App Mixer & Mini-Player:** switch outputs and microphones in two clicks, adjust volume per app, and control playback with live album art.
- **Focus (Pomodoro) & Keep Awake:** built-in Pomodoro timer with a glass completion toast and soft chime, plus custom keep-awake / keep-display-on timers visible right in the capsule.
- **Quiet Opt-Out Notifications:** calm, anti-spam notices for low/critical battery, charged to 100%, AI quota status, and app updates — with an optional soft chime and automatic silence during fullscreen games and video. Toggle individual categories or disable all popups at once in Settings.
- **Global Hotkeys *(optional)*:** toggle the panel on the cursor's monitor, mute/unmute your microphone, cycle audio outputs, or start/stop Focus from any app via native Windows `RegisterHotKey` (off by default, 0% idle CPU, no keyboard hooks).
- **PC Telemetry & Quick Actions:** CPU, RAM, GPU usage & temperature, UAC-free CPU temperature (reads running Core Temp, LibreHardwareMonitor, MSI Afterburner, HWiNFO64, or AIDA64 via read-only IPC, plus a cautious laptop board sensor fallback with frozen-stub filtering), top processes on click, laptop display brightness & power modes, plus screenshot, screen recording, Bluetooth/Wi-Fi toggles, Task Manager, and custom app launchers.
- **Optional AI Usage Limits:** local quota tracking for **Codex**, **Gemini (Antigravity)**, and **OpenCode** with zero terminal flicker — automatically hidden if no supported AI CLI is installed.
- **Multilingual (English & Russian + Custom Locales):** both the app and installer match your Windows language automatically and switch instantly without restart; contribute or test new languages with a single JSON file ([docs/TRANSLATING.md](docs/TRANSLATING.md)).
- **Make It Yours:** 4 surface styles (**Quiet Glass**, **Liquid Glass**, **Native Windows 11**, **Clean Solid**), dark & light themes, 5 fonts, 3 icon packs, custom accent colors, and a live-search Settings window (`Ctrl+F`).

<p align="center">
  <img src="docs/images/en/showcase-themes-capsule.png" alt="Tamado visual themes and taskbar capsule states" width="900" />
</p>

<p align="center">
  <img src="docs/images/en/showcase-settings.png" alt="Tamado Settings window with live search, notifications, and hotkeys" width="900" />
</p>

---

## Installation & Updates

1. **Standard Installer ([Tamado-1.3.1-win64-setup.exe](https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-setup.exe)):**
   - Installs without UAC into `%LOCALAPPDATA%\Tamado\`.
   - Adds a Start Menu shortcut, optional autostart, and clean uninstallation via Windows *Installed apps*.
2. **Portable Mode ([Tamado-1.3.1-win64-portable.zip](https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-portable.zip)):**
   - Extract the `Tamado` folder anywhere and run `Tamado.exe`.
   - All settings stay inside `.\data\` thanks to the bundled `tamado.portable` marker.

> **Windows SmartScreen note:** Because Tamado is a free open-source release without a paid commercial code-signing certificate, Windows may show *"Windows protected your PC"* on first run. Click **More info → Run anyway**, verify hashes in [SHA256SUMS.txt](https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt), or build directly from source below.

**Updates:** optional silent daily check under **Settings → General → Updates**. Downloads verify **SHA-256** automatically and install strictly on your click.

---

## Privacy

- **100% offline by default** — zero background telemetry, analytics SDKs, or tracking IDs.
- **No UAC** and **no kernel drivers**.
- **Strictly opt-in hardware compatibility reports:** optionally send anonymized hardware model IDs in one click from **Settings → Devices** (with full JSON inspection under *Show technical details*) or via an unchecked-by-default installer checkbox. Serial numbers, device names, MAC addresses, and IP addresses are never stored; see [PRIVACY.md](PRIVACY.md) for the exact allowlist schema and enterprise/compile-time disable controls.
- Update checks talk strictly to official GitHub HTTPS endpoints; exported settings and local crash logs never include personal data, usernames, tokens, or keys.

---

<details>
<summary><b>For Developers: Architecture & Building from Source</b></summary>

- **Stack:** pure **C++20 + Win32 + software Direct2D/DirectWrite** — no Electron, WebView2, WinUI 3, `SetParent` injection into `explorer.exe`, or kernel drivers (`WinRing0` / `PawnIO`).
- **UAC-free Windows APIs:** Core Audio (`IAudioSessionManager2`, `IPolicyConfig`), WinRT SMTC, Windows Media Foundation (`MFCreateSensorActivityMonitor`), `Windows.Devices.Radios`, BLE GATT Battery Service + Bluetooth Classic + Win32 RFCOMM (TWS) + Logitech HID++ 2.0, WDDM/NVML + AMD ADLX / Intel Level Zero (GPU), read-only IPC / ACPI (CPU temperature), and hidden-desktop `ConPTY`.
- **Architecture:** [docs/02-architecture.md](docs/02-architecture.md) · **Design System:** [DESIGN.md](DESIGN.md).

**Build requirements:** Windows 11 (x64), Visual Studio 2022 / 2026 (*Desktop development with C++*, MSVC + CMake + Ninja).

```powershell
# Release build and automated tests (runs on an isolated hidden desktop)
pwsh -NoProfile -File scripts/check.ps1

# Package release artifacts (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.3.1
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

Open-source under **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE) and the GPL-3.0 Section 7 additional permission for optional read-only monitor bridges ([LICENSE-EXCEPTION.txt](LICENSE-EXCEPTION.txt)). Bundled open-source fonts and icon subsets are listed in [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt). See [CHANGELOG.md](CHANGELOG.md) for release history.
