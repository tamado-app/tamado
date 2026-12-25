#include "app/UpdateLogic.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <vector>
#include <windows.h>
#include <bcrypt.h>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"

namespace tamado {

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::wstring ToLowerAsciiW(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return s;
}

std::string TrimAscii(std::string s) {
    auto isSpace = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool ParseNonNegInt(const std::string& s, int& out) {
    if (s.empty() || s.size() > 9) return false;
    int value = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    out = value;
    return true;
}

std::wstring SummarizeReleaseNotes(const std::string& bodyUtf8) {
    std::wstring text = Utf8ToWide(bodyUtf8);
    // Normalize CRLF -> LF and keep concise plain summary for Settings UI.
    std::wstring out;
    out.reserve(std::min<size_t>(text.size(), 420));
    int lines = 0;
    for (size_t i = 0; i < text.size() && out.size() < 360 && lines < 5; ++i) {
        const wchar_t c = text[i];
        if (c == L'\r') continue;
        if (c == L'\n') {
            if (!out.empty() && out.back() != L'\n') {
                out.push_back(L'\n');
                ++lines;
            }
            continue;
        }
        out.push_back(c);
    }
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    return out;
}

std::string BytesToHexLower(const uint8_t* bytes, size_t count) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(count * 2);
    for (size_t i = 0; i < count; ++i) {
        out.push_back(kHex[(bytes[i] >> 4) & 0x0Fu]);
        out.push_back(kHex[bytes[i] & 0x0Fu]);
    }
    return out;
}

} // namespace

SemVer ParseSemVer(const std::string& raw) {
    SemVer v;
    std::string s = TrimAscii(raw);
    if (s.empty()) return v;
    if (s.front() == 'v' || s.front() == 'V') {
        s.erase(s.begin());
    }
    const size_t plusPos = s.find('+');
    if (plusPos != std::string::npos) {
        s.resize(plusPos);
    }
    const size_t dashPos = s.find('-');
    if (dashPos != std::string::npos) {
        v.prerelease = s.substr(dashPos + 1);
        s.resize(dashPos);
    }

    const size_t dot1 = s.find('.');
    if (dot1 == std::string::npos) return v;
    const size_t dot2 = s.find('.', dot1 + 1);
    const std::string majorStr = s.substr(0, dot1);
    const std::string minorStr = (dot2 == std::string::npos) ? s.substr(dot1 + 1) : s.substr(dot1 + 1, dot2 - dot1 - 1);
    const std::string patchStr = (dot2 == std::string::npos) ? "0" : s.substr(dot2 + 1);
    if (patchStr.find('.') != std::string::npos) return v;

    if (!ParseNonNegInt(majorStr, v.major) ||
        !ParseNonNegInt(minorStr, v.minor) ||
        !ParseNonNegInt(patchStr, v.patch)) {
        return {};
    }
    v.valid = true;
    return v;
}

int CompareSemVer(const SemVer& a, const SemVer& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    if (a.prerelease.empty() != b.prerelease.empty()) {
        return a.prerelease.empty() ? 1 : -1;
    }
    if (a.prerelease != b.prerelease) {
        return a.prerelease < b.prerelease ? -1 : 1;
    }
    return 0;
}

bool IsVersionNewer(const std::string& candidate, const std::string& current) {
    const SemVer c = ParseSemVer(candidate);
    const SemVer cur = ParseSemVer(current);
    if (!c.valid || !cur.valid) return false;
    return CompareSemVer(c, cur) > 0;
}

bool ShouldRunAutoUpdateCheck(bool enabled, int64_t lastSuccessUnix, int64_t nowUnix) {
    if (!enabled) return false;
    if (lastSuccessUnix > 0 && nowUnix >= lastSuccessUnix &&
        (nowUnix - lastSuccessUnix) < kAutoUpdateIntervalSec) {
        return false;
    }
    return true;
}

uint32_t NextAutoUpdateTimerDelayMs(bool lastAutoFailed, int consecutiveFailures) {
    if (!lastAutoFailed) return kAutoUpdatePollTimerMs;
    if (consecutiveFailures <= kAutoUpdateFastRetryLimit) return kAutoUpdateRetryTimerMs;
    return kAutoUpdateBackoffTimerMs;
}

