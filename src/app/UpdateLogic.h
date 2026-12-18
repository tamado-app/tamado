#pragma once

#include <cstdint>
#include <string>

namespace tamado {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    std::string prerelease;
    bool valid = false;
};

struct ReleaseInfo {
    std::string tagName;
    std::string version;
    std::wstring title;
    std::wstring releaseNotes;
    std::wstring htmlUrl;
    std::wstring assetName;
    std::wstring assetDownloadUrl;
    uint64_t assetSizeBytes = 0;
    bool assetIsInstaller = false;
    std::wstring checksumsUrl;
};

SemVer ParseSemVer(const std::string& raw);
int CompareSemVer(const SemVer& a, const SemVer& b);
bool IsVersionNewer(const std::string& candidate, const std::string& current);

bool IsTrustedUpdateUrl(const std::wstring& url);
bool ParseGitHubReleaseJson(const std::string& jsonUtf8, bool portableMode, ReleaseInfo& outInfo);
bool FindSha256InSumsFile(const std::string& sumsText, const std::string& fileName, std::string& outHexLower);

bool ComputeBytesSha256Hex(const void* data, size_t size, std::string& outHexLower);
bool ComputeFileSha256Hex(const std::wstring& filePath, std::string& outHexLower);

} // namespace tamado
