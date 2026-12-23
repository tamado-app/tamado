// Regression tests for security, reliability, and EventLog fixes in v1.1.
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "ai/AiQuotaLogic.h"
#include "app/ConfigStore.h"
#include "app/QuickActions.h"
#include "app/UpdateLogic.h"
#include "battery/AppleProximity.h"
#include "battery/wireless/DeviceProfiles.h"
#include "diag/DiagSanitize.h"
#include "diag/EventLog.h"
#include "sensors/SensorMath.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

bool Has(const std::wstring& hay, const std::wstring& needle) {
    return hay.find(needle) != std::wstring::npos;
}

void TestOpenCodeKey() {
    const std::string all = R"({
      "anthropic": {"type":"api","key":"sk-ant-secret"},
      "github-copilot": {"type":"oauth","access":"a","refresh":"r"},
      "openai": {"type":"api","key":"sk-openai"},
      "opencode": {"type":"api","key":"oc-key"},
      "opencode-go": {"type":"api","key":"oc-go-key"}
    })";
    Expect(ExtractOpenCodeKeyFromAuthJson(all) == "oc-go-key", "OpenCode: the Go subscription key comes first");
    Expect(ExtractOpenCodeKeyFromAuthJson(
               R"({"anthropic":{"type":"api","key":"sk-ant-x"},"openai":{"type":"api","key":"k"},"opencode":{"type":"api","key":"oc-key"}})") == "oc-key",
           "OpenCode: only its own key among other providers");
    Expect(ExtractOpenCodeKeyFromAuthJson(R"({"anthropic":{"type":"api","key":"sk-ant-x"},"google":{"type":"api","key":"g"}})").empty(),
           "OpenCode: another provider's key is never returned");
    Expect(ExtractOpenCodeKeyFromAuthJson(R"({"opencode":{"type":"oauth","access":"a","key":"k"}})").empty(),
           "OpenCode: an oauth entry is not an API key");
    Expect(ExtractOpenCodeKeyFromAuthJson(R"({"key":"top","token":"t","nested":{"opencode":{"type":"api","key":"n"}}})").empty(),
           "OpenCode: no top-level or recursive search");
    Expect(ExtractOpenCodeKeyFromAuthJson(R"({"opencode":{"type":"api","key":"sk-ant-pasted"}})").empty() && IsForeignAiKey("sk-ant-a"),
           "OpenCode: an Anthropic key pasted into the entry is refused");
    Expect(ExtractOpenCodeKeyFromAuthJson("not json").empty() && ExtractOpenCodeKeyFromAuthJson("[]").empty(),
           "OpenCode: broken file = no key");

    UserConfig cfg;
    Expect(ParseConfigJson(R"({"aiProviders":[{"id":"opencode","source":"zen-payg","enabled":true},{"id":"codex","source":"app-server"}]})", cfg) &&
               cfg.aiProviders.size() == 2 && cfg.aiProviders[0].source == "go-api" && cfg.aiProviders[1].source == "app-server",
           "OpenCode: the removed zen-payg source becomes go-api");
    Expect(NormalizeOpenCodeSource("local-sqlite") == "local-sqlite", "OpenCode: the local source is kept");
}

void TestBlockedCapsuleCommand() {
    CapsuleActionSlot slot;
    slot.kind = CapsuleActionKind::CustomCommand;
    slot.command = L"C:\\Users\\x\\.local\\bin\\Claude.exe";
    Expect(!IsCapsuleActionAvailable(slot) && !LaunchCapsuleAction(slot), "Capsule command never starts claude");
    slot.command = L"C:\\Tools\\calc.exe";
    Expect(IsCapsuleActionAvailable(slot), "Other capsule commands stay available");
}

void TestSumsBom() {
    const std::string hash(64, 'a');
    std::string found;
    Expect(FindSha256InSumsFile("\xEF\xBB\xBF" + hash + "  Tamado-1.1.0-win64-setup.exe\n", "Tamado-1.1.0-win64-setup.exe", found) && found == hash,
           "SHA256SUMS: a BOM does not hide the first line");
}

