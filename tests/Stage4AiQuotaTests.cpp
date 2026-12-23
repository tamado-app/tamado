#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ai/AiCliSetup.h"
#include "ai/AiQuotaLogic.h"
#include "ai/AiQuotaTypes.h"
#include "ai/MiniJson.h"
#include "ai/SecretStore.h"
#include "ai/SubprocessRunner.h"
#include "app/ConfigStore.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

void TestMiniJson() {
    JsonValue v;
    Expect(ParseJson(R"({"a": 42, "b": "hi\n\u041f", "c": [true, null, -3.5], "d": {"x": 1}})", v),
           "Parse valid JSON");
    Expect(v.IsObject(), "Root is object");
    Expect(v.Get("a") && v.Get("a")->AsInt() == 42, "Int field");
    Expect(v.Get("b") && v.Get("b")->AsString() == "hi\n\xD0\x9F", "Escaped string + unicode");
    Expect(v.Get("c") && v.Get("c")->IsArray() && v.Get("c")->ArrayItems().size() == 3, "Array size");
    Expect(v.Get("c")->ArrayItems()[0].AsBool(false) == true, "Bool in array");
    Expect(v.Get("c")->ArrayItems()[1].IsNull(), "Null in array");
    Expect(v.Get("d") && v.Get("d")->Get("x") && v.Get("d")->Get("x")->AsInt() == 1, "Nested object");

    JsonValue bad;
    Expect(!ParseJson(R"({"unterminated": [1, 2)", bad), "Reject invalid JSON");
}

void TestDatesAndFormatting() {
    int64_t ts = 0;
    Expect(ParseIso8601UtcToUnixSec("2026-11-28T15:30:00Z", ts), "Parse ISO8601 Z");
    Expect(ts == 1795879800LL, "Exact UTC epoch for 2026-11-28T15:30:00Z");

    int64_t tsOffset = 0;
    Expect(ParseIso8601UtcToUnixSec("2026-11-28T18:30:00.123456+03:00", tsOffset), "Parse ISO8601 +03:00");
    Expect(tsOffset == ts, "Offset +03:00 matches UTC");

    Expect(FormatResetCountdown(ts + 8100, ts) == L"2ч 15м", "Countdown hours+mins");
    Expect(FormatResetCountdown(ts + 2700, ts) == L"45м", "Countdown mins");
    Expect(FormatResetCountdown(ts + 90000, ts) == L"1д 1ч", "Countdown days");
    Expect(FormatResetCountdown(ts + 30, ts) == L"<1м", "Countdown <1m");
    Expect(FormatResetCountdown(ts - 10, ts).empty(), "Expired countdown empty");

    Expect(FormatQuotaAge(ts - 20, ts) == L"только что", "Age just now");
    Expect(FormatQuotaAge(ts - 300, ts) == L"5 мин назад", "Age 5 min");
}

