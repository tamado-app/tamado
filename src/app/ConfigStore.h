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
UserConfig LoadUserConfig();
bool SaveUserConfig(const UserConfig& cfg);

} // namespace tamado