void TestBluetoothNames() {
    using namespace diag;
    const auto label = [](const wchar_t* name) { return AnonymizeBluetoothName(name, L"наушники", L"1a2b3c4d"); };
    Expect(label(L"Ivan's AirPods Pro") == L"AirPods Pro (BT, наушники, #1a2b3c4d)", "BT: possessive owner removed, model kept");
    Expect(label(L"AirPods — Мария") == L"AirPods (BT, наушники, #1a2b3c4d)", "BT: name after a dash removed");
    Expect(label(L"AirPods (Max)") == L"AirPods (BT, наушники, #1a2b3c4d)", "BT: a person called Max is not the AirPods Max model");
    Expect(label(L"Marshall's Beats") == L"Beats (BT, наушники, #1a2b3c4d)", "BT: an owner whose name is a brand");
    Expect(label(L"Наушники (Пётр)") == L"Bluetooth-наушники #1a2b3c4d", "BT: unknown model = category + hash");
    Expect(label(L"JBL Ivan95") == L"JBL (BT, наушники, #1a2b3c4d)", "BT: a nickname with digits is not a model code");
    for (const wchar_t* model : {L"WH-1000XM5", L"AirPods Max", L"MX Master 3S", L"UGREEN HiTune Max5c", L"Mifa_A90", L"JBL TUNE 510BT",
                                 L"AULA-F75 5.0 KB", L"Наушники (WH-1000XM5)", L"Galaxy Buds2 Pro", L"Soundcore Q30"}) {
        Expect(!HasPersonalPart(model) && label(model) == model, "BT: a plain model name is left as it is: " + std::to_string(std::wstring(model).size()));
    }

    DiagPrivacyContext ctx;
    ctx.userName = L"max";
    ctx.bluetoothNames = {{L"Наушники Пети", L"Bluetooth-наушники #1"}};
    const std::wstring clean = SanitizeDiagText(L"Maximum, Standard, user max; заметка: наушники пети не ответили", ctx);
    Expect(Has(clean, L"Maximum") && Has(clean, L"user <user>"), "Diag: a short user name is replaced only as a whole word");
    ctx.userName = L"Валерия";
    Expect(!Has(SanitizeDiagText(L"папка ВАЛЕРИЯ, пользователь валерия", ctx), L"валерия") &&
               !Has(SanitizeDiagText(L"папка ВАЛЕРИЯ", ctx), L"ВАЛЕРИЯ"),
           "Diag: a Cyrillic user name is removed in any case");
    Expect(!Has(clean, L"пети") && Has(clean, L"Bluetooth-наушники #1"), "Diag: Bluetooth names are removed from free text too");
}

void TestExperimentalPolling() {
    using wireless::IsExperimentalActiveFamily;
    using PF = wireless::ProtocolFamily;
    const UserConfig def;
    Expect(!def.wirelessExperimentalEnabled && def.wirelessHidEnabled, "Wave 2 requests are off by default, Wave 1 stays on");
    for (PF f : {PF::SteelSeriesMouse, PF::SteelSeriesHeadset, PF::CorsairVoid, PF::CorsairBragi, PF::HyperxActive, PF::AsusRog,
                 PF::TelinkFf1c, PF::MachenikeFeature, PF::RoyuanFeature, PF::SinowealthFeature}) {
        Expect(IsExperimentalActiveFamily(f), "Unproven family that sends requests is experimental");
    }
    for (PF f : {PF::BekenPassive, PF::Compx17, PF::CompxAresonSplit, PF::CompxKeyboard, PF::SonixKeyboard, PF::LogitechHidpp,
                 PF::LogitechG435Holtek, PF::Razer90, PF::RapooPassive, PF::SonyPassive, PF::StandardHid, PF::CorsairBragiPassive,
                 PF::HyperxPassive, PF::GloriousPassive}) {
        Expect(!IsExperimentalActiveFamily(f), "Wave 1 and listen-only families are not experimental");
    }
    UserConfig cfg;
    cfg.wirelessExperimentalEnabled = true;
    UserConfig loaded;
    Expect(ParseConfigJson(SerializeConfigJson(cfg), loaded) && loaded == cfg, "The experimental switch is saved");
}

void TestConfigRecovery() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / (L"tamado-config-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::wstring path = (dir / L"config.json").wstring();
    const auto write = [&](const std::string& t) { std::ofstream(path, std::ios::binary | std::ios::trunc) << t; };
    const auto damaged = [&] {
        int n = 0;
        for (const auto& e : fs::directory_iterator(dir)) n += e.path().filename().wstring().starts_with(L"config.bad-");
        return n;
    };

    Expect(LoadConfigFile(path).status == ConfigLoadStatus::Missing, "Config: first run");
    UserConfig a;
    a.batteryLowThreshold = 33;
    UserConfig b = a;
    b.batteryLowThreshold = 44;
    Expect(SaveConfigFile(path, a) && SaveConfigFile(path, b) && LoadConfigFile(path).config == b, "Config: saved and loaded");
    write("{ \"batteries\": { broken");
    auto r = LoadConfigFile(path);
    Expect(r.status == ConfigLoadStatus::RestoredBackup && r.config == a && !r.damagedCopy.empty() && damaged() == 1,
           "Config: a damaged file is kept aside and the previous version is used");
    Expect(LoadConfigFile(path).status == ConfigLoadStatus::Ok && LoadConfigFile(path).config == a, "Config: repaired on disk");
    fs::remove(path + L".bak");
    write("");
    r = LoadConfigFile(path);
    Expect(r.status == ConfigLoadStatus::ResetDamaged && r.config == UserConfig{} && fs::exists(dir / r.damagedCopy),
           "Config: an empty file without a backup resets to defaults, the file is kept");

    Expect(SaveConfigFile(path, b), "Config: saved again");
    HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Expect(LoadConfigFile(path, 2).status == ConfigLoadStatus::Locked, "Config: a locked file is not taken for a missing one");
    CloseHandle(lock);
    Expect(LoadConfigFile(path).config == b, "Config: intact after the lock is gone");
    fs::remove_all(dir);
}

