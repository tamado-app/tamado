#include "app/I18n.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <shared_mutex>
#include <sstream>

#include "ai/MiniJson.h"

namespace tamado {

namespace {

constexpr size_t kMaxLocaleFileBytes = 512 * 1024;

std::string NormalizeLangCode(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        if (ch == '_' || ch == '-') {
            out.push_back('-');
        } else if ((ch >= 'A' && ch <= 'Z')) {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        } else {
            return {};
        }
    }
    if (out.empty() || out.size() > 16) return {};
    return out;
}

bool LoadResourceUtf8(HINSTANCE hInst, int resId, std::string& outUtf8) {
    outUtf8.clear();
    HMODULE mod = hInst ? hInst : GetModuleHandleW(nullptr);
    HRSRC hr = FindResourceW(mod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hr) return false;
    const DWORD sz = SizeofResource(mod, hr);
    if (sz == 0 || sz > kMaxLocaleFileBytes) return false;
    HGLOBAL hg = LoadResource(mod, hr);
    if (!hg) return false;
    const void* ptr = LockResource(hg);
    if (!ptr) return false;
    outUtf8.assign(static_cast<const char*>(ptr), sz);
    return true;
}

bool LoadFileUtf8(const std::wstring& path, std::string& outUtf8) {
    outUtf8.clear();
    if (path.empty()) return false;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0 || static_cast<size_t>(sz) > kMaxLocaleFileBytes) return false;
    ifs.seekg(0, std::ios::beg);
    outUtf8.resize(static_cast<size_t>(sz));
    if (!ifs.read(outUtf8.data(), sz)) {
        outUtf8.clear();
        return false;
    }
    return true;
}

std::wstring SubstituteArgs(
    const std::wstring& tmpl,
    const std::vector<std::pair<std::string_view, std::wstring>>& args) {
    if (args.empty() || tmpl.find(L'{') == std::wstring::npos) return tmpl;

    std::wstring out;
    out.reserve(tmpl.size() + 16);
    const size_t n = tmpl.size();
    size_t i = 0;
    while (i < n) {
        if (tmpl[i] == L'{') {
            const size_t close = tmpl.find(L'}', i + 1);
            if (close != std::wstring::npos && close > i + 1) {
                // Convert ASCII placeholder key between { and }
                std::string key;
                bool ascii = true;
                for (size_t k = i + 1; k < close; ++k) {
                    if (tmpl[k] > 0x7F) {
                        ascii = false;
                        break;
                    }
                    key.push_back(static_cast<char>(tmpl[k]));
                }
                if (ascii) {
                    bool matched = false;
                    for (const auto& [argName, argVal] : args) {
                        if (argName == key) {
                            out.append(argVal);
                            matched = true;
                            break;
                        }
                    }
                    if (matched) {
                        i = close + 1;
                        continue;
                    }
                }
            }
        }
        out.push_back(tmpl[i]);
        ++i;
    }
    return out;
}

struct LoadedLocale {
    LocaleInfo info;
    std::map<std::string, std::wstring> strings;
    wchar_t decimalSep = L'.';
};

struct I18nState {
    std::shared_mutex mutex;
    bool initialized = false;
    HINSTANCE hInst = nullptr;
    std::wstring dataDir;
    std::string requestedCode = "ru";
    std::string activeCode = "ru";
    std::wstring activeLocaleTag = L"ru-RU";
    wchar_t activeDecimalSep = L',';

    std::map<std::string, LoadedLocale> locales;
    std::map<std::string, std::string> testJsonOverrides;

    void LoadBuiltInsLocked() {
        auto loadBuiltIn = [&](const std::string& code, int resId,
                               const wchar_t* defName, const char* defTag, wchar_t defDec) {
            LoadedLocale loc;
            loc.info.code = code;
            loc.info.nativeName = defName;
            loc.info.localeTag = defTag;
            loc.info.isBuiltIn = true;
            loc.decimalSep = defDec;

            std::string json;
            if (LoadResourceUtf8(hInst, resId, json)) {
                std::wstring parsedName;
                std::string parsedTag;
                wchar_t parsedDec = defDec;
                if (ParseLocaleJson(json, loc.strings, &parsedName, &parsedTag, &parsedDec)) {
                    if (!parsedName.empty()) loc.info.nativeName = parsedName;
                    if (!parsedTag.empty()) loc.info.localeTag = parsedTag;
                    loc.decimalSep = parsedDec;
                }
            }
            locales[code] = std::move(loc);
        };

        loadBuiltIn("ru", kResLocaleRu, L"Русский", "ru-RU", L',');
        loadBuiltIn("en", kResLocaleEn, L"English", "en-US", L'.');
    }

