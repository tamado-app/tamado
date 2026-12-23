#pragma once

#include <string>
#include <vector>

#include "app/AppConfig.h"

namespace tamado {

std::string SerializeConfigJson(const UserConfig& cfg);
bool ParseConfigJson(const std::string& jsonUtf8, UserConfig& outCfg);

std::string ExportConfigJson(const UserConfig& cfg);
bool ImportConfigJson(const std::string& jsonUtf8, UserConfig& outCfg, bool preserveAutoStart = true);

std::wstring GetExecutableDir();
std::wstring ResolveDataDirForExe(const std::wstring& exeDir, const std::wstring& localAppData, bool& outPortable);
bool IsPortableMode();

std::wstring GetAppDataDir();
std::wstring GetConfigFilePath();
bool ConfigFileExists();

enum class ConfigLoadStatus {
    Missing,         // first run
    Ok,
    RestoredBackup,  // config.json was damaged, config.json.bak was used
    ResetDamaged,    // both were unusable: defaults
    Locked,          // the file exists but could not be opened: defaults for this run, nothing is written over it
};
struct ConfigLoadResult {
    UserConfig config;
    ConfigLoadStatus status = ConfigLoadStatus::Missing;
    std::wstring damagedCopy;  // file name of the kept damaged file ("config.bad-20261221-101500.json")
};
// A damaged file is renamed, never overwritten or deleted.
ConfigLoadResult LoadConfigFile(const std::wstring& path, int openAttempts = 10);
// Atomic; the previous version stays as "<path>.bak".
bool SaveConfigFile(const std::wstring& path, const UserConfig& cfg);

UserConfig LoadUserConfig();
// What to tell the user about the last LoadUserConfig(), once; empty when everything was fine.
std::wstring TakeConfigNotice();
// False also while the settings file of this run was locked at start (see ConfigLoadStatus::Locked).
bool SaveUserConfig(const UserConfig& cfg);

} // namespace tamado
