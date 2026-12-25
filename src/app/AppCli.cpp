#include "app/AppCli.h"

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include "ai/AiQuotaLogic.h"
#include "ai/AiQuotaManager.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/I18n.h"
#include "app/InstallLogic.h"
#include "app/SystemPaths.h"
#include "app/MemoryStats.h"
#include "audio/CameraController.h"
#include "audio/PolicyConfigTest.h"
#include "audio/RadioController.h"
#include "battery/BatteryManager.h"
#include "battery/BatteryRegistry.h"
#include "diag/DiagnosticsExport.h"
#include "sensors/SensorFormat.h"
#include "sensors/SystemSensors.h"
#include "taskbar/TaskbarLayout.h"
#include "taskbar/TaskbarTracker.h"
#include "ui/CapsuleWindow.h"
#include "ui/PopupWindow.h"
#include "ui/SettingsWindow.h"

namespace tamado {

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"Tamado";

const wchar_t* RendererName(RendererMode mode) {
    switch (mode) {
    case RendererMode::GdiOnly:
        return L"gdi";
    case RendererMode::GdiCapsuleD2DPopup:
        return L"gdi-d2d";
    case RendererMode::FullD2D:
    default:
        return L"d2d-full";
    }
}

void PumpMessagesBrief() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

} // namespace

void PrintLineUtf8(const std::wstring& line) {
    std::wstring full = line + L"\r\n";
    int needed = WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return;
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), utf8.data(), needed, nullptr, nullptr);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut && hOut != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hOut, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
}

void EnsureConsoleForCli() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        SetConsoleOutputCP(CP_UTF8);
    }
}

bool IsAutoStartEnabled() {
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue,
                        RRF_RT_REG_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS;
}