    void ScanExternalLocked() {
        if (dataDir.empty()) return;
        const std::wstring dir = dataDir + L"\\locales";
        const std::wstring pattern = dir + L"\\*.json";
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            std::wstring fname(fd.cFileName);
            if (fname.size() <= 5) continue;
            std::wstring stemW = fname.substr(0, fname.size() - 5);
            const std::string code = NormalizeLangCode(WideToUtf8(stemW));
            if (code.empty() || code == "auto") continue;

            const std::wstring fullPath = dir + L"\\" + fname;
            std::string json;
            if (!LoadFileUtf8(fullPath, json)) continue;

            std::map<std::string, std::wstring> parsed;
            std::wstring nativeName;
            std::string localeTag;
            wchar_t dec = (code == "ru" || code == "uk" || code == "de" || code == "fr" || code == "es") ? L',' : L'.';
            if (!ParseLocaleJson(json, parsed, &nativeName, &localeTag, &dec)) continue;

            auto it = locales.find(code);
            if (it != locales.end()) {
                // Override built-in entries selectively so partial overrides still keep remaining strings.
                for (auto& [k, v] : parsed) {
                    it->second.strings[k] = std::move(v);
                }
                if (!nativeName.empty()) it->second.info.nativeName = nativeName;
                if (!localeTag.empty()) it->second.info.localeTag = localeTag;
                it->second.decimalSep = dec;
                it->second.info.externalPath = fullPath;
            } else {
                LoadedLocale loc;
                loc.info.code = code;
                loc.info.nativeName = nativeName.empty() ? Utf8ToWide(code) : nativeName;
                loc.info.localeTag = localeTag.empty() ? code : localeTag;
                loc.info.isBuiltIn = false;
                loc.info.externalPath = fullPath;
                loc.decimalSep = dec;
                loc.strings = std::move(parsed);
                locales[code] = std::move(loc);
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    void ApplyTestOverridesLocked() {
        for (const auto& [code, json] : testJsonOverrides) {
            std::map<std::string, std::wstring> parsed;
            std::wstring nativeName;
            std::string localeTag;
            wchar_t dec = L'.';
            if (!ParseLocaleJson(json, parsed, &nativeName, &localeTag, &dec)) continue;

            auto it = locales.find(code);
            if (it != locales.end()) {
                for (auto& [k, v] : parsed) it->second.strings[k] = std::move(v);
                if (!nativeName.empty()) it->second.info.nativeName = nativeName;
                if (!localeTag.empty()) it->second.info.localeTag = localeTag;
                it->second.decimalSep = dec;
            } else {
                LoadedLocale loc;
                loc.info.code = code;
                loc.info.nativeName = nativeName.empty() ? Utf8ToWide(code) : nativeName;
                loc.info.localeTag = localeTag.empty() ? code : localeTag;
                loc.info.isBuiltIn = false;
                loc.decimalSep = dec;
                loc.strings = std::move(parsed);
                locales[code] = std::move(loc);
            }
        }
    }

    void ReloadAllLocked() {
        locales.clear();
        LoadBuiltInsLocked();
        ScanExternalLocked();
        ApplyTestOverridesLocked();
    }

    bool SelectLanguageLocked(const std::string& requested) {
        std::string req = NormalizeLangCode(requested);
        if (req.empty()) req = "auto";
        requestedCode = req;

        std::string resolved = (req == "auto")
            ? ResolveAutoLanguage(GetUserDefaultUILanguage())
            : req;

        if (locales.find(resolved) == locales.end()) {
            // Fall back to English if requested external locale was removed.
            resolved = locales.count("en") ? "en" : "ru";
        }
        activeCode = resolved;
        const auto it = locales.find(activeCode);
        if (it != locales.end()) {
            activeLocaleTag = Utf8ToWide(it->second.info.localeTag);
            activeDecimalSep = it->second.decimalSep;
        } else {
            activeLocaleTag = (activeCode == "ru") ? L"ru-RU" : L"en-US";
            activeDecimalSep = (activeCode == "ru") ? L',' : L'.';
        }
        return true;
    }

    void EnsureInitializedLocked() {
        if (initialized) return;
        initialized = true;
        ReloadAllLocked();
        // Default to deterministic "ru" before explicit InitI18n (e.g. unit tests on any Windows UI language).
        SelectLanguageLocked("ru");
    }

    const std::wstring* FindInLocaleLocked(const std::string& code, std::string_view key) const {
        const auto locIt = locales.find(code);
        if (locIt == locales.end()) return nullptr;
        const auto strIt = locIt->second.strings.find(std::string(key));
        if (strIt == locIt->second.strings.end()) return nullptr;
        return &strIt->second;
    }

    std::wstring LookupLocked(std::string_view key) const {
        if (const std::wstring* hit = FindInLocaleLocked(activeCode, key)) {
            return *hit;
        }
        if (activeCode != "en") {
            if (const std::wstring* fb = FindInLocaleLocked("en", key)) {
                return *fb;
            }
        }
        return Utf8ToWide(std::string(key));
    }
};

I18nState& State() {
    static I18nState s;
    return s;
}

} // namespace

std::string ResolveAutoLanguage(uint16_t langId) {
    const uint16_t primary = PRIMARYLANGID(langId);
    if (primary == LANG_RUSSIAN) return "ru";
    return "en";
}

bool ParseLocaleJson(const std::string& jsonUtf8,
                     std::map<std::string, std::wstring>& outStrings,
                     std::wstring* outNativeName,
                     std::string* outLocaleTag,
                     wchar_t* outDecimal) {
    outStrings.clear();
    const std::string clean = jsonUtf8.starts_with("\xef\xbb\xbf") ? jsonUtf8.substr(3) : jsonUtf8;
    JsonValue root;
    if (!ParseJson(clean, root) || !root.IsObject()) return false;

    for (const auto& [k, v] : root.ObjectItems()) {
        if (!v.IsString()) continue;
        const std::string val = v.AsString();
        if (k == "_meta.name") {
            if (outNativeName) *outNativeName = Utf8ToWide(val);
            continue;
        }
        if (k == "_meta.locale") {
            if (outLocaleTag) *outLocaleTag = val;
            continue;
        }
        if (k == "_meta.decimal") {
            if (outDecimal && !val.empty()) *outDecimal = static_cast<wchar_t>(static_cast<unsigned char>(val[0]));
            continue;
        }
        if (k.starts_with("_meta.")) continue;
        outStrings[k] = Utf8ToWide(val);
    }
    return !outStrings.empty();
}

void InitI18n(const std::string& requestedCode, const std::wstring& dataDir, HINSTANCE hInst) {
    auto& s = State();
    std::unique_lock lk(s.mutex);
    s.hInst = hInst;
    s.dataDir = dataDir;
    s.initialized = true;
    s.ReloadAllLocked();
    s.SelectLanguageLocked(requestedCode);
}

bool SetLanguage(const std::string& requestedCode) {
    auto& s = State();
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.SelectLanguageLocked(requestedCode);
}

std::string ActiveLanguageCode() {
    auto& s = State();
    {
        std::shared_lock lk(s.mutex);
        if (s.initialized) return s.activeCode;
    }
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.activeCode;
}

std::string RequestedLanguageCode() {
    auto& s = State();
    {
        std::shared_lock lk(s.mutex);
        if (s.initialized) return s.requestedCode;
    }
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.requestedCode;
}

std::wstring ActiveLocaleTag() {
    auto& s = State();
    {
        std::shared_lock lk(s.mutex);
        if (s.initialized) return s.activeLocaleTag;
    }
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.activeLocaleTag;
}

wchar_t LocaleDecimalSeparator() {
    auto& s = State();
    {
        std::shared_lock lk(s.mutex);
        if (s.initialized) return s.activeDecimalSep;
    }
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.activeDecimalSep;
}

std::vector<LocaleInfo> AvailableLocales() {
    auto& s = State();
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();

    std::vector<LocaleInfo> list;
    list.reserve(s.locales.size());
    // Built-in order: Russian, English, then any external locales sorted alphabetically by code.
    if (auto it = s.locales.find("ru"); it != s.locales.end()) list.push_back(it->second.info);
    if (auto it = s.locales.find("en"); it != s.locales.end()) list.push_back(it->second.info);
    for (const auto& [code, loc] : s.locales) {
        if (code == "ru" || code == "en") continue;
        list.push_back(loc.info);
    }
    return list;
}

void RefreshExternalLocales() {
    auto& s = State();
    std::unique_lock lk(s.mutex);
    if (!s.initialized) {
        s.EnsureInitializedLocked();
        return;
    }
    const std::string prevReq = s.requestedCode;
    s.ReloadAllLocked();
    s.SelectLanguageLocked(prevReq);
}

std::wstring Tr(std::string_view key) {
    auto& s = State();
    {
        std::shared_lock lk(s.mutex);
        if (s.initialized) return s.LookupLocked(key);
    }
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    return s.LookupLocked(key);
}

std::wstring TrFmt(std::string_view key,
                   std::initializer_list<std::pair<std::string_view, std::wstring>> args) {
    const std::wstring tmpl = Tr(key);
    std::vector<std::pair<std::string_view, std::wstring>> vec(args.begin(), args.end());
    return SubstituteArgs(tmpl, vec);
}

std::string_view PluralCategory(std::string_view langCode, int64_t count) {
    const int64_t n = std::llabs(count);
    const bool eastSlavic =
        langCode == "ru" || langCode.starts_with("ru-") ||
        langCode == "uk" || langCode.starts_with("uk-") ||
        langCode == "be" || langCode.starts_with("be-");
    if (eastSlavic) {
        const int64_t n10 = n % 10;
        const int64_t n100 = n % 100;
        if (n10 == 1 && n100 != 11) return "one";
        if (n10 >= 2 && n10 <= 4 && !(n100 >= 12 && n100 <= 14)) return "few";
        return "many";
    }
    return (n == 1) ? "one" : "other";
}

std::wstring TrPlural(std::string_view baseKey, int64_t count,
                      std::initializer_list<std::pair<std::string_view, std::wstring>> extraArgs) {
    auto& s = State();
    std::wstring tmpl;
    {
        std::unique_lock lk(s.mutex);
        s.EnsureInitializedLocked();
        const std::string_view cat = PluralCategory(s.activeCode, count);
        const std::string primaryKey = std::string(baseKey) + "." + std::string(cat);
        const std::string otherKey = std::string(baseKey) + ".other";
        if (const std::wstring* hit = s.FindInLocaleLocked(s.activeCode, primaryKey)) {
            tmpl = *hit;
        } else if (const std::wstring* hitOther = s.FindInLocaleLocked(s.activeCode, otherKey)) {
            tmpl = *hitOther;
        } else if (s.activeCode != "en") {
            const std::string_view enCat = PluralCategory("en", count);
            const std::string enKey = std::string(baseKey) + "." + std::string(enCat);
            if (const std::wstring* fb = s.FindInLocaleLocked("en", enKey)) {
                tmpl = *fb;
            } else if (const std::wstring* fbOther = s.FindInLocaleLocked("en", otherKey)) {
                tmpl = *fbOther;
            } else {
                tmpl = Utf8ToWide(primaryKey);
            }
        } else {
            tmpl = Utf8ToWide(primaryKey);
        }
    }

    std::vector<std::pair<std::string_view, std::wstring>> vec;
    vec.reserve(extraArgs.size() + 1);
    vec.emplace_back("count", std::to_wstring(count));
    for (const auto& kv : extraArgs) vec.push_back(kv);
    return SubstituteArgs(tmpl, vec);
}

bool RegisterTestLocale(const std::string& code, const std::string& jsonUtf8) {
    const std::string norm = NormalizeLangCode(code);
    if (norm.empty() || norm == "auto") return false;
    std::map<std::string, std::wstring> parsed;
    if (!ParseLocaleJson(jsonUtf8, parsed)) return false;

    auto& s = State();
    std::unique_lock lk(s.mutex);
    s.EnsureInitializedLocked();
    s.testJsonOverrides[norm] = jsonUtf8;
    const std::string prevReq = s.requestedCode;
    s.ReloadAllLocked();
    s.SelectLanguageLocked(prevReq);
    return true;
}

void ClearTestLocales() {
    auto& s = State();
    std::unique_lock lk(s.mutex);
    s.testJsonOverrides.clear();
    if (s.initialized) {
        const std::string prevReq = s.requestedCode;
        s.ReloadAllLocked();
        s.SelectLanguageLocked(prevReq);
    }
}

} // namespace tamado
