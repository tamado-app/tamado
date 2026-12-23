#pragma once

#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <windows.h>

namespace tamado {

constexpr int kResLocaleRu = 401;
constexpr int kResLocaleEn = 402;

struct LocaleInfo {
    std::string code;          // e.g. "ru", "en", "de"
    std::wstring nativeName;   // e.g. L"Русский", L"English"
    std::string localeTag;     // e.g. "ru-RU", "en-US"
    bool isBuiltIn = false;
    std::wstring externalPath; // non-empty if loaded/overridden from <data>\locales\<code>.json
};

// Resolves "auto" based on a Windows LANGID (Russian -> "ru", everything else -> "en").
std::string ResolveAutoLanguage(uint16_t langId);

// Initializes localization: discovers <dataDir>\locales\*.json, loads built-in fallback ("en")
// and activates requestedCode ("auto", "ru", "en", or external locale code).
void InitI18n(const std::string& requestedCode, const std::wstring& dataDir = {}, HINSTANCE hInst = nullptr);

// Switches active language at runtime ("auto", "ru", "en", or discovered external code).
bool SetLanguage(const std::string& requestedCode);

// Active resolved language code (e.g. "ru", "en", "de"), never "auto".
std::string ActiveLanguageCode();

// User-configured language setting ("auto", "ru", "en", ...).
std::string RequestedLanguageCode();

// BCP-47 locale tag for DirectWrite text formatting (e.g. L"ru-RU", L"en-US").
std::wstring ActiveLocaleTag();

// Decimal separator for numbers in the active locale (',' for ru, '.' for en).
wchar_t LocaleDecimalSeparator();

// All selectable locales (built-in ru, en + valid external <data>\locales\<code>.json files).
std::vector<LocaleInfo> AvailableLocales();

// Re-scans <dataDir>\locales\*.json without losing the active selection.
void RefreshExternalLocales();

// Core string lookup: active locale -> built-in en fallback -> raw key.
std::wstring Tr(std::string_view key);

// Lookup with single-pass named placeholder substitution: {name}, {count}, {percent}, {version}, ...
std::wstring TrFmt(std::string_view key,
                   std::initializer_list<std::pair<std::string_view, std::wstring>> args);

// Plural category according to CLDR rules (ru/uk/be: one/few/many; en/default: one/other).
std::string_view PluralCategory(std::string_view langCode, int64_t count);

// Plural lookup: selects <baseKey>.<category> (falling back to .other / en / baseKey)
// and substitutes {count} alongside any extraArgs.
std::wstring TrPlural(std::string_view baseKey, int64_t count,
                      std::initializer_list<std::pair<std::string_view, std::wstring>> extraArgs = {});

// Utility for parsing a locale JSON blob (exposed for tests and tooling).
bool ParseLocaleJson(const std::string& jsonUtf8,
                     std::map<std::string, std::wstring>& outStrings,
                     std::wstring* outNativeName = nullptr,
                     std::string* outLocaleTag = nullptr,
                     wchar_t* outDecimal = nullptr);

// In-memory test locale registration (used by unit tests without touching disk).
bool RegisterTestLocale(const std::string& code, const std::string& jsonUtf8);
void ClearTestLocales();

} // namespace tamado
