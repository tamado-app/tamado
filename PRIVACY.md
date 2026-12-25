# Tamado — Privacy & Hardware Compatibility Data Policy

Last updated: 2026-12-25.

## 1. TL;DR
- **Tamado works 100% offline by default.** It has zero background telemetry, zero analytics SDKs, zero tracking identifiers, and sends zero requests during installation (`--silent` / `winget`) or normal operation.
- **No personal data ever leaves your PC.** Hardware compatibility reporting is strictly opt-in:
  - **One-click manual report** in *Settings → Devices / General*: lists eligible real peripherals (filtering out Windows virtual drivers), submits each selected device as a separate independent 1-device anonymized request, and lets you inspect or copy the exact formatted JSON under *Show technical details*.
  - **Optional unchecked checkbox in the interactive installer** (*"Help add support for new devices"* — unchecked by default, always OFF in `--silent` / `winget` installs): only if you explicitly tick it (or enable the switch in Settings), Tamado may send at most one anonymized report per newly discovered unsupported device model, saving an audit copy to your local data folder (`hw_report_last_sent.json`).
- If you do not opt in and do not click **Send anonymously**, Tamado makes **zero** hardware-report network calls and creates **zero** report cache files on disk.

## 2. Data Controller & Contact
- **Maintainer:** Tamado project maintainers (`tamado-app/tamado`, GNU GPL v3.0)
- **Privacy inquiries & security reports:** open an issue or private Security Advisory at `https://github.com/tamado-app/tamado/issues` / `https://github.com/tamado-app/tamado/security/advisories`.

## 3. Exact Fields & JSON Schema
Every hardware compatibility report is strictly validated on both the client (`src/diag/HwReport.cpp`) and the open-source collector (`collector/report.schema.json`, `additionalProperties: false`). Any PR that changes the schema must update this table in the same commit.

| Field | Example | Engineering purpose |
| --- | --- | --- |
| `schema_version` | `1` | Schema versioning |
| `app_version` | `"1.3.0"` | Identify which Tamado release generated the report |
| `os.family` | `"windows"` | Operating system family |
| `os.branch` | `"11-24H2"` | Coarse OS release branch (never exact UBR build or locale) |
| `os.arch` | `"x64"` | CPU architecture (`x64`, `arm64`, `x86`) |
| `gpu.pci_vendor` / `gpu.pci_device` | `"10de"` / `"28e0"` | Coarse GPU PCI ID (for sensor/temperature compatibility) |
| `device.transport` | `"usb"` | Bus type (`usb`, `bt_classic`, `ble`) |
| `device.vid` / `device.pid` | `"046d"` / `"c52b"` | 16-bit USB/BT vendor and product IDs (model identification) |
| `device.bcd_device_major` | `"12"` | Major hardware revision byte (empty if unavailable) |
| `device.interface_num` | `2` | USB HID interface index (`-1` for single-interface devices) |
| `device.hid_usage_page` / `device.hid_usage` | `"0xff00"` / `"0x0001"` | Static HID collection usage page & usage |
| `device.hid_report_descriptor_hex` | `"01ff000001..."` | Deterministic static HID capability summary (report lengths, Report IDs, battery usages — **zero** live input/output reports) |
| `device.bt_service_uuids` | `["0x180f"]` | Sorted list of standard/service Bluetooth UUIDs (max 32) |

### Example JSON (identical to the in-app preview)
```json
{
  "schema_version": 1,
  "app_version": "1.3.0",
  "os": {
    "family": "windows",
    "branch": "11-24H2",
    "arch": "x64"
  },
  "gpu": {
    "pci_vendor": "10de",
    "pci_device": "28e0"
  },
  "device": {
    "transport": "usb",
    "vid": "046d",
    "pid": "c52b",
    "bcd_device_major": "12",
    "interface_num": 2,
    "hid_usage_page": "0xff00",
    "hid_usage": "0x0001",
    "hid_report_descriptor_hex": "01ff000001001400140000011101110000",
    "bt_service_uuids": []
  }
}
```

## 4. What Tamado NEVER Collects
- USB, SMBIOS, motherboard, monitor (EDID), or disk **serial numbers**
- Raw Windows PnP **`Device Instance Path`** strings
- Bluetooth **MAC addresses (`BD_ADDR`)**
- User-editable **`FriendlyName`** strings (e.g. `"Alex's AirPods"`)
- **`MachineGuid`**, Container GUIDs, permanent user IDs, or install UUIDs
- File paths, Windows usernames, computer names, installed app lists, or window titles
- System locale, timezone, or exact submission timestamps
- Live HID Input/Output/Feature packets or keystrokes
- Full inventories of all peripherals attached to a PC (reports strictly cover **one** selected device)

## 5. Infrastructure & Subprocessor Disclosure
When you explicitly send a report, Tamado connects over HTTPS to the open-source collector (`collector/` in this repository) at `https://tamado-hw-collector.tamado-app.workers.dev`, hosted on **Cloudflare, Inc.** (Cloudflare Workers + Cloudflare D1 + SQLite Durable Objects):
- **Database location:** Cloudflare D1 is pinned to the **European Union (`--jurisdiction=eu`)**.
- **No invocation logs:** `collector/wrangler.jsonc` explicitly sets `"invocation_logs": false` so request headers and IP addresses are not written to platform logs.
- **Transient IP handling:** HTTPS traffic routes through the nearest Cloudflare edge node. The `CF-Connecting-IP` header is processed **strictly in volatile RAM** for DDoS protection and hourly rate limiting via an ephemeral salted key `HMAC-SHA256(ROTATING_PEPPER, IP + ":" + hour_bucket)` (legitimate interest in network security, GDPR Art. 6(1)(f) / Recital 49). Raw IP addresses are never written to D1, Durable Objects, or logs.
- **Anti-spam without CAPTCHA:** reports use a stateless invisible SHA-256 Proof-of-Work challenge (`GET /v1/challenge`) and strict schema validation — no third-party CAPTCHA scripts or cookies.

## 6. Retention & Anonymity
- Deduplicated device compatibility rows are stored in D1 with coarse **ISO week** granularity only (`first_seen_week` / `last_seen_week`, e.g. `2026-W52`), never exact timestamps.
- Because reports contain **no** user ID, device serial, IP address, or installation UUID, it is technically impossible to locate or delete a specific historical submission after it has been merged into the aggregate database — which directly guarantees its anonymity.
- Locally, if you send a report, Tamado stores a hash cache (`hw_report_cache.json`) to avoid duplicate uploads and an exact audit copy (`hw_report_last_sent.json`) strictly inside its data directory (`%LOCALAPPDATA%\Tamado\` or `.\data\` in portable mode).

## 7. Verification & Full Disable Controls
- **Inspect the code:** client implementation in [`src/diag/HwReport.cpp`](src/diag/HwReport.cpp) and [`src/diag/HwReportClient.cpp`](src/diag/HwReportClient.cpp); server implementation in [`collector/src/index.ts`](collector/src/index.ts).
- **Enterprise / Administrator kill switch (Group Policy):** create DWORD `1` at:
  - `HKLM\Software\Policies\Tamado\DisableHardwareReports = 1` (or `HKCU\Software\Policies\Tamado\DisableHardwareReports = 1`).
  When set, both the Settings UI controls and the installer opt-in checkbox are hidden and all hardware reporting is disabled.
- **Compile-time disable flag:** build Tamado without any hardware-report code at all:
  ```bash
  cmake -B build/release -DTAMADO_ENABLE_HW_REPORT=OFF
  ```