void TestProviderParsers() {
    // 1. Codex JSON-RPC
    const std::string codexRpc = R"({
      "id": 2,
      "result": {
        "rateLimitsByLimitId": {
          "codex": {
            "primary": { "usedPercent": 28, "windowDurationMins": 300, "resetsAt": 1795890000 },
            "secondary": { "usedPercent": 34, "windowDurationMins": 10080, "resetsAt": 1796200000 },
            "planType": "plus"
          }
        }
      }
    })";
    AiProviderSnapshot codexSnap;
    Expect(ParseCodexRateLimitsJson(codexRpc, codexSnap), "Parse Codex RPC");
    Expect(codexSnap.plan == L"Plus", "Codex plan Plus");
    Expect(codexSnap.windows.size() == 2, "Codex 2 windows");
    Expect(codexSnap.windows[0].RemainingPercent() == 72, "Codex 5h remaining 72%");
    Expect(codexSnap.windows[1].RemainingPercent() == 66, "Codex weekly remaining 66%");

    // 2. Codex wham/usage fallback
    const std::string whamJson = R"({
      "plan_type": "pro",
      "rate_limit": {
        "primary_window": { "used_percent": 15, "limit_window_seconds": 18000, "reset_at": 1795890000 }
      }
    })";
    AiProviderSnapshot whamSnap;
    Expect(ParseCodexRateLimitsJson(whamJson, whamSnap), "Parse Codex wham fallback");
    Expect(whamSnap.plan == L"Pro" && whamSnap.windows.size() == 1 && whamSnap.windows[0].RemainingPercent() == 85,
           "Codex wham remaining 85%");

    // 3. OpenCode Go & Zen PAYG
    const std::string openGoJson = R"({
      "usage": {
        "rolling": { "status": "ok", "percent": 12, "resetsAt": "2026-11-28T18:30:00Z" },
        "weekly": { "status": "ok", "percent": 34, "resetsAt": "2026-12-04T00:00:00Z" },
        "monthly": { "status": "ok", "percent": 45, "resetsAt": "2026-12-31T23:59:59Z" }
      }
    })";
    AiProviderSnapshot openGoSnap;
    Expect(ParseOpenCodeGoUsageJson(openGoJson, openGoSnap), "Parse OpenCode Go");
    Expect(openGoSnap.plan == L"Go" && openGoSnap.windows.size() == 3, "OpenCode Go 3 windows");
    Expect(openGoSnap.windows[0].RemainingPercent() == 88, "OpenCode Go rolling 88%");

    const std::string openPaygJson = R"({"balance": 12.4, "used": 3.6, "currency": "USD"})";
    AiProviderSnapshot openPaygSnap;
    Expect(ParseOpenCodeZenPaygJson(openPaygJson, openPaygSnap), "Parse OpenCode Zen PAYG");
    Expect(openPaygSnap.plan == L"Zen PAYG" && openPaygSnap.windows.size() == 2, "OpenCode PAYG 2 fields");
    Expect(openPaygSnap.windows[0].RemainingPercent() == -1 && openPaygSnap.windows[0].valueText == L"$12.40",
           "OpenCode PAYG has no fake percent");

    // 5. Antigravity
    const std::string agyJson = R"({
      "response": {
        "groups": [
          {
            "displayName": "Gemini",
            "buckets": [
              { "remainingFraction": 0.85, "resetTime": "2026-12-05T10:00:00Z" },
              { "remainingFraction": 0.40, "resetTime": "2026-11-28T18:30:00Z" }
            ]
          }
        ]
      }
    })";
    AiProviderSnapshot agySnap;
    Expect(ParseAntigravityQuotaJson(agyJson, agySnap), "Parse Antigravity");
    Expect(agySnap.windows.size() == 1 && agySnap.windows[0].RemainingPercent() == 40,
           "Antigravity picks lowest remainingFraction bucket (40%)");
}

