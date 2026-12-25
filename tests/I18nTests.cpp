#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ai/AiQuotaLogic.h"
#include "app/ConfigStore.h"
#include "app/I18n.h"
#include "app/QuickActions.h"
#include "audio/AudioNaming.h"
#include "audio/FocusTimer.h"
#include "audio/KeepAwake.h"
#include "battery/BatteryForecast.h"
#include "battery/BatteryRegistry.h"
#include "sensors/SensorFormat.h"

namespace {

using namespace tamado;

int failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

std::string LoadEmbeddedResource(int resId) {
    HRSRC hr = FindResourceW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hr) return {};
    const DWORD sz = SizeofResource(GetModuleHandleW(nullptr), hr);
    HGLOBAL hg = LoadResource(GetModuleHandleW(nullptr), hr);
    const void* ptr = hg ? LockResource(hg) : nullptr;
    if (!ptr || sz == 0) return {};
    return std::string(static_cast<const char*>(ptr), sz);
}

std::set<std::wstring> ExtractPlaceholders(const std::wstring& s) {
    std::set<std::wstring> out;
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == L'{') {
            const size_t close = s.find(L'}', i + 1);
            if (close != std::wstring::npos && close > i + 1) {
                out.insert(s.substr(i + 1, close - i - 1));
                i = close + 1;
                continue;
            }
        }
        ++i;
    }
    return out;
}

void TestAutoLanguageResolution() {
    Expect(ResolveAutoLanguage(MAKELANGID(LANG_RUSSIAN, SUBLANG_DEFAULT)) == "ru",
           "Russian OS UI language resolves to ru");
    Expect(ResolveAutoLanguage(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US)) == "en",
           "English US resolves to en");
    Expect(ResolveAutoLanguage(MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN)) == "en",
           "Non-Russian European language falls back to en");
    Expect(ResolveAutoLanguage(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT)) == "en",
           "Japanese resolves to en");
}

void TestBuiltInLoadingAndSwitching() {
    InitI18n("ru");
    Expect(ActiveLanguageCode() == "ru" && RequestedLanguageCode() == "ru",
           "InitI18n('ru') activates Russian");
    Expect(ActiveLocaleTag() == L"ru-RU" && LocaleDecimalSeparator() == L',',
           "Russian locale tag and decimal separator match");
    Expect(Tr("settings.window_title") == L"Tamado · Настройки",
           "Russian string loads from embedded RCDATA 401");

    Expect(SetLanguage("en"), "SetLanguage('en') succeeds");
    Expect(ActiveLanguageCode() == "en" && RequestedLanguageCode() == "en",
           "Active language switches cleanly to English");
    Expect(ActiveLocaleTag() == L"en-US" && LocaleDecimalSeparator() == L'.',
           "English locale tag and decimal separator match");
    Expect(Tr("settings.window_title") == L"Tamado · Settings",
           "English string loads from embedded RCDATA 402");

    const auto locales = AvailableLocales();
    Expect(locales.size() >= 2 && locales[0].code == "ru" && locales[1].code == "en",
           "AvailableLocales returns ru first, en second");
    Expect(locales[0].nativeName == L"Русский" && locales[1].nativeName == L"English",
           "Built-in locales expose native display names");
}

void TestFallbackAndPlaceholders() {
    InitI18n("ru");
    Expect(Tr("nonexistent.key.xyz") == L"nonexistent.key.xyz",
           "Unknown key returns raw key string");

    Expect(RegisterTestLocale("de", R"({
        "_meta.name": "Deutsch",
        "_meta.locale": "de-DE",
        "_meta.decimal": ",",
        "settings.window_title": "Tamado · Einstellungen",
        "test.greet": "Hallo {a}, {b}!"
    })"), "RegisterTestLocale accepts valid custom locale JSON");

    Expect(SetLanguage("de") && ActiveLanguageCode() == "de" && ActiveLocaleTag() == L"de-DE" &&
               LocaleDecimalSeparator() == L',',
           "Custom locale activates with metadata");
    Expect(Tr("settings.window_title") == L"Tamado · Einstellungen",
           "Custom locale overrides key");
    Expect(Tr("common.cancel") == L"Cancel",
           "Missing key in custom locale falls back to built-in English");
    Expect(Tr("definitely.missing.key") == L"definitely.missing.key",
           "Key missing everywhere falls back to raw key");

    // Single-pass substitution must NOT re-expand placeholders injected inside an argument value.
    const std::wstring formatted = TrFmt("test.greet", {
        {"a", L"{b}"},
        {"b", L"Welt"}
    });
    Expect(formatted == L"Hallo {b}, Welt!",
           "TrFmt performs single-pass substitution without double-expanding argument values");

    ClearTestLocales();
    InitI18n("ru");
}

