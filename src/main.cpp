#include <windows.h>
#include <delayimp.h>
#include <objbase.h>

#include "app/AppCli.h"
#include "app/AppController.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/CrashHandler.h"
#include "app/I18n.h"
#include "app/SystemPaths.h"

namespace {

// Delay-loaded system DLLs (d2d1, dwrite, dxgi ...) come from System32 only, like the imported ones
// (/DEPENDENTLOADFLAG in CMakeLists.txt).
FARPROC WINAPI LoadDelayedFromSystem32(unsigned notify, PDelayLoadInfo info) {
    if (notify != dliNotePreLoadLibrary) return nullptr;
    return reinterpret_cast<FARPROC>(LoadLibraryExA(info->szDll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
}

// A previous version that was running during an update had to be moved aside.
void RemovePreviousExe() {
    const std::wstring dir = tamado::GetExecutableDir();
    if (!dir.empty()) DeleteFileW((dir + L"\\Tamado.exe.old").c_str());
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = LoadDelayedFromSystem32;

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const tamado::AppOptions cliCheck = tamado::ParseCommandLine(tamado::UserConfig{});
    if (cliCheck.uninstall) {
        const tamado::UserConfig savedCfg = tamado::LoadUserConfig();
        tamado::InitI18n(savedCfg.language, tamado::GetAppDataDir(), hInstance);
        const int rc = tamado::RunUninstall();
        CoUninitialize();
        return rc;
    }

    const bool isFirstRun = !tamado::ConfigFileExists();
    // Pre-initialize i18n with Windows UI language so any config-recovery notice is localized,
    // then immediately switch to the user's saved language preference.
    tamado::InitI18n("auto", tamado::GetAppDataDir(), hInstance);
    const tamado::UserConfig userCfg = tamado::LoadUserConfig();
    tamado::SetLanguage(userCfg.language);
    const tamado::AppOptions opts = tamado::ParseCommandLine(userCfg);
    tamado::InstallCrashHandler(
        tamado::GetAppDataDir(),
        tamado::IsPortableMode(),
        tamado::BuildCrashModuleFlags(opts));
    int exitCode = 0;

    if (opts.probeTaskbar) {
        exitCode = tamado::RunTaskbarProbe();
    } else if (opts.probeSensors) {
        exitCode = tamado::RunSensorsProbe();
    } else if (opts.probeBatteries) {
        exitCode = tamado::RunBatteriesProbe(opts);
    } else if (opts.exportDiag) {
        exitCode = tamado::RunExportDiagnostics(opts);
    } else if (!opts.listenHid.empty()) {
        exitCode = tamado::RunListenHid(opts);
    } else if (opts.probeCamera) {
        exitCode = tamado::RunCameraProbe();
    } else if (opts.probeRadios) {
        exitCode = tamado::RunRadiosProbe();
    } else if (opts.probeAi) {
        exitCode = tamado::RunAiProbe(opts);
    } else if (opts.testAudioSwitch) {
        exitCode = tamado::RunAudioSwitchProbe(opts);
    } else if (opts.benchmarkMemory) {
        exitCode = tamado::RunMemoryBenchmark(hInstance, opts);
    } else {
        HANDLE singleInstance = CreateMutexW(nullptr, FALSE, tamado::kSingleInstanceMutex);
        if (singleInstance && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(singleInstance);
            CoUninitialize();
            return 0;
        }
        RemovePreviousExe();
        tamado::AppController app;
        if (app.Init(hInstance, opts, isFirstRun)) {
            exitCode = app.RunMessageLoop();
            app.Shutdown();
        } else {
            exitCode = 1;
        }
        if (singleInstance) CloseHandle(singleInstance);
    }

    CoUninitialize();
    return exitCode;
}