bool IsTrustedUpdateUrl(const std::wstring& url) {
    constexpr std::wstring_view kHttps = L"https://";
    if (url.size() <= kHttps.size()) return false;
    const std::wstring lower = ToLowerAsciiW(url);
    if (!lower.starts_with(kHttps)) return false;

    const size_t hostStart = kHttps.size();
    size_t hostEnd = lower.find_first_of(L"/?#", hostStart);
    if (hostEnd == std::wstring::npos) hostEnd = lower.size();
    std::wstring authority = lower.substr(hostStart, hostEnd - hostStart);
    if (authority.empty() || authority.find(L'@') != std::wstring::npos) return false;
    const size_t colon = authority.find(L':');
    if (colon != std::wstring::npos) {
        const std::wstring port = authority.substr(colon + 1);
        if (port != L"443") return false;
        authority.resize(colon);
    }
    while (!authority.empty() && authority.back() == L'.') authority.pop_back();
    if (authority.empty() || IsBlockedAiHost(authority)) return false;

    if (authority == L"api.github.com" ||
        authority == L"github.com" ||
        authority == L"objects.githubusercontent.com" ||
        authority == L"release-assets.githubusercontent.com") {
        return true;
    }
    constexpr std::wstring_view kSuffix = L".githubusercontent.com";
    return authority.size() > kSuffix.size() && authority.ends_with(kSuffix);
}

bool ParseGitHubReleaseJson(const std::string& jsonUtf8, bool portableMode, ReleaseInfo& outInfo) {
    outInfo = {};
    JsonValue root;
    if (!ParseJson(jsonUtf8, root) || !root.IsObject()) return false;
    if (const auto* draft = root.Get("draft"); draft && draft->AsBool(false)) return false;
    if (const auto* pre = root.Get("prerelease"); pre && pre->AsBool(false)) return false;

    const auto* tag = root.Get("tag_name");
    if (!tag || !tag->IsString()) return false;
    outInfo.tagName = TrimAscii(tag->AsString());
    const SemVer parsed = ParseSemVer(outInfo.tagName);
    if (!parsed.valid) return false;
    outInfo.version = std::to_string(parsed.major) + "." +
                      std::to_string(parsed.minor) + "." +
                      std::to_string(parsed.patch);
    if (!parsed.prerelease.empty()) {
        outInfo.version += "-" + parsed.prerelease;
    }

    if (const auto* name = root.Get("name"); name && name->IsString()) {
        outInfo.title = Utf8ToWide(name->AsString());
    }
    if (outInfo.title.empty()) {
        outInfo.title = Utf8ToWide(outInfo.tagName);
    }
    if (const auto* body = root.Get("body"); body && body->IsString()) {
        outInfo.releaseNotes = SummarizeReleaseNotes(body->AsString());
    }
    if (const auto* html = root.Get("html_url"); html && html->IsString()) {
        const std::wstring candidate = Utf8ToWide(html->AsString());
        if (IsTrustedUpdateUrl(candidate)) {
            outInfo.htmlUrl = candidate;
        }
    }

    struct Asset {
        std::string name;
        std::string lowerName;
        std::wstring url;
        uint64_t size = 0;
    };
    std::vector<Asset> assets;
    if (const auto* arr = root.Get("assets"); arr && arr->IsArray()) {
        for (const auto& item : arr->ArrayItems()) {
            if (!item.IsObject()) continue;
            const auto* n = item.Get("name");
            const auto* u = item.Get("browser_download_url");
            if (!n || !n->IsString() || !u || !u->IsString()) continue;
            const std::wstring url = Utf8ToWide(u->AsString());
            if (!IsTrustedUpdateUrl(url)) continue;
            Asset a;
            a.name = n->AsString();
            a.lowerName = ToLowerAscii(a.name);
            a.url = url;
            if (const auto* sz = item.Get("size"); sz && sz->IsNumber()) {
                const double d = sz->AsDouble(0.0);
                if (d > 0.0) a.size = static_cast<uint64_t>(d);
            }
            if (a.lowerName == "sha256sums.txt" || a.lowerName == "sha256sums") {
                outInfo.checksumsUrl = a.url;
            }
            assets.push_back(std::move(a));
        }
    }

    auto pickFirst = [&](auto pred) -> const Asset* {
        for (const auto& a : assets) {
            if (pred(a)) return &a;
        }
        return nullptr;
    };

    const Asset* chosen = nullptr;
    if (portableMode) {
        chosen = pickFirst([](const Asset& a) {
            return a.lowerName.ends_with(".zip") && a.lowerName.find("portable") != std::string::npos;
        });
        if (!chosen) {
            chosen = pickFirst([](const Asset& a) { return a.lowerName.ends_with(".zip"); });
        }
    } else {
        chosen = pickFirst([](const Asset& a) {
            return a.lowerName.ends_with(".exe") && a.lowerName.find("setup") != std::string::npos;
        });
        if (!chosen) {
            chosen = pickFirst([](const Asset& a) {
                return a.lowerName.ends_with(".zip") && a.lowerName.find("portable") != std::string::npos;
            });
        }
    }

    if (chosen) {
        outInfo.assetName = Utf8ToWide(chosen->name);
        outInfo.assetDownloadUrl = chosen->url;
        outInfo.assetSizeBytes = chosen->size;
        outInfo.assetIsInstaller = chosen->lowerName.ends_with(".exe");
    }

    return true;
}

