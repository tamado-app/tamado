#pragma once

#include <string>
#include <windows.h>

#include "app/AppConfig.h"

namespace tamado {

void EnsureConsoleForCli();
void PrintLineUtf8(const std::wstring& line);

bool IsAutoStartEnabled();
bool SetAutoStart(bool enabled);
bool IsWindowsSettingsTarget(const std::wstring& target);

AppOptions ParseCommandLine(const UserConfig& userCfg);

int RunTaskbarProbe();
int RunSensorsProbe();
int RunBatteriesProbe(const AppOptions& opts);
int RunExportDiagnostics(const AppOptions& opts);
int RunListenHid(const AppOptions& opts);
int RunCameraProbe();
int RunRadiosProbe();
int RunAiProbe(const AppOptions& opts);
int RunAudioSwitchProbe(const AppOptions& opts);
int RunMemoryBenchmark(HINSTANCE hInstance, const AppOptions& opts);
int RunUninstall();

} // namespace tamado