void TestRegistryLifecycleAndCache() {
    AiQuotaRegistry reg;
    const AiProviderConfig codexCfg{"codex", L"Codex", "default", "app-server", true};
    const AiProviderConfig opencodeCfg{"opencode", L"OpenCode", "default", "go-api", true};
    const std::vector<AiProviderConfig> cfgs = {codexCfg, opencodeCfg};

    const int64_t t0 = 100000;
    ProviderFetchResult okRes;
    okRes.status = AiQuotaStatus::Ok;
    okRes.snapshot.plan = L"Plus";
    okRes.snapshot.windows.push_back({AiWindowKind::Session5h, L"5ч", 20.0, t0 + 3600, 300, L""});
    reg.ApplyFetchResult(codexCfg, okRes, t0);

    // 401 на Codex: не обнуляет проценты, ставит AuthRequired + stale
    ProviderFetchResult authRes;
    authRes.status = AiQuotaStatus::AuthRequired;
    authRes.errorMessage = L"Требуется вход";
    reg.ApplyFetchResult(codexCfg, authRes, t0 + 60);
    auto snap1 = reg.BuildSnapshot(cfgs, t0 + 60, 1800, false);
    Expect(snap1.providers[0].status == AiQuotaStatus::AuthRequired, "401 sets AuthRequired");
    Expect(snap1.providers[0].windows.size() == 1 && snap1.providers[0].windows[0].RemainingPercent() == 80,
           "401 preserves previous percent");

    // 429 на OpenCode: уважает Retry-After даже при ручном обновлении
    ProviderFetchResult rlRes;
    rlRes.status = AiQuotaStatus::RateLimited;
    rlRes.retryAfterSec = 120;
    reg.ApplyFetchResult(opencodeCfg, rlRes, t0 + 60);
    Expect(!reg.ShouldPoll(opencodeCfg, t0 + 100, 300, true), "429 blocks even manual refresh before Retry-After");
    Expect(reg.ShouldPoll(opencodeCfg, t0 + 200, 300, true), "429 allows poll after Retry-After");

    // Сетевая ошибка на свежем снимке переводит в Stale и сохраняет данные
    reg.ApplyFetchResult(codexCfg, okRes, t0 + 300);
    ProviderFetchResult netErr;
    netErr.status = AiQuotaStatus::Error;
    netErr.errorMessage = L"Тайм-аут";
    reg.ApplyFetchResult(codexCfg, netErr, t0 + 400);
    auto snap2 = reg.BuildSnapshot(cfgs, t0 + 400, 1800, false);
    Expect(snap2.providers[0].status == AiQuotaStatus::Stale && snap2.providers[0].stale,
           "Network error keeps cached windows as Stale");

    // Сериализация/загрузка кэша
    const std::string cacheJson = SerializeQuotaCacheJson(reg);
    AiQuotaRegistry loadedReg;
    Expect(ParseQuotaCacheJson(cacheJson, loadedReg), "Parse serialized quota cache");
    auto snapLoaded = loadedReg.BuildSnapshot(cfgs, t0 + 400, 1800, false);
    Expect(snapLoaded.providers[0].windows.size() == 1 && snapLoaded.providers[0].windows[0].RemainingPercent() == 80,
           "Loaded cache preserves window percent");

    // Истечение staleAfterSec
    reg.ApplyFetchResult(codexCfg, okRes, t0 + 500);
    auto snapStale = reg.BuildSnapshot(cfgs, t0 + 500 + 2000, 1800, false);
    Expect(snapStale.providers[0].status == AiQuotaStatus::Stale && snapStale.providers[0].stale,
           "Becomes Stale after staleAfterSec");

    // PickCapsuleAiSummary: выбирает минимум, отличает AuthRequired без окон от 0%
    AiQuotaSnapshot capSnap;
    AiProviderSnapshot pA;
    pA.providerId = "codex";
    pA.status = AiQuotaStatus::Ok;
    pA.windows.push_back({AiWindowKind::Session5h, L"5ч", 82.0, 0, 300, L""}); // 18% rem
    AiProviderSnapshot pB;
    pB.providerId = "opencode";
    pB.status = AiQuotaStatus::Ok;
    pB.windows.push_back({AiWindowKind::Session5h, L"5ч", 40.0, 0, 300, L""}); // 60% rem
    capSnap.providers = {pA, pB};
    const CapsuleAiSummary sum = PickCapsuleAiSummary(capSnap);
    Expect(sum.visible && sum.remainingPercent == 18 && sum.isWarning, "PickCapsuleAiSummary picks lowest 18%");

    AiQuotaSnapshot authOnlySnap;
    AiProviderSnapshot pAuth;
    pAuth.providerId = "opencode";
    pAuth.status = AiQuotaStatus::AuthRequired;
    authOnlySnap.providers = {pAuth};
    const CapsuleAiSummary authSum = PickCapsuleAiSummary(authOnlySnap);
    Expect(authSum.visible && authSum.remainingPercent == -1 && authSum.status == AiQuotaStatus::AuthRequired,
           "AuthRequired without windows shows warning instead of 0%");

    // BuildCapsuleAiItems: Auto, single provider, both providers, and window modes (5h / Weekly / Both)
    AiQuotaSnapshot dualSnap;
    AiProviderSnapshot pCodex;
    pCodex.providerId = "codex";
    pCodex.status = AiQuotaStatus::Ok;
    pCodex.windows = {
        {AiWindowKind::Session5h, L"5ч", 37.0, 0, 300, L""},
        {AiWindowKind::Weekly, L"Неделя", 6.0, 0, 10080, L""}
    };
    AiProviderSnapshot pGemini;
    pGemini.providerId = "antigravity";
    pGemini.status = AiQuotaStatus::Ok;
    pGemini.windows = {
        {AiWindowKind::Session5h, L"5ч", 88.0, 0, 300, L""},
        {AiWindowKind::Weekly, L"Неделя", 59.0, 0, 10080, L""}
    };
    dualSnap.providers = {pCodex, pGemini};

    const auto autoItems = BuildCapsuleAiItems(dualSnap, "", CapsuleQuotaWindowMode::Session5h);
    Expect(autoItems.size() == 1 && autoItems[0].providerId == "antigravity" &&
               autoItems[0].primaryPercent == 12 && autoItems[0].secondaryPercent == -1,
           "BuildCapsuleAiItems auto picks lowest 5h provider (Gemini 12%)");

    const auto bothProv = BuildCapsuleAiItems(dualSnap, "both", CapsuleQuotaWindowMode::Session5h);
    Expect(bothProv.size() == 2 && bothProv[0].providerId == "codex" && bothProv[0].primaryPercent == 63 &&
               bothProv[1].providerId == "antigravity" && bothProv[1].primaryPercent == 12,
           "BuildCapsuleAiItems both returns Codex + Gemini");

    const auto bothWin = BuildCapsuleAiItems(dualSnap, "codex", CapsuleQuotaWindowMode::Both);
    Expect(bothWin.size() == 1 && bothWin[0].primaryPercent == 63 && bothWin[0].secondaryPercent == 94,
           "BuildCapsuleAiItems Both window mode includes 5h (63%) and Weekly (94%)");

    const auto weeklyOnly = BuildCapsuleAiItems(dualSnap, "antigravity", CapsuleQuotaWindowMode::Weekly);
    Expect(weeklyOnly.size() == 1 && weeklyOnly[0].primaryPercent == 41 && weeklyOnly[0].secondaryPercent == -1,
           "BuildCapsuleAiItems Weekly picks weekly window (41%)");
}