bool FindSha256InSumsFile(const std::string& sumsText, const std::string& fileName, std::string& outHexLower) {
    outHexLower.clear();
    const std::string target = ToLowerAscii(TrimAscii(fileName));
    if (target.empty()) return false;

    // Windows PowerShell 5.1 writes a UTF-8 BOM: it must not hide the first line.
    std::istringstream iss(sumsText.starts_with("\xEF\xBB\xBF") ? sumsText.substr(3) : sumsText);
    std::string line;
    while (std::getline(iss, line)) {
        line = TrimAscii(line);
        if (line.empty() || line.front() == '#') continue;
        // Format: <64-hex>  <filename>  or  <64-hex> *<filename>
        if (line.size() < 66) continue;
        std::string hash = line.substr(0, 64);
        bool hexOk = true;
        for (char& c : hash) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                hexOk = false;
                break;
            }
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (!hexOk) continue;
        if (line[64] != ' ' && line[64] != '\t') continue;

        std::string name = TrimAscii(line.substr(65));
        if (!name.empty() && name.front() == '*') name.erase(name.begin());
        if (name.starts_with("./") || name.starts_with(".\\")) name.erase(0, 2);
        const size_t slash = name.find_last_of("/\\");
        if (slash != std::string::npos) name = name.substr(slash + 1);

        if (ToLowerAscii(name) == target) {
            outHexLower = std::move(hash);
            return true;
        }
    }
    return false;
}

bool ComputeBytesSha256Hex(const void* data, size_t size, std::string& outHexLower) {
    outHexLower.clear();
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
        DWORD objLen = 0, cbData = 0, hashLen = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0) >= 0 &&
            BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0) >= 0 &&
            hashLen == 32) {
            std::vector<uint8_t> obj(objLen);
            std::vector<uint8_t> digest(hashLen);
            if (BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) >= 0) {
                const bool fed = (size == 0) ||
                    (BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)),
                                    static_cast<ULONG>(size), 0) >= 0);
                if (fed && BCryptFinishHash(hash, digest.data(), hashLen, 0) >= 0) {
                    outHexLower = BytesToHexLower(digest.data(), digest.size());
                    ok = true;
                }
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool ComputeFileSha256Hex(const std::wstring& filePath, std::string& outHexLower) {
    outHexLower.clear();
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
        DWORD objLen = 0, cbData = 0, hashLen = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0) >= 0 &&
            BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0) >= 0 &&
            hashLen == 32) {
            std::vector<uint8_t> obj(objLen);
            std::vector<uint8_t> digest(hashLen);
            if (BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) >= 0) {
                std::vector<uint8_t> buf(65536);
                bool readOk = true;
                for (;;) {
                    DWORD got = 0;
                    if (!ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
                        readOk = false;
                        break;
                    }
                    if (got == 0) break;
                    if (BCryptHashData(hash, buf.data(), got, 0) < 0) {
                        readOk = false;
                        break;
                    }
                }
                if (readOk && BCryptFinishHash(hash, digest.data(), hashLen, 0) >= 0) {
                    outHexLower = BytesToHexLower(digest.data(), digest.size());
                    ok = true;
                }
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return ok;
}

} // namespace tamado
