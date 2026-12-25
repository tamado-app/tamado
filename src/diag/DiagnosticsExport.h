#pragma once

// Safe one-click diagnostics (no admin rights, no network): a folder and a .zip in the data folder
// with a human-readable summary.md (the user can read it before attaching it to a GitHub issue)
// and diagnostics.json. Personal data is never collected or is removed (see DiagSanitize.h).
//
// --listen-hid VID:PID: strictly passive listening of the vendor / gamepad collections of one device
// for 5..30 s. The collections are opened GENERIC_READ only: zero bytes are sent.

#include <cstdint>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/WirelessHidAdapter.h"
#include "sensors/SystemSensors.h"

namespace tamado::diag {

struct DiagAppState {
    bool fromRunningApp = false;  // live data of the running app (no extra device polls)
    bool hasBatteries = false;
    BatterySnapshot batteries;
    std::vector<wireless::WirelessJobStatus> wireless;
    bool hasSensors = false;
    SystemSensorsSnapshot sensors;
    bool batteriesEnabled = true;
    bool logitechHidppEnabled = true;
    bool wirelessHidEnabled = true;
    bool wirelessExperimentalEnabled = false;
    bool pauseInFullscreen = true;
    bool appleBleEnabled = true;
    bool twsRfcommEnabled = true;
    bool cpuTempExternalEnabled = true;
    bool cpuTempAcpiEnabled = true;
    int batteryPollSec = 180;
};

struct DiagExportResult {
    bool ok = false;
    std::wstring folder;
    std::wstring zipPath;
    std::wstring summaryPath;
    std::wstring error;
};

// Collects and writes the report. When state.hasBatteries is false, runs one battery probe itself.
DiagExportResult ExportDiagnostics(const DiagAppState& state);

struct ListenResult {
    bool ok = false;
    int collections = 0;
    int frames = 0;
    std::wstring path;
    std::wstring message;
};

// Strictly passive: GENERIC_READ only, no write, no feature request.
ListenResult ListenHid(uint16_t vid, uint16_t pid, int seconds, void (*progress)(const std::wstring&) = nullptr);

bool ParseVidPid(const std::wstring& text, uint16_t& vid, uint16_t& pid);

} // namespace tamado::diag
