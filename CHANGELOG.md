# Changelog

All notable changes to **Tamado** are documented in this file.

## [1.3.1] — 2026-12-25

### CPU Temperature & Desktop Clarity
- **MSI Afterburner Support:** read-only CPU temperature bridge via `MAHMSharedMemory` (open → copy → close, no UAC or kernel drivers, automatic Fahrenheit conversion and inactive `FLT_MAX` filtering).
- **Live CPU Sensor Status in Settings (*General → CPU Temperature*):** shows the active temperature source and live reading (e.g., *Active: MSI Afterburner 52°C* or *Active: Board sensor 47°C*); when no sensor is detected on desktop PCs, displays a clear explanation with quiet links to **Core Temp** and **LibreHardwareMonitor**.

### Reliable Auto-Updates & Settings Polish
- **Smarter Update Checks:** checks every **6 hours** (instead of 24 h), records the last check timestamp only after a successful response, retries every **10 minutes** (up to 3 times, then hourly) if the PC starts offline, and preserves an already-discovered update if a silent check fails.
- **Cleaner Update UX:** removed technical `SHA-256` wording from the update notification toast, added a prominent sidebar update button above the version in Settings, added a **What's New** button linking to GitHub release notes, removed the permanent *"Saved automatically"* footer caption (status now appears only on actions/errors), and clarified *Save diagnostics to file* vs *Device support report* labels.

### Wireless Hardware Fixes
- **Beken 2.4 GHz Dongles (`modelId = 0x10`, e.g. Attack Shark X11):** fixed 1–10 coarse battery scale (`10 → 100%`) verified against live HID logs without affecting `0..100` models.
- **Motherboard RGB Filtering:** excluded built-in MSI Mystic Light controllers (`0db0:0076`) from wireless battery probes and compatibility reports.

## [1.3.0] — 2026-12-25

### Wireless Devices & Batteries
- **Logitech Bluetooth LE (`HID++`):** direct native Win32 HID++ battery and charging read-out over BLE (`0xFF43`), plus automatic BLE GATT handle reset after Modern Standby / sleep.
- **ZMK Split Keyboards:** separate left/right/central battery reporting via BLE Battery Service (`0x180F`) and `Characteristic User Description` (`0x2901`).
- **Non-Apple TWS Earbuds (L · R · Case):** short Win32 RFCOMM battery polling for Google Fast Pair, Samsung Galaxy Buds, OPPO / OnePlus / Realme, Sony, JBL, Anker Soundcore, and Huawei earbuds, with duplicate device merging and a 6-stage charging heuristic.
- **Safer USB HID Filtering:** 5-stage exclusion filter preventing UPS power supplies, laptop system batteries, and Windows virtual drivers (`HID VHF Driver` / `045e:0111`, `vJoy`, `ViGEm`, `RDP`) from being polled or listed as peripherals.

### CPU Temperature without UAC or Kernel Drivers
- **3-Level Honest Cascade:** passively reads running **Core Temp**, **LibreHardwareMonitor** (`:8085` HTTP), **HWiNFO64**, or **AIDA64** via read-only IPC/shared memory (covered by GPL-3.0 Section 7 [`LICENSE-EXCEPTION.txt`](LICENSE-EXCEPTION.txt)).
- **Cautious Laptop Board Sensor Fallback:** 4-stage liveness filter automatically rejects frozen BIOS stubs (e.g. `27.8°C`) and cleanly displays live board temperature (`47°C` on the CPU tile, *Board sensor 47°C* in hover tooltips and System Summary). Cleanly hidden on desktops without a verified source.

### Privacy-First Hardware Compatibility Reporting (Strictly Opt-In)
- **One-Click Report Modal in Settings:** filters out virtual Windows drivers, lists real connected peripherals with checkboxes, submits selected devices sequentially as separate independent 1-device anonymized requests (protected by SHA-256 Proof-of-Work), and keeps the full JSON payload + *Copy JSON* tucked under *Show technical details*.
- **Open-Source EU Collector (`collector/`):** hosted on Cloudflare Workers + EU D1 + SQLite Durable Objects (`https://tamado-hw-collector.tamado-app.workers.dev`), zero invocation logs, zero PII, plus Group Policy (`DisableHardwareReports`) and compile-time (`-DTAMADO_ENABLE_HW_REPORT=OFF`) kill switches. See [`PRIVACY.md`](PRIVACY.md).
- **Installer Opt-In:** unchecked-by-default checkbox in the interactive installer (strictly OFF in `--silent` / `winget` installs).

### UI, Notifications & Settings Polish
- **Toast Anchor & DPI Stability:** remembers the last valid capsule rect/DPI across transient hides and display wake-ups, handles `WM_DPICHANGED`/`WM_GETMINMAXINFO` cleanly without clipping buttons, and deduplicates notifications across Bluetooth reconnects.
- **Settings Window Ergonomics:** stays cleanly layered above the popup panel while open (without stealing global `TOPMOST` from other apps), opens side-by-side next to the panel without overlap, and remembers manual position/size with multi-monitor bounds validation.

## [1.2.0] — 2026-12-24
- Full **Russian & English** localization (instant switch without restart + custom JSON locale support via [`docs/TRANSLATING.md`](docs/TRANSLATING.md)).
- Quiet, opt-out notification system (low/critical battery, charged to 100%, AI quota alerts, updates, fullscreen quiet mode).
- Optional global hotkeys via Win32 `RegisterHotKey` (off by default, 0% idle CPU).
- Local crash handler (`CrashHandler`) with privacy-sanitized logs and matching `.pdb` archiving.
- Redesigned device cards with cleaner runtime forecasts and AirPods / Beats `L · R · Case` chips.

## [1.1.0] — 2026-12-20
- 2.4 GHz wireless dongle battery support (Wave 1 + Wave 2 beta brands), DualSense / DualShock / XInput gamepads, and AirPods / Beats BLE broadcasts.
- Settings live search (`Ctrl+F`), per-device rename/hide/priority, and privacy-safe diagnostic export.

## [1.0.0] — 2026-12-18
- Initial public release of **Tamado** for Windows 11 (x64): native C++20 / Win32 / software Direct2D taskbar capsule and glass control center, Core Audio & per-app mixer, SMTC mini-player, Focus (Pomodoro) & Keep Awake timers, PC sensors, optional AI quota tracking, and UAC-free installer (`TamadoSetup.exe`).