void TestPluralRules() {
    // Russian CLDR rules
    Expect(PluralCategory("ru", 0) == "many", "ru 0 -> many");
    Expect(PluralCategory("ru", 1) == "one", "ru 1 -> one");
    Expect(PluralCategory("ru", 2) == "few", "ru 2 -> few");
    Expect(PluralCategory("ru", 3) == "few", "ru 3 -> few");
    Expect(PluralCategory("ru", 4) == "few", "ru 4 -> few");
    Expect(PluralCategory("ru", 5) == "many", "ru 5 -> many");
    Expect(PluralCategory("ru", 11) == "many", "ru 11 -> many");
    Expect(PluralCategory("ru", 12) == "many", "ru 12 -> many");
    Expect(PluralCategory("ru", 14) == "many", "ru 14 -> many");
    Expect(PluralCategory("ru", 21) == "one", "ru 21 -> one");
    Expect(PluralCategory("ru", 22) == "few", "ru 22 -> few");
    Expect(PluralCategory("ru", 25) == "many", "ru 25 -> many");
    Expect(PluralCategory("ru", 101) == "one", "ru 101 -> one");
    Expect(PluralCategory("ru", 111) == "many", "ru 111 -> many");

    // English CLDR rules
    Expect(PluralCategory("en", 0) == "other", "en 0 -> other");
    Expect(PluralCategory("en", 1) == "one", "en 1 -> one");
    Expect(PluralCategory("en", 2) == "other", "en 2 -> other");
    Expect(PluralCategory("en", 5) == "other", "en 5 -> other");

    // TrPlural end-to-end with embedded dictionary + distinct RU one/few/many test forms
    InitI18n("ru");
    Expect(RegisterTestLocale("ru", R"({
        "test.files.one": "{count} файл",
        "test.files.few": "{count} файла",
        "test.files.many": "{count} файлов"
    })"), "Register RU plural test forms");
    Expect(TrPlural("test.files", 1) == L"1 файл", "RU plural 1");
    Expect(TrPlural("test.files", 3) == L"3 файла", "RU plural 3");
    Expect(TrPlural("test.files", 5) == L"5 файлов", "RU plural 5");
    Expect(TrPlural("test.files", 21) == L"21 файл", "RU plural 21");
    ClearTestLocales();

    SetLanguage("en");
    Expect(TrPlural("settings.search.found", 1) == L"1 setting found · toggle right here", "EN plural 1");
    Expect(TrPlural("settings.search.found", 0) == L"0 settings found · toggle right here", "EN plural 0");
    Expect(TrPlural("settings.search.found", 5) == L"5 settings found · toggle right here", "EN plural 5");
}

