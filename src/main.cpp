#include <windows.h>
#include <objbase.h>

#include "app/AppCli.h"
#include "app/AppController.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const tamado::AppOptions cliCheck = tamado::ParseCommandLine(tamado::UserConfig{});
    if (cliCheck.uninstall) {
        const int rc = tamado::RunUninstall();
        CoUninitialize();
        return rc;
    }

    const bool isFirstRun = !tamado::ConfigFileExists();
    const tamado::UserConfig userCfg = tamado::LoadUserConfig();
    const tamado::AppOptions opts = tamado::ParseCommandLine(userCfg);
    int exitCode = 0;

    if (opts.probeTaskbar) {
        exitCode = tamado::RunTaskbarProbe();
    } else if (opts.probeSensors) {
        exitCode = tamado::RunSensorsProbe();
    } else if (opts.probeBatteries) {
        exitCode = tamado::RunBatteriesProbe(opts);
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