void TestHybridGpuPolicy() {
    HybridGpuTempPolicy p;
    uint64_t t = 1000;
    Expect(p.ShouldQuery(t, -1.0), "dGPU just woke up: asked at once");
    int queries = 0;
    for (int i = 0; i < 40; ++i) queries += p.ShouldQuery(t += 1500, 30.0);  // one minute of a game
    Expect(queries == 5, "Busy dGPU: once in 12 s instead of every 1.5 s, got " + std::to_string(queries));
    queries = 0;
    for (int i = 0; i < 200; ++i) queries += p.ShouldQuery(t += 1500, 0.1);  // five idle minutes
    Expect(queries <= 4 && !p.KeepLast(t), "Idle dGPU: left alone after 45 s, got " + std::to_string(queries));
    Expect(p.ShouldQuery(t += 1500, 20.0) && p.KeepLast(t), "New activity: asked again at once");
}

void TestAppleScanSchedule() {
    AppleScanSchedule s;
    uint64_t t = 5000;
    Expect(s.ShouldStart(t, true, false) && s.Scanning(t + 14000) && !s.Scanning(t + 15000), "AirPods: a 15 s window on connection");
    Expect(!s.ShouldStart(t + 20000, false, false) && !s.ShouldStart(t + 20000, false, true), "AirPods: quiet right after a window");
    Expect(s.ShouldStart(t + 40000, false, true), "AirPods: the opened panel gets a fresh window");
    Expect(!s.ShouldStart(t + 40000 + 170000, false, false) && s.ShouldStart(t + 40000 + 180000, false, false),
           "AirPods: a window every 3 minutes");
    // The share of the time the radio scans, and readings that outlive the gap.
    Expect(AppleScanSchedule::kSampleFreshMs > 3 * AppleScanSchedule::kRescanMs, "AirPods: levels stay valid between windows");
    Expect(IsBetterAppleSample({100000, -60}, {40000, -40}) && !IsBetterAppleSample({40000, -40}, {100000, -60}),
           "AirPods: a newer window beats a stronger old sample");
    Expect(IsBetterAppleSample({41000, -40}, {42000, -60}), "AirPods: the strongest one within a window");
}

void TestEventLog() {
    using namespace diag;
    // 1. Ring overflow: keeps only the last N entries in chronological order.
    EventLog log(4);
    for (int i = 1; i <= 7; ++i) {
        log.Record(L"capsule", L"event #" + std::to_wstring(i));
    }
    Expect(log.Size() == 4 && log.TotalRecorded() == 7, "EventLog: ring wraps at capacity");
    const auto lines = log.SnapshotLines();
    Expect(lines.size() == 4 &&
               Has(lines[0], L"event #4") && Has(lines[3], L"event #7") &&
               !Has(lines[0], L"event #1"),
           "EventLog: preserves chronological order of last entries");

    // 2. Privacy sanitization strips username, paths, and tokens.
    EventLog privLog(8);
    privLog.Record(L"app", L"path C:\\Users\\IvanPetrov\\AppData token sk-secret12345678901234567890");
    DiagPrivacyContext ctx;
    ctx.userName = L"IvanPetrov";
    ctx.userProfile = L"C:\\Users\\IvanPetrov";
    const std::wstring clean = privLog.FormatSanitized(ctx);
    Expect(!Has(clean, L"IvanPetrov") && !Has(clean, L"sk-secret12345678901234567890"),
           "EventLog: sanitized output leaks neither username nor tokens");

    // 3. Multi-threaded recording stays bounded and race-free.
    EventLog mtLog(32);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&mtLog, t]() {
            for (int i = 0; i < 40; ++i) {
                mtLog.Record(L"mt", L"t=" + std::to_wstring(t) + L" i=" + std::to_wstring(i));
            }
        });
    }
    for (auto& th : threads) th.join();
    Expect(mtLog.TotalRecorded() == 160 && mtLog.Size() == 32 && mtLog.SnapshotLines().size() == 32,
           "EventLog: thread-safe ring buffer records all entries without exceeding capacity");
}

} // namespace

int main() {
    TestOpenCodeKey();
    TestBlockedCapsuleCommand();
    TestSumsBom();
    TestBluetoothNames();
    TestExperimentalPolling();
    TestConfigRecovery();
    TestHybridGpuPolicy();
    TestAppleScanSchedule();
    TestEventLog();
    if (g_failures == 0) {
        std::cout << "AuditFixTests: all checks passed\n";
        return 0;
    }
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
}