void TestExternalLocalesDiscovery() {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / (L"tamado_i18n_test_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    const fs::path locDir = tempDir / L"locales";
    fs::create_directories(locDir, ec);

    {
        std::ofstream f(locDir / L"fr.json", std::ios::binary);
        f << R"({"_meta.name":"Français","_meta.locale":"fr-FR","_meta.decimal":",","settings.window_title":"Tamado · Paramètres"})";
    }
    {
        // Partial override of built-in en.json
        std::ofstream f(locDir / L"en.json", std::ios::binary);
        f << R"({"settings.window_title":"Tamado · Custom Settings"})";
    }
    {
        // Broken JSON must be ignored gracefully
        std::ofstream f(locDir / L"broken.json", std::ios::binary);
        f << "{not valid json";
    }

    InitI18n("fr", tempDir.wstring());
    Expect(ActiveLanguageCode() == "fr", "External fr.json discovered and activated");
    Expect(Tr("settings.window_title") == L"Tamado · Paramètres", "External fr.json string resolves");
    Expect(Tr("common.close") == L"Close", "External fr.json falls back to EN for missing keys");

    const auto locales = AvailableLocales();
    bool hasFr = false;
    bool hasBroken = false;
    for (const auto& l : locales) {
        if (l.code == "fr") hasFr = true;
        if (l.code == "broken") hasBroken = true;
    }
    Expect(hasFr && !hasBroken, "Valid external locale listed; malformed JSON ignored");

    SetLanguage("en");
    Expect(Tr("settings.window_title") == L"Tamado · Custom Settings", "External en.json overrides specific key");
    Expect(Tr("common.cancel") == L"Cancel", "External en.json partial override preserves non-overridden built-in keys");

    // Clean up and reset back to pure built-ins.
    InitI18n("ru");
    fs::remove_all(tempDir, ec);
}

void TestEmbeddedLocaleParity() {
    const std::string ruJson = LoadEmbeddedResource(kResLocaleRu);
    const std::string enJson = LoadEmbeddedResource(kResLocaleEn);
    Expect(!ruJson.empty() && !enJson.empty(), "Embedded ru.json and en.json resources are non-empty");

    std::map<std::string, std::wstring> ruMap, enMap;
    Expect(ParseLocaleJson(ruJson, ruMap), "Embedded ru.json parses cleanly");
    Expect(ParseLocaleJson(enJson, enMap), "Embedded en.json parses cleanly");

    // Note: plural keys may legitimately have .one/.few/.many in RU and .one/.other in EN.
    // Every non-plural key must match 1:1, and every shared key must have identical {placeholders}.
    auto isPluralSuffix = [](const std::string& k) {
        return k.ends_with(".one") || k.ends_with(".few") || k.ends_with(".many") || k.ends_with(".other");
    };
    auto pluralBase = [](const std::string& k) {
        const size_t dot = k.rfind('.');
        return dot == std::string::npos ? k : k.substr(0, dot);
    };

    std::set<std::string> ruPluralBases, enPluralBases;
    for (const auto& [k, v] : ruMap) {
        Expect(!v.empty(), ("RU value is non-empty: " + k).c_str());
        if (isPluralSuffix(k)) {
            ruPluralBases.insert(pluralBase(k));
            continue;
        }
        if (enMap.find(k) == enMap.end()) {
            std::cerr << "FAIL: Key present in ru.json but missing in en.json: " << k << '\n';
            ++failures;
        } else {
            const auto ruPh = ExtractPlaceholders(v);
            const auto enPh = ExtractPlaceholders(enMap[k]);
            if (ruPh != enPh) {
                std::cerr << "FAIL: Placeholder mismatch for key: " << k << '\n';
                ++failures;
            }
        }
    }
    for (const auto& [k, v] : enMap) {
        Expect(!v.empty(), ("EN value is non-empty: " + k).c_str());
        if (isPluralSuffix(k)) {
            enPluralBases.insert(pluralBase(k));
            continue;
        }
        if (ruMap.find(k) == ruMap.end()) {
            std::cerr << "FAIL: Key present in en.json but missing in ru.json: " << k << '\n';
            ++failures;
        }
    }
    Expect(ruPluralBases == enPluralBases, "Plural base key sets match 100% between ru.json and en.json");
}

void TestLocalizedCoreFormatters() {
    // Verify RU and EN output of core formatters & ConfigStore factory quickSlot label clearing.
    InitI18n("en");
    Expect(FormatNetworkSpeed(2048.0).find(L"KB/s") != std::wstring::npos, "EN net speed uses KB/s");
    Expect(FormatRamSummary(18.6, 32.0).find(L"18.6") != std::wstring::npos &&
               FormatRamSummary(18.6, 32.0).find(L"GB") != std::wstring::npos,
           "EN RAM summary uses dot decimal and GB");
    AudioNameSource spkRu{L"\u0414\u0438\u043d\u0430\u043c\u0438\u043a\u0438", L"Realtek(R) Audio",
                          L"\u0414\u0438\u043d\u0430\u043c\u0438\u043a\u0438 (Realtek(R) Audio)",
                          AudioFormFactor::Speakers, AudioBus::Internal};
    Expect(FormatShortAudioDeviceName(spkRu) == L"Speakers",
           "EN audio naming localizes Russian Windows speaker template to Speakers");
    Expect(QuickActionDefaultLabel(QuickActionType::KeepAwake) == L"Keep Awake",
           "EN QuickActionDefaultLabel returns English");
    Expect(FormatTimerRemaining(90, true) == L"01:30", "Focus countdown formats cleanly");
    Expect(FormatTimerRemaining(5400, false) == L"1h 30m", "EN timer remaining uses h/m");
    Expect(FormatKeepAwakeRemaining(5400) == L"1h 30m", "EN KeepAwake remaining uses h/m");
    Expect(FormatBatteryAge(1000, 1180) == L"3m ago", "EN battery updated age");

    // ConfigStore: factory Russian/English labels on built-in slots clear on load; custom user labels survive.
    const std::string cfgJson =
        "{\"language\":\"en\",\"quickSlots\":["
        "{\"type\":" + std::to_string(static_cast<int>(QuickActionType::KeepAwake)) + ",\"label\":\"Не спать\",\"enabled\":true},"
        "{\"type\":" + std::to_string(static_cast<int>(QuickActionType::FocusTimer)) + ",\"label\":\"Focus\",\"enabled\":true},"
        "{\"type\":" + std::to_string(static_cast<int>(QuickActionType::BluetoothToggle)) + ",\"label\":\"My Custom BT\",\"enabled\":true},"
        "{\"type\":" + std::to_string(static_cast<int>(QuickActionType::CustomApp)) + ",\"label\":\"Notepad\",\"target\":\"notepad.exe\",\"enabled\":true}"
        "]}";
    UserConfig loaded;
    Expect(ParseConfigJson(cfgJson, loaded), "ParseConfigJson parses language + quickSlots");
    Expect(loaded.language == "en", "UserConfig::language round-trips");
    Expect(loaded.quickSlots.size() == 4 &&
               loaded.quickSlots[0].label.empty() &&
               loaded.quickSlots[1].label.empty() &&
               loaded.quickSlots[2].label == L"My Custom BT" &&
               loaded.quickSlots[3].label == L"Notepad",
           "Factory RU/EN labels on built-in quickSlots clear for live localization while custom user labels survive");

    SetLanguage("ru");
    Expect(FormatNetworkSpeed(2048.0).find(L"КБ/с") != std::wstring::npos, "RU net speed uses КБ/с");
    Expect(FormatRamSummary(18.6, 32.0) == L"18.6 / 32.0 ГБ",
           "RU RAM summary uses ГБ");
    AudioNameSource spkEn{L"Speakers", L"Realtek(R) Audio",
                          L"Speakers (Realtek(R) Audio)",
                          AudioFormFactor::Speakers, AudioBus::Internal};
    Expect(FormatShortAudioDeviceName(spkEn) == L"Динамики",
           "RU audio naming localizes English Windows speaker template to Динамики");
    Expect(QuickActionDefaultLabel(QuickActionType::KeepAwake) == L"Не спать",
           "RU QuickActionDefaultLabel returns Russian");
    Expect(FormatKeepAwakeRemaining(5400) == L"1ч 30м", "RU KeepAwake remaining uses ч/м");
    Expect(FormatBatteryAge(1000, 1180) == L"3 мин назад", "RU battery updated age");

    for (const char* code : {"ru", "en"}) {
        SetLanguage(code);
        const std::wstring toastSub = Tr("toast.update.subtitle");
        Expect(!toastSub.empty() && toastSub.find(L"SHA-256") == std::wstring::npos,
               "Update toast subtitle is non-empty and free of technical SHA-256 jargon");
        Expect(!Tr("settings.gen.whats_new").empty(), "What's New button label is localized");
        Expect(!Tr("settings.sidebar.update_tip").empty(), "Sidebar update button tooltip is localized");
    }
    SetLanguage("ru");
}

} // namespace

int main() {
    TestAutoLanguageResolution();
    TestBuiltInLoadingAndSwitching();
    TestFallbackAndPlaceholders();
    TestPluralRules();
    TestExternalLocalesDiscovery();
    TestEmbeddedLocaleParity();
    TestLocalizedCoreFormatters();
    if (failures != 0) return EXIT_FAILURE;
    std::cout << "All I18nTests passed.\n";
    return EXIT_SUCCESS;
}