bool SetAutoStart(bool enabled) {
    if (!enabled) {
        const auto s = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND;
    }
    std::wstring path(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (size == 0 || size >= path.size()) return false;
    path.resize(size);
    const auto command = L"\"" + path + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, command.c_str(),
                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool IsWindowsSettingsTarget(const std::wstring& target) {
    constexpr std::wstring_view scheme = L"ms-settings:";
    return target.starts_with(scheme) && target.size() > scheme.size() &&
        std::all_of(target.begin() + scheme.size(), target.end(), [](wchar_t c) {
            return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-';
        });
}

AppOptions ParseCommandLine(const UserConfig& userCfg) {
    AppOptions opts;
    static_cast<UserConfig&>(opts) = userCfg;
    opts.autoStart = IsAutoStartEnabled();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return opts;

    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        auto nextVal = [&]() -> std::wstring {
            if (i + 1 < argc) return argv[++i];
            return L"";
        };

        if (arg == L"--probe-taskbar") {
            opts.probeTaskbar = true;
        } else if (arg == L"--probe-sensors") {
            opts.probeSensors = true;
        } else if (arg == L"--probe-batteries") {
            opts.probeBatteries = true;
        } else if (arg == L"--probe-camera") {
            opts.probeCamera = true;
        } else if (arg == L"--probe-radios") {
            opts.probeRadios = true;
        } else if (arg == L"--no-logitech") {
            opts.logitechHidppEnabled = false;
        } else if (arg == L"--probe-ai") {
            opts.probeAi = true;
        } else if (arg == L"--probe-antigravity") {
            opts.probeAi = true;
            opts.probeAntigravity = true;
        } else if (arg == L"--all-ai") {
            opts.probeAiAll = true;
        } else if (arg == L"--no-ai") {
            opts.aiQuotasEnabled = false;
        } else if (arg == L"--benchmark-memory") {
            opts.benchmarkMemory = true;
        } else if (arg == L"--cycles") {
            opts.benchmarkCycles = std::max(1, _wtoi(nextVal().c_str()));
        } else if (arg == L"--keep-popup-resources") {
            opts.releasePopupResources = false;
        } else if (arg == L"--test-audio-switch") {
            opts.testAudioSwitch = true;
        } else if (arg == L"--switch-and-restore") {
            opts.switchAndRestore = true;
        } else if (arg == L"--renderer") {
            std::wstring v = nextVal();
            if (v == L"gdi") opts.renderer = RendererMode::GdiOnly;
            else if (v == L"gdi-d2d") opts.renderer = RendererMode::GdiCapsuleD2DPopup;
            else if (v == L"d2d-full") opts.renderer = RendererMode::FullD2D;
        } else if (arg == L"--placement") {
            std::wstring v = nextVal();
            if (v == L"right") opts.placement = PlacementMode::RightAdaptive;
            else if (v == L"left") opts.placement = PlacementMode::LeftCorner;
            else if (v == L"auto") opts.placement = PlacementMode::RightWithLeftFallback;
        } else if (arg == L"--style") {
            std::wstring v = nextVal();
            if (v == L"hybrid") opts.themeStyle = ThemeStyle::Win11Hybrid;
            else if (v == L"glass") opts.themeStyle = ThemeStyle::LiquidGlassLite;
            else if (v == L"solid") opts.themeStyle = ThemeStyle::CleanSolid;
        } else if (arg == L"--uninstall") {
            opts.uninstall = true;
        } else if (arg == L"--export-diag") {
            opts.exportDiag = true;
        } else if (arg == L"--listen-hid") {
            opts.listenHid = nextVal();
            if (opts.listenHid.empty()) opts.listenHid = L"?";
        } else if (arg == L"--seconds") {
            opts.listenSeconds = std::clamp(_wtoi(nextVal().c_str()), 5, 30);
        }
    }

    LocalFree(argv);
    return opts;
}

int RunTaskbarProbe() {
    EnsureConsoleForCli();
    TaskbarTracker tracker;
    tracker.Initialize(nullptr, nullptr);
    PrintLineUtf8(tracker.DescribeDiagnostics());
    tracker.Shutdown();
    return 0;
}

int RunSensorsProbe() {
    EnsureConsoleForCli();
    SystemSensorsMonitor mon;
    mon.Initialize();
    mon.SampleFull(true);  // baselines for the delta-based sensors (network, disk, top CPU)
    Sleep(1000);
    const SystemSensorsSnapshot s = mon.SampleFull(true);
    std::wstring vendorSource;
    const int vendorTemp = mon.ProbeVendorGpuTemp(vendorSource);  // the AMD ADLX / Intel Level Zero fallback itself
    const CpuTempProbeDiagnostics cpuProbe = mon.ProbeCpuTemp(true, true);
    mon.Shutdown();

    std::wostringstream oss;
    oss << L"[Sensors] cpu=" << s.cpuPercent << L"%"
        << L", cpuTemp=" << FormatTempC(s.cpuTempC);
    if (s.cpuTempSource != CpuTempSource::None) {
        oss << L" (" << FormatCpuTempSourceKey(s.cpuTempSource) << L")";
    }
    oss << L", ram=" << s.ramPercent << L"% (" << FormatRamSummary(s.ramUsedGb, s.ramTotalGb) << L")"
        << L", gpu=" << s.gpuPercent << L"%"
        << L", gpuTemp=" << FormatTempC(s.gpuTempC)
        << L", vram=" << s.vramPercent << L"%"
        << L", disk=" << s.diskPercent << L"%"
        << L", netDown=" << FormatNetworkSpeed(s.netDownBytesPerSec)
        << L", netUp=" << FormatNetworkSpeed(s.netUpBytesPerSec);
    PrintLineUtf8(oss.str());
    PrintLineUtf8(L"[Sensors] gpuName=" + (s.gpuName.empty() ? std::wstring(L"—") : s.gpuName));
    PrintLineUtf8(L"[Sensors] gpuTempVendor=" +
                  (vendorTemp > 0 ? vendorSource + L" " + FormatTempC(vendorTemp) : std::wstring(L"—")));
    {
        std::wostringstream cpuDiag;
        cpuDiag << L"[Sensors] cpuTempBridges: coreTemp=" << FormatTempC(cpuProbe.coreTempC)
                << L", lhm=" << FormatTempC(cpuProbe.lhmTempC)
                << L", afterburner=" << FormatTempC(cpuProbe.afterburnerTempC)
                << L", hwinfo=" << FormatTempC(cpuProbe.hwInfoTempC)
                << L", aida64=" << FormatTempC(cpuProbe.aida64TempC)
                << L", acpiRawZones=" << cpuProbe.rawAcpiZones.size();
        for (const auto& z : cpuProbe.rawAcpiZones) {
            cpuDiag << L" [" << z.name << L"=" << std::fixed << std::setprecision(2) << z.tempC
                    << (AcpiThermalFilter::IsKnownBiosStub(z.tempC, z.highPrecision) ? L"C stub]" : L"C]");
        }
        PrintLineUtf8(cpuDiag.str());
    }
    std::wostringstream top;
    top << L"[Sensors] topCpu:";
    for (const auto& p : s.topCpu) top << L" " << p.name << L"=" << (p.cpuPercent > 0 ? std::to_wstring(p.cpuPercent) : L"<1") << L"%";
    top << L" | topRam:";
    for (const auto& p : s.topRam) top << L" " << p.name << L"=" << static_cast<int>(p.ramMb + 0.5) << L"MB";
    PrintLineUtf8(top.str());
    return 0;
}

int RunBatteriesProbe(const AppOptions& opts) {
    EnsureConsoleForCli();
    BatteryModuleConfig cfg;
    cfg.enabled = true;
    cfg.enableLogitechHidpp = opts.logitechHidppEnabled;
    cfg.enableWirelessHid = opts.wirelessHidEnabled;
    cfg.enableWirelessExperimental = opts.wirelessExperimentalEnabled;
    cfg.enableAppleBle = opts.appleBleEnabled;
    cfg.enableTwsRfcomm = opts.twsRfcommEnabled;
    cfg.lowThresholdPercent = opts.batteryLowThreshold;
    const std::wstring dataDir = GetAppDataDir();
    if (!dataDir.empty()) cfg.profilesPath = dataDir + L"\\device_profiles.json";

    std::vector<wireless::WirelessJobStatus> wirelessStatus;
    const BatterySnapshot snap = BatteryManager::ProbeOnce(cfg, &wirelessStatus);
    for (const auto& s : wirelessStatus) {
        PrintLineUtf8(L"[Wireless] " + s.vidPid + L" | " + (s.product.empty() ? std::wstring(L"-") : s.product) +
                      L" | " + wireless::FamilyLabel(s.family) + L" | " + s.result);
    }
    if (snap.devices.empty()) {
        PrintLineUtf8(L"[Batteries] No connected wireless devices found.");
        return 0;
    }

    std::wostringstream oss;
    oss << L"[Batteries] Devices found: " << snap.devices.size();
    auto catName = [](DeviceCategory c) -> const wchar_t* {
        switch (c) {
        case DeviceCategory::Mouse: return L"Mouse";
        case DeviceCategory::Keyboard: return L"Keyboard";
        case DeviceCategory::Headset: return L"Headset";
        case DeviceCategory::Controller: return L"Controller";
        case DeviceCategory::Other:
        default: return L"Other";
        }
    };
    for (const auto& d : snap.devices) {
        oss << L"\n  - " << d.shortName
            << L" | cat=" << catName(d.category)
            << L" | source=" << FormatBatterySource(d.source)
            << L" | connected=" << (d.isConnected ? L"yes" : L"no")
            << L" | percent=" << (d.percent >= 0 ? (std::to_wstring(d.percent) + L"%") : L"n/a")
            << L" | charging=" << (d.isCharging ? L"yes" : L"no")
            << L" | containerId=" << (d.containerId.empty() ? L"-" : d.containerId);
    }
    PrintLineUtf8(oss.str());
    return 0;
}

int RunExportDiagnostics(const AppOptions& opts) {
    EnsureConsoleForCli();
    PrintLineUtf8(L"[Diag] Collecting diagnostics (no personal data)...");
    diag::DiagAppState state;
    state.batteriesEnabled = opts.batteriesEnabled;
    state.logitechHidppEnabled = opts.logitechHidppEnabled;
    state.wirelessHidEnabled = opts.wirelessHidEnabled;
    state.wirelessExperimentalEnabled = opts.wirelessExperimentalEnabled;
    state.pauseInFullscreen = opts.batteryPauseInFullscreen;
    state.appleBleEnabled = opts.appleBleEnabled;
    state.twsRfcommEnabled = opts.twsRfcommEnabled;
    state.cpuTempExternalEnabled = opts.cpuTempExternalEnabled;
    state.cpuTempAcpiEnabled = opts.cpuTempAcpiEnabled;
    state.batteryPollSec = BatteryPollIntervalSec(opts.batteryPollPreset);
    const diag::DiagExportResult r = diag::ExportDiagnostics(state);
    if (!r.ok) {
        PrintLineUtf8(L"[Diag] Error: " + r.error);
        return 1;
    }
    PrintLineUtf8(L"[Diag] Report: " + r.summaryPath);
    PrintLineUtf8(L"[Diag] GitHub archive: " + r.zipPath);
    return 0;
}

int RunListenHid(const AppOptions& opts) {
    EnsureConsoleForCli();
    uint16_t vid = 0, pid = 0;
    if (!diag::ParseVidPid(opts.listenHid, vid, pid)) {
        PrintLineUtf8(L"[Listen] Specify a device: Tamado.exe --listen-hid VID:PID [--seconds 5..30], e.g. 1D57:FA60");
        return 2;
    }
    PrintLineUtf8(L"[Listen] Passive probe " + wireless::FormatVidPid(vid, pid) + L": zero bytes sent to the device.");
    PrintLineUtf8(L"[Listen] Do not type on the keyboard during the probe. Move the mouse or power-cycle the device.");
    const diag::ListenResult r = diag::ListenHid(vid, pid, opts.listenSeconds,
                                                 [](const std::wstring& line) { PrintLineUtf8(L"[Listen] " + line); });
    if (!r.ok) {
        PrintLineUtf8(L"[Listen] " + r.message);
        return 1;
    }
    PrintLineUtf8(L"[Listen] Collections: " + std::to_wstring(r.collections) + L", frames: " + std::to_wstring(r.frames));
    PrintLineUtf8(L"[Listen] File: " + r.path);
    return 0;
}

int RunCameraProbe() {
    EnsureConsoleForCli();
    CameraController cam;
    cam.Initialize(nullptr);
    // Give Windows Media Foundation sensor monitor a brief moment to deliver its initial live report.
    Sleep(250);
    const CameraProbeDiagnostics d = cam.ProbeDiagnostics();
    cam.Shutdown();

    std::wostringstream oss;
    oss << L"[Camera] hasCamera=" << (d.snapshot.hasCamera ? L"yes" : L"no")
        << L", accessAllowed=" << (d.snapshot.accessAllowed ? L"yes" : L"no")
        << L", inUse=" << (d.snapshot.inUse ? L"yes" : L"no")
        << L", activeApp=" << (d.snapshot.activeApp.empty() ? L"-" : d.snapshot.activeApp)
        << L", method=" << d.method
        << L" (mfLoaded=" << (d.mfLoaded ? L"yes" : L"no")
        << L", mfStarted=" << (d.mfMonitorStarted ? L"yes" : L"no")
        << L", mfReports=" << d.mfReportCount << L")";
    if (!d.cameras.empty()) {
        oss << L"\n  Cameras (" << d.cameras.size() << L"):";
        for (const auto& name : d.cameras) {
            oss << L"\n    - " << name;
        }
    }
    PrintLineUtf8(oss.str());
    return 0;
}

int RunRadiosProbe() {
    EnsureConsoleForCli();
    const RadioProbeResult r = RadioController::ProbeOnce();
    std::wostringstream oss;
    oss << L"[Radios] access=" << r.accessStatus
        << L", hasBluetooth=" << (r.snapshot.hasBluetooth ? L"yes" : L"no")
        << L" (" << (r.snapshot.bluetoothOn ? L"On" : L"Off") << L")"
        << L", hasWifi=" << (r.snapshot.hasWifi ? L"yes" : L"no")
        << L" (" << (r.snapshot.wifiOn ? L"On" : L"Off") << L")";
    for (const auto& item : r.radios) {
        oss << L"\n  - " << item.name << L" | kind=" << item.kind << L" | state=" << item.state;
    }
    PrintLineUtf8(oss.str());
    return 0;
}

int RunAiProbe(const AppOptions& opts) {
    EnsureConsoleForCli();
    AiQuotaModuleConfig cfg;
    cfg.enabled = true;
    cfg.pollMinutes = opts.aiQuotasPollMinutes;
    cfg.providers = opts.probeAntigravity ? DefaultAiProviders() : opts.aiProviders;
    if (opts.probeAntigravity) {
        std::erase_if(cfg.providers, [](const auto& p) { return p.id != "antigravity"; });
        cfg.providers.front().enabled = true;
    }

    const AiQuotaSnapshot snap = AiQuotaManager::ProbeOnce(cfg, opts.probeAiAll && !opts.probeAntigravity);
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));

    std::wostringstream oss;
    oss << L"[AiQuota] Providers: " << snap.providers.size();
    for (const auto& p : snap.providers) {
        oss << L"\n  - " << (p.label.empty() ? Utf8ToWide(p.providerId) : p.label)
            << L" | status=" << FormatQuotaStatus(p.status);
        if (!p.plan.empty()) oss << L" | plan=" << p.plan;
        if (!p.sourceLabel.empty()) oss << L" | source=" << p.sourceLabel;
        if (p.confidence == AiQuotaConfidence::Estimated) oss << L" | estimated";
        if (!p.statusMessage.empty()) oss << L" | msg=" << p.statusMessage;
        for (const auto& w : p.windows) {
            oss << L"\n      * " << w.label << L": ";
            if (w.RemainingPercent() >= 0) {
                oss << w.RemainingPercent() << L"% remaining";
                const std::wstring cd = FormatResetCountdown(w.resetAtUnixSec, nowSec);
                if (!cd.empty()) oss << L" (resets in " << cd << L")";
            } else {
                oss << w.valueText;
            }
        }
    }
    PrintLineUtf8(oss.str());
    return 0;
}