void TestConfigRoundTripAndDpapi() {
    UserConfig orig;
    orig.aiQuotasEnabled = true;
    orig.aiQuotasShowInCapsule = false;
    orig.aiQuotasShowInPopup = true;
    orig.aiQuotasPollMinutes = 10;
    orig.capsuleQuotaProvider = "both";
    orig.capsuleQuotaWindowMode = CapsuleQuotaWindowMode::Both;
    orig.capsule.cameraToggleButton = false;
    orig.capsule.cameraMode = CapsuleCameraMode::Always;
    orig.capsule.aiIconStyle = CapsuleAiIconStyle::MatchIconPack;
    orig.popup.cameraButton = false;
    orig.capsule.quickActions[0] = {CapsuleActionKind::Handy, L"Handy", L"C:\\Tools\\handy.exe", L"--toggle-transcription"};
    orig.capsule.quickActions[1] = {CapsuleActionKind::CustomCommand, L"Calc", L"calc.exe", L""};
    orig.aiProviders = {
        {"codex", L"Codex", "work", "app-server", true},
        {"opencode", L"OpenCode", "default", "local-sqlite", true}
    };

    const std::string json = SerializeConfigJson(orig);
    UserConfig loaded;
    Expect(ParseConfigJson(json, loaded), "Parse config with aiQuotas");
    Expect(loaded.aiQuotasEnabled == true, "aiQuotasEnabled");
    Expect(loaded.aiQuotasShowInCapsule == false, "aiQuotasShowInCapsule");
    Expect(loaded.aiQuotasShowInPopup == true, "aiQuotasShowInPopup");
    Expect(loaded.aiQuotasPollMinutes == 10, "aiQuotasPollMinutes");
    Expect(loaded.capsuleQuotaProvider == "both", "capsuleQuotaProvider round-trip");
    Expect(loaded.capsuleQuotaWindowMode == CapsuleQuotaWindowMode::Both, "capsuleQuotaWindowMode round-trip");
    Expect(loaded.capsule.cameraToggleButton == false &&
               loaded.capsule.cameraMode == CapsuleCameraMode::Always &&
               loaded.capsule.aiIconStyle == CapsuleAiIconStyle::MatchIconPack &&
               loaded.popup.cameraButton == false,
           "camera button and AI icon style settings round-trip");
    Expect(loaded.capsule.quickActions[0].kind == CapsuleActionKind::Handy &&
               loaded.capsule.quickActions[0].command == L"C:\\Tools\\handy.exe" &&
               loaded.capsule.quickActions[1].kind == CapsuleActionKind::CustomCommand &&
               loaded.capsule.quickActions[1].command == L"calc.exe",
           "capsule quickActions round-trip");
    Expect(loaded.aiProviders.size() == 2 && loaded.aiProviders[1].source == "local-sqlite", "aiProviders round-trip");

    // Обратная совместимость со старым config.json
    const std::string legacyJson = R"({"appearance":{"style":"win11_hybrid"},"placement":{"mode":"right_adaptive"}})";
    UserConfig legacyLoaded;
    Expect(ParseConfigJson(legacyJson, legacyLoaded), "Parse legacy config");
    Expect(legacyLoaded.aiQuotasEnabled && legacyLoaded.aiQuotasPollMinutes == 5 &&
               legacyLoaded.aiProviders.size() == 3,
           "Legacy config keeps AI defaults (3 providers, without claude)");

    // DPAPI round-trip на тестовой строке
    std::string blob;
    std::string plain;
    Expect(DpapiProtectUserSecret("dummy-test-value", blob), "DPAPI protect");
    Expect(!blob.empty() && blob != "dummy-test-value", "DPAPI output differs from plaintext");
    Expect(DpapiUnprotectUserSecret(blob, plain) && plain == "dummy-test-value", "DPAPI unprotect");
}

void TestClaudeHardBlock() {
    const auto defaults = DefaultAiProviders();
    Expect(defaults.size() == 3, "DefaultAiProviders has 3 providers (no claude)");
    for (const auto& p : defaults) {
        Expect(!IsBlockedAiProviderId(p.id), "Default provider is not blocked");
    }

    Expect(IsBlockedAiProviderId("claude"), "Block claude");
    Expect(IsBlockedAiProviderId("Claude"), "Block Claude case-insensitive");
    Expect(IsBlockedAiProviderId("anthropic"), "Block anthropic");
    Expect(IsBlockedAiProviderId("claude-code"), "Block claude-code");
    Expect(!IsBlockedAiProviderId("codex"), "Allow codex");
    Expect(!IsBlockedAiProviderId("opencode"), "Allow opencode");
    Expect(!IsBlockedAiProviderId("antigravity"), "Allow antigravity");

    Expect(IsBlockedAiHost(L"api.anthropic.com"), "Block api.anthropic.com");
    Expect(IsBlockedAiHost(L"anthropic.com."), "Block anthropic.com with trailing dot");
    Expect(IsBlockedAiHost(L"API.ANTHROPIC.COM"), "Block API.ANTHROPIC.COM");
    Expect(IsBlockedAiHost(L"claude.ai"), "Block claude.ai");
    Expect(IsBlockedAiHost(L"console.claude.ai"), "Block console.claude.ai");
    Expect(!IsBlockedAiHost(L"opencode.ai"), "Allow opencode.ai");
    Expect(!IsBlockedAiHost(L"chatgpt.com"), "Allow chatgpt.com");
    Expect(!IsBlockedAiHost(L"example.com"), "Allow example.com");

    Expect(IsBlockedAiExecutable(L"C:\\nvm4w\\nodejs\\claude.cmd"), "Block claude.cmd");
    Expect(IsBlockedAiExecutable(L"claude.exe"), "Block claude.exe");
    Expect(!IsBlockedAiExecutable(L"C:\\tools\\codex.exe"), "Allow codex.exe");
    Expect(!IsBlockedAiExecutable(L"agy.exe"), "Allow agy.exe");

    const std::string jsonWithClaude =
        R"({"aiProviders":[{"id":"claude","enabled":true,"label":"Claude"},{"id":"codex","enabled":true,"label":"Codex"}]})";
    UserConfig cfg;
    Expect(ParseConfigJson(jsonWithClaude, cfg), "Parse config filtering claude");
    Expect(cfg.aiProviders.size() == 1 && cfg.aiProviders[0].id == "codex",
           "ConfigStore strips blocked claude provider");
}

void TestConPtyAnsiAndIdlePause() {
    // 1. ANSI / VT100 escape stripping & CRLF normalization
    const std::string dirty =
        "\x1b]0;Console Title\x07\x1b[?25l\x1b[32m{\"ok\":true,\"name\":\"тест\"}\x1b[0m\r\n"
        "\x1b[1;1Hline2\x1b]2;ignored\x1b\\";
    const std::string clean = StripAnsiEscapeSequences(dirty);
    Expect(clean == "{\"ok\":true,\"name\":\"тест\"}\nline2",
           "StripAnsiEscapeSequences removes CSI/OSC/CRLF and preserves UTF-8 JSON");

    // 2. 1-hour idle pause decision logic
    Expect(!ShouldPauseAiPollingForIdle(kAiIdlePauseThresholdMs - 1, false),
           "Do not pause AI polling before 1 hour of idle");
    Expect(ShouldPauseAiPollingForIdle(kAiIdlePauseThresholdMs, false),
           "Pause AI polling at >= 1 hour idle when popup is closed");
    Expect(!ShouldPauseAiPollingForIdle(kAiIdlePauseThresholdMs * 2, true),
           "Never pause AI polling while popup is open");

    // 3. Real ConPTY subprocess execution without flashing a visible console window
    std::atomic<bool> stop{false};
    std::string stdoutStr;
    DWORD exitCode = 99;
    Expect(!RunCommandCaptureStdout(L"claude.exe", L"--version", 2000, stop, stdoutStr, exitCode),
           "SubprocessRunner refuses blocked claude executable");

    wchar_t comSpec[MAX_PATH]{};
    const DWORD csLen = GetEnvironmentVariableW(L"ComSpec", comSpec, MAX_PATH);
    if (csLen > 0 && csLen < MAX_PATH) {
        const bool ran = RunCommandCaptureStdout(
            comSpec, L"/c echo tamado_conpty_ok:%AGY_CLI_DISABLE_AUTO_UPDATE%", 5000, stop, stdoutStr, exitCode);
        Expect(ran && exitCode == 0 && stdoutStr.find("tamado_conpty_ok:true") != std::string::npos,
               "ConPTY subprocess runs cleanly, strips ANSI, and sets AGY_CLI_DISABLE_AUTO_UPDATE=true");
        Expect(stdoutStr.find('\x1b') == std::string::npos,
               "ConPTY captured output contains zero residual ANSI escape characters");
    }
}