int RunAudioSwitchProbe(const AppOptions& opts) {
    EnsureConsoleForCli();
    const PolicyConfigProbeResult res = RunPolicyConfigProbe(opts.switchAndRestore);
    PrintLineUtf8(L"[PolicyConfig] " + res.message);
    return res.success ? 0 : 1;
}

int RunMemoryBenchmark(HINSTANCE hInstance, const AppOptions& opts) {
    EnsureConsoleForCli();

    CapsuleWindow capsule;
    PopupWindow popup;
    capsule.Create(hInstance, opts.renderer, opts.themeStyle, nullptr, nullptr);
    popup.Create(hInstance, opts.renderer, opts.themeStyle, opts.releasePopupResources);
    capsule.ApplySettings(opts);
    popup.ApplySettings(opts);
    popup.SetCapsuleHwnd(capsule.Hwnd());

    CapsuleLayoutResult layout;
    layout.visible = true;
    layout.density = CapsuleDensity::Full;
    layout.rectPx = RectI{1200, 1036, 1430, 1076};
    const RectI monitor{0, 0, 1920, 1080};

    capsule.ApplyLayout(layout, 96);
    PumpMessagesBrief();

    const ProcessMemorySnapshot idleSnap = QueryProcessMemory();

    popup.ShowAt(layout.rectPx, monitor, 96, false);
    PumpMessagesBrief();
    const ProcessMemorySnapshot firstOpenSnap = QueryProcessMemory();
    popup.Hide();
    PumpMessagesBrief();

    for (int i = 0; i < opts.benchmarkCycles; ++i) {
        popup.ShowAt(layout.rectPx, monitor, 96, false);
        PumpMessagesBrief();
        popup.Hide();
        PumpMessagesBrief();
    }

    const ProcessMemorySnapshot afterCyclesClosed = QueryProcessMemory();

    popup.ShowAt(layout.rectPx, monitor, 96, false);
    PumpMessagesBrief();
    const ProcessMemorySnapshot afterCyclesOpen = QueryProcessMemory();

    SettingsWindow settings;
    BatterySnapshot sampleBatteries;
    BatteryDeviceView headset;
    headset.id = L"benchmark-headset";
    headset.name = L"Wireless Headset";
    sampleBatteries.devices.push_back(std::move(headset));
    const auto showSettings = [&]() {
        return settings.Show(hInstance, popup.Hwnd(), opts, sampleBatteries, {}, false, {}, &capsule);
    };
    if (!showSettings()) {
        PrintLineUtf8(L"[Benchmark] Could not create the settings window.");
        return 1;
    }
    PumpMessagesBrief();
    const auto firstSettingsOpen = QueryProcessMemory();
    const auto gdiWithSettings = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const auto userWithSettings = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    settings.Close();
    PumpMessagesBrief();
    const auto firstSettingsClosed = QueryProcessMemory();
    const auto closedGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const auto closedUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);

    for (int i = 0; i < opts.benchmarkCycles; ++i) {
        if (!showSettings()) return 1;
        PumpMessagesBrief();
        settings.Close();
        PumpMessagesBrief();
        if (settings.Hwnd()) return 1;
    }
    const auto finalSettingsClosed = QueryProcessMemory();
    const auto finalGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const auto finalUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    const bool resourcesReleased = finalGdi <= closedGdi && finalUser <= closedUser &&
                                   finalGdi < gdiWithSettings && finalUser < userWithSettings;

    popup.Destroy();
    capsule.Destroy();

    std::wostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << L"[Benchmark] renderer=" << RendererName(opts.renderer)
        << L", cycles=" << opts.benchmarkCycles
        << L", releasePopupResources=" << (opts.releasePopupResources ? L"true" : L"false")
        << L", capsuleD2D=" << capsule.D2DDriverType()
        << L", popupD2D=" << popup.D2DDriverType()
        << L"\n  Idle (capsule only): WS=" << idleSnap.workingSetMb << L" MiB, Private=" << idleSnap.privateBytesMb << L" MiB"
        << L", PrivateWS=" << idleSnap.privateWorkingSetMb << L" MiB"
        << L"\n  First Open:          WS=" << firstOpenSnap.workingSetMb << L" MiB, Private=" << firstOpenSnap.privateBytesMb << L" MiB"
        << L"\n  After " << opts.benchmarkCycles << L"x (open):  WS=" << afterCyclesOpen.workingSetMb << L" MiB, Private=" << afterCyclesOpen.privateBytesMb << L" MiB"
        << L", PrivateWS=" << afterCyclesOpen.privateWorkingSetMb << L" MiB"
        << L"\n  After " << opts.benchmarkCycles << L"x (closed):WS=" << afterCyclesClosed.workingSetMb << L" MiB, Private=" << afterCyclesClosed.privateBytesMb << L" MiB"
        << L", PeakWS=" << afterCyclesOpen.peakWorkingSetMb << L" MiB"
        << L"\n  Settings + popup:    WS=" << firstSettingsOpen.workingSetMb << L" MiB"
        << L", Private=" << firstSettingsOpen.privateBytesMb << L" MiB"
        << L"\n  Settings closed:     Private " << firstSettingsClosed.privateBytesMb
        << L" -> " << finalSettingsClosed.privateBytesMb << L" MiB"
        << L", GDI " << gdiWithSettings << L" -> " << closedGdi << L" -> " << finalGdi
        << L", USER " << userWithSettings << L" -> " << closedUser << L" -> " << finalUser;
    PrintLineUtf8(oss.str());
    const bool withinBudget = idleSnap.workingSetMb <= 45.0 &&
        firstOpenSnap.workingSetMb <= 80.0 && finalSettingsClosed.peakWorkingSetMb <= 80.0;
    return withinBudget && resourcesReleased ? 0 : 1;
}