void TestAiCliDiscoveryAndSetup() {
    // 1. Whitelisted PowerShell setup/login command builder
    const std::wstring agyInstall = BuildAiCliSetupPowerShellScript("antigravity", L"", true);
    Expect(agyInstall.find(L"https://antigravity.google/cli/install.ps1") != std::wstring::npos &&
               agyInstall.find(L"agy.exe") != std::wstring::npos,
           "Antigravity install script uses official antigravity.google URL");

    const std::wstring agyLogin = BuildAiCliSetupPowerShellScript("antigravity", L"C:\\User's App\\agy.exe", false);
    Expect(agyLogin.find(L"install.ps1") == std::wstring::npos &&
               agyLogin.find(L"& 'C:\\User''s App\\agy.exe'") != std::wstring::npos,
           "Antigravity login script escapes single quotes and launches agy directly");

    const std::wstring codexInstall = BuildAiCliSetupPowerShellScript("codex", L"", true);
    Expect(codexInstall.find(L"https://chatgpt.com/codex/install.ps1") != std::wstring::npos &&
               codexInstall.find(L"login") != std::wstring::npos,
           "Codex install script uses official chatgpt.com URL and runs login");

    const std::wstring codexLogin = BuildAiCliSetupPowerShellScript("codex", L"C:\\Tools\\codex.exe", false);
    Expect(codexLogin.find(L"& 'C:\\Tools\\codex.exe' login") != std::wstring::npos,
           "Codex login script launches codex login directly");

    Expect(BuildAiCliSetupPowerShellScript("claude", L"", true).empty(),
           "Setup builder strictly blocks claude provider");
    Expect(BuildAiCliSetupPowerShellScript("anthropic", L"", true).empty(),
           "Setup builder strictly blocks anthropic provider");
    Expect(BuildAiCliSetupPowerShellScript("unknown_tool", L"", true).empty(),
           "Setup builder rejects unknown non-whitelisted providers");
    Expect(BuildAiCliSetupPowerShellScript("codex", L"C:\\evil\\claude.exe", false).empty(),
           "Setup builder rejects blocked executable path");

    // 2. Discovery of bundled codex.exe inside VS Code / Cursor extension folders (picks newest version)
    namespace fs = std::filesystem;
    const fs::path tempRoot = fs::temp_directory_path() / L"tamado_codex_ext_test";
    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    const fs::path oldBin = tempRoot / L"openai.chatgpt-0.4.1-win32-x64" / L"bin" / L"windows-x86_64" / L"codex.exe";
    const fs::path newBin = tempRoot / L"openai.chatgpt-0.5.2-win32-x64" / L"bin" / L"windows-x86_64" / L"codex.exe";
    fs::create_directories(oldBin.parent_path(), ec);
    fs::create_directories(newBin.parent_path(), ec);
    {
        std::ofstream f1(oldBin, std::ios::binary);
        f1 << "stub";
        std::ofstream f2(newBin, std::ios::binary);
        f2 << "stub";
    }
    const std::wstring found = FindCodexInExtensionsRoot(tempRoot.wstring());
    Expect(found == newBin.wstring(),
           "FindCodexInExtensionsRoot finds newest VS Code extension bundled codex.exe");
    fs::remove_all(tempRoot, ec);
}

} // namespace

int main() {
    TestMiniJson();
    TestDatesAndFormatting();
    TestProviderParsers();
    TestRegistryLifecycleAndCache();
    TestConfigRoundTripAndDpapi();
    TestClaudeHardBlock();
    TestConPtyAnsiAndIdlePause();
    TestAiCliDiscoveryAndSetup();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All Stage4AiQuotaTests passed.\n";
    return 0;
}