int RunUninstall() {
    const INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    BOOL deleteUserData = FALSE;
    int pressedButton = IDCANCEL;
    const std::wstring unTitle = Tr("uninstall.title");
    const std::wstring unInstr = Tr("uninstall.instruction");
    const std::wstring unContent = Tr("uninstall.content");
    const std::wstring unDelData = Tr("uninstall.delete_data");
    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof(tdc);
    tdc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
    tdc.pszWindowTitle = unTitle.c_str();
    tdc.pszMainInstruction = unInstr.c_str();
    tdc.pszContent = unContent.c_str();
    tdc.pszVerificationText = unDelData.c_str();
    tdc.nDefaultButton = IDNO;
    if (FAILED(TaskDialogIndirect(&tdc, &pressedButton, nullptr, &deleteUserData)) || pressedButton != IDYES) {
        return 0;
    }

    // The process, not its window: the window goes first and the exe stays locked until the exit.
    {
        const TamadoProcess running = TamadoProcess::FromControllerWindow();
        if (running) {
            running.RequestClose();
            running.WaitOrTerminate(10000);
        }
    }

    SetAutoStart(false);
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegKey);

    PWSTR programsDir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programsDir)) && programsDir) {
        const std::wstring lnk = std::wstring(programsDir) + L"\\Tamado.lnk";
        DeleteFileW(lnk.c_str());
        CoTaskMemFree(programsDir);
    }

    // Before the clean-up: this very exe stays locked for as long as the message is open.
    MessageBoxW(nullptr, Tr("uninstall.done").c_str(), L"Tamado", MB_OK | MB_ICONINFORMATION);

    std::wstring exePath(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (len > 0 && len < exePath.size()) {
        exePath.resize(len);
        std::wstring cmd = BuildUninstallCleanupCommand(exePath, GetExecutableDir(), GetAppDataDir(), deleteUserData != FALSE);
        const std::wstring cmdExe = SystemToolPath(L"cmd.exe");
        const std::wstring workDir = SystemDirectory();  // not the folder that is about to be removed
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(cmdExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW, nullptr, workDir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

} // namespace tamado
