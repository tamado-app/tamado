#include "ai/AiQuotaLogic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "ai/MiniJson.h"
#include "app/I18n.h"

namespace tamado {

namespace {

// Алгоритм Ховарда Хиннанта: количество дней от 1970-01-01 до заданной даты UTC.
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool ParseTwoDigits(const char* p, int& out) {
    if (!std::isdigit(static_cast<unsigned char>(p[0])) ||
        !std::isdigit(static_cast<unsigned char>(p[1]))) {
        return false;
    }
    out = (p[0] - '0') * 10 + (p[1] - '0');
    return true;
}

bool ParseFourDigits(const char* p, int& out) {
    int hi = 0;
    int lo = 0;
    if (!ParseTwoDigits(p, hi) || !ParseTwoDigits(p + 2, lo)) return false;
    out = hi * 100 + lo;
    return true;
}

std::wstring FormatPlanTitle(const std::string& raw) {
    if (raw.empty()) return {};
    std::string lower = raw;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (lower == "plus") return L"Plus";
    if (lower == "pro") return L"Pro";
    if (lower == "team") return L"Team";
    if (lower == "enterprise") return L"Enterprise";
    if (lower == "max") return L"Max";
    if (lower == "free") return L"Free";
    if (lower == "go") return L"Go";
    std::wstring w = Utf8ToWide(raw);
    if (!w.empty()) {
        w[0] = static_cast<wchar_t>(towupper(w[0]));
    }
    return w;
}

std::pair<AiWindowKind, std::wstring> WindowMetaFromDuration(int mins) {
    if (mins <= 0) return {AiWindowKind::Custom, Tr("ai.window.limit")};
    if (mins <= 360) {
        const int hrs = std::max(1, (mins + 30) / 60);
        return {AiWindowKind::Session5h, std::to_wstring(hrs) + Tr("unit.hour_short")};
    }
    if (mins >= 8640 && mins <= 11520) {
        return {AiWindowKind::Weekly, Tr("ai.window.weekly")};
    }
    if (mins >= 40000) {
        return {AiWindowKind::Monthly, Tr("ai.window.monthly")};
    }
    if (mins >= 1440) {
        return {AiWindowKind::Custom, std::to_wstring(mins / 1440) + Tr("unit.day_short")};
    }
    return {AiWindowKind::Custom, std::to_wstring(mins / 60) + Tr("unit.hour_short")};
}

int64_t ParseResetValue(const JsonValue* v) {
    if (!v || v->IsNull()) return 0;
    if (v->IsNumber()) {
        const int64_t raw = v->AsInt64(0);
        // Если пришло в миллисекундах
        if (raw > 100000000000LL) return raw / 1000;
        return raw;
    }
    if (v->IsString()) {
        int64_t ts = 0;
        if (ParseIso8601UtcToUnixSec(v->AsString(), ts)) return ts;
    }
    return 0;
}

std::wstring FormatCurrencyAmount(double val, const std::string& currency) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.2f", val);
    if (currency.empty() || currency == "USD" || currency == "usd" || currency == "$") {
        return std::wstring(L"$") + buf;
    }
    return std::wstring(buf) + L" " + Utf8ToWide(currency);
}

std::wstring ShortProviderTag(const std::string& providerId) {
    if (providerId == "codex") return L"Codex";
    if (providerId == "opencode") return L"OpenCode";
    if (providerId == "antigravity") return L"Gemini";
    return L"AI";
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(towlower(c));
    }
    return s;
}

bool EndsWithDomain(const std::wstring& host, const wchar_t* domain) {
    const std::wstring dom(domain);
    if (host == dom) return true;
    const std::wstring suffix = L"." + dom;
    return host.size() > suffix.size() &&
           host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

const char* StatusToWire(AiQuotaStatus s) {
    switch (s) {
    case AiQuotaStatus::Ok: return "ok";
    case AiQuotaStatus::Stale: return "stale";
    case AiQuotaStatus::AuthRequired: return "auth_required";
    case AiQuotaStatus::RateLimited: return "rate_limited";
    case AiQuotaStatus::Unavailable: return "unavailable";
    case AiQuotaStatus::Error: return "error";
    case AiQuotaStatus::Loading:
    default: return "loading";
    }
}

AiQuotaStatus WireToStatus(const std::string& s) {
    if (s == "ok") return AiQuotaStatus::Ok;
    if (s == "stale") return AiQuotaStatus::Stale;
    if (s == "auth_required") return AiQuotaStatus::AuthRequired;
    if (s == "rate_limited") return AiQuotaStatus::RateLimited;
    if (s == "unavailable") return AiQuotaStatus::Unavailable;
    if (s == "error") return AiQuotaStatus::Error;
    return AiQuotaStatus::Loading;
}

const char* WindowKindToWire(AiWindowKind k) {
    switch (k) {
    case AiWindowKind::Session5h: return "session_5h";
    case AiWindowKind::Weekly: return "weekly";
    case AiWindowKind::Monthly: return "monthly";
    case AiWindowKind::ModelQuota: return "model_quota";
    case AiWindowKind::CreditsPayg: return "credits_payg";
    case AiWindowKind::Custom:
    default: return "custom";
    }
}

AiWindowKind WireToWindowKind(const std::string& s) {
    if (s == "session_5h") return AiWindowKind::Session5h;
    if (s == "weekly") return AiWindowKind::Weekly;
    if (s == "monthly") return AiWindowKind::Monthly;
    if (s == "model_quota") return AiWindowKind::ModelQuota;
    if (s == "credits_payg") return AiWindowKind::CreditsPayg;
    return AiWindowKind::Custom;
}

} // namespace

bool ParseIso8601UtcToUnixSec(const std::string& iso, int64_t& outUnixSec) {
    if (iso.size() < 19) return false;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!ParseFourDigits(iso.c_str(), year)) return false;
    if (iso[4] != '-' || !ParseTwoDigits(iso.c_str() + 5, month)) return false;
    if (iso[7] != '-' || !ParseTwoDigits(iso.c_str() + 8, day)) return false;
    if ((iso[10] != 'T' && iso[10] != 't' && iso[10] != ' ') ||
        !ParseTwoDigits(iso.c_str() + 11, hour)) return false;
    if (iso[13] != ':' || !ParseTwoDigits(iso.c_str() + 14, minute)) return false;
    if (iso[16] != ':' || !ParseTwoDigits(iso.c_str() + 17, second)) return false;

    if (month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) {
        return false;
    }

    size_t pos = 19;
    if (pos < iso.size() && iso[pos] == '.') {
        ++pos;
        while (pos < iso.size() && std::isdigit(static_cast<unsigned char>(iso[pos]))) {
            ++pos;
        }
    }

    int tzOffsetSec = 0;
    if (pos < iso.size()) {
        const char tz = iso[pos];
        if (tz == 'Z' || tz == 'z') {
            ++pos;
        } else if (tz == '+' || tz == '-') {
            const int sign = (tz == '+') ? 1 : -1;
            ++pos;
            int tzH = 0, tzM = 0;
            if (pos + 2 > iso.size() || !ParseTwoDigits(iso.c_str() + pos, tzH)) return false;
            pos += 2;
            if (pos < iso.size() && iso[pos] == ':') ++pos;
            if (pos + 2 <= iso.size() && std::isdigit(static_cast<unsigned char>(iso[pos]))) {
                if (!ParseTwoDigits(iso.c_str() + pos, tzM)) return false;
            }
            tzOffsetSec = sign * (tzH * 3600 + tzM * 60);
        } else {
            return false;
        }
    }

    const int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const int64_t secOfDay = static_cast<int64_t>(hour) * 3600 + static_cast<int64_t>(minute) * 60 + second;
    outUnixSec = days * 86400 + secOfDay - tzOffsetSec;
    return true;
}

std::wstring FormatResetCountdown(int64_t resetAtUnixSec, int64_t nowUnixSec) {
    if (resetAtUnixSec <= 0 || nowUnixSec <= 0 || resetAtUnixSec <= nowUnixSec) {
        return L"";
    }
    const int64_t diff = resetAtUnixSec - nowUnixSec;
    if (diff < 60) return Tr("unit.less_than_min");
    const int64_t totalMin = diff / 60;
    const int64_t days = totalMin / (60 * 24);
    const int64_t hours = (totalMin / 60) % 24;
    const int64_t mins = totalMin % 60;
    if (days > 0) {
        return std::to_wstring(days) + Tr("unit.day_short") + L" " + std::to_wstring(hours) + Tr("unit.hour_short");
    }
    if (hours > 0) {
        return std::to_wstring(hours) + Tr("unit.hour_short") + L" " + std::to_wstring(mins) + Tr("unit.min_short");
    }
    return std::to_wstring(mins) + Tr("unit.min_short");
}

std::wstring FormatResetExactTime(int64_t resetAtUnixSec, int64_t nowUnixSec) {
    if (resetAtUnixSec <= 0 || nowUnixSec <= 0 || resetAtUnixSec <= nowUnixSec) {
        return L"";
    }
    const time_t tReset = static_cast<time_t>(resetAtUnixSec);
    const time_t tNow = static_cast<time_t>(nowUnixSec);
    std::tm tmReset{};
    std::tm tmNow{};
    if (localtime_s(&tmReset, &tReset) != 0 || localtime_s(&tmNow, &tNow) != 0) {
        return FormatResetCountdown(resetAtUnixSec, nowUnixSec);
    }

    wchar_t hhmm[16]{};
    swprintf_s(hhmm, L"%02d:%02d", tmReset.tm_hour, tmReset.tm_min);

    if (tmReset.tm_year == tmNow.tm_year && tmReset.tm_yday == tmNow.tm_yday) {
        return TrFmt("ai.reset.today", {{"time", hhmm}});
    }

    const time_t tTomorrow = tNow + 86400;
    std::tm tmTomorrow{};
    if (localtime_s(&tmTomorrow, &tTomorrow) == 0 &&
        tmReset.tm_year == tmTomorrow.tm_year && tmReset.tm_yday == tmTomorrow.tm_yday) {
        return TrFmt("ai.reset.tomorrow", {{"time", hhmm}});
    }

    static constexpr const char* kDayKeys[] = {
        "ai.weekday.0", "ai.weekday.1", "ai.weekday.2", "ai.weekday.3",
        "ai.weekday.4", "ai.weekday.5", "ai.weekday.6"
    };
    const int wday = (tmReset.tm_wday >= 0 && tmReset.tm_wday < 7) ? tmReset.tm_wday : 0;
    return Tr(kDayKeys[wday]) + L" " + hhmm;
}

std::wstring FormatQuotaAge(int64_t asOfUnixSec, int64_t nowUnixSec) {
    if (asOfUnixSec <= 0 || nowUnixSec <= 0) return Tr("ai.age.no_data");
    const int64_t diff = std::max<int64_t>(0, nowUnixSec - asOfUnixSec);
    if (diff < 60) return Tr("ai.age.just_now");
    if (diff < 3600) return TrFmt("ai.age.min_ago", {{"count", std::to_wstring(diff / 60)}});
    if (diff < 86400) return TrFmt("ai.age.hour_ago", {{"count", std::to_wstring(diff / 3600)}});
    return TrFmt("ai.age.day_ago", {{"count", std::to_wstring(diff / 86400)}});
}

std::wstring FormatQuotaStatus(AiQuotaStatus status) {
    switch (status) {
    case AiQuotaStatus::Ok: return Tr("ai.status.ok");
    case AiQuotaStatus::Stale: return Tr("ai.status.stale");
    case AiQuotaStatus::AuthRequired: return Tr("ai.status.auth_required");
    case AiQuotaStatus::RateLimited: return Tr("ai.status.rate_limited");
    case AiQuotaStatus::Unavailable: return Tr("ai.status.unavailable");
    case AiQuotaStatus::Error: return Tr("ai.status.error");
    case AiQuotaStatus::Loading:
    default: return Tr("ai.status.loading");
    }
}

bool IsBlockedAiProviderId(const std::string& providerId) {
    const std::string lower = ToLowerAscii(providerId);
    return lower == "claude" ||
           lower == "claude-code" ||
           lower == "claude_code" ||
           lower == "anthropic";
}

bool IsBlockedAiHost(const std::wstring& host) {
    std::wstring lower = ToLowerWide(host);
    while (!lower.empty() && lower.back() == L'.') {
        lower.pop_back();
    }
    if (lower.empty()) return false;
    return EndsWithDomain(lower, L"anthropic.com") ||
           EndsWithDomain(lower, L"claude.ai");
}

bool IsBlockedAiExecutable(const std::wstring& exePath) {
    if (exePath.empty()) return false;
    const size_t slash = exePath.find_last_of(L"\\/");
    const std::wstring base = ToLowerWide((slash == std::wstring::npos) ? exePath : exePath.substr(slash + 1));
    return base.find(L"claude") != std::wstring::npos;
}

std::string StripAnsiEscapeSequences(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    const size_t n = input.size();
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == 0x1B) { // ESC
            if (i + 1 >= n) break;
            const unsigned char next = static_cast<unsigned char>(input[i + 1]);
            if (next == '[') {
                // CSI sequence: ESC [ [0x30-0x3F]* [0x20-0x2F]* [0x40-0x7E]
                i += 2;
                while (i < n) {
                    const unsigned char ch = static_cast<unsigned char>(input[i]);
                    if (ch >= 0x40 && ch <= 0x7E) break;
                    ++i;
                }
                continue;
            }
            if (next == ']') {
                // OSC sequence: ESC ] ... (BEL or ST = ESC \)
                i += 2;
                while (i < n) {
                    const unsigned char ch = static_cast<unsigned char>(input[i]);
                    if (ch == 0x07) break;
                    if (ch == 0x1B && i + 1 < n && input[i + 1] == '\\') {
                        ++i;
                        break;
                    }
                    ++i;
                }
                continue;
            }
            if (next == 'P' || next == '_' || next == '^' || next == 'X') {
                // DCS / APC / PM / SOS string terminated by ST (ESC \)
                i += 2;
                while (i < n) {
                    if (input[i] == 0x1B && i + 1 < n && input[i + 1] == '\\') {
                        ++i;
                        break;
                    }
                    ++i;
                }
                continue;
            }
            if (next >= 0x20 && next <= 0x2F) {
                // nF escape sequence (e.g. charset designation ESC ( B)
                i += 2;
                while (i < n && static_cast<unsigned char>(input[i]) >= 0x20 &&
                       static_cast<unsigned char>(input[i]) <= 0x2F) {
                    ++i;
                }
                continue;
            }
            // Single-byte Fe/Fp/Fs escape (e.g. ESC =, ESC >, ESC c)
            ++i;
            continue;
        }
        if (c == '\r') {
            if (i + 1 < n && input[i + 1] == '\n') {
                continue; // Normalize CRLF -> LF
            }
            continue; // Strip stray carriage returns from ConPTY cursor rewrites
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

bool ParseCodexRateLimitsJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err) {
    JsonValue root;
    std::string jsonErr;
    if (!ParseJson(jsonText, root, &jsonErr)) {
        if (err) *err = Tr("ai.err.codex_json");
        return false;
    }

    if (const JsonValue* rpcErr = root.Get("error"); rpcErr && !rpcErr->IsNull()) {
        std::string msg = "RPC error";
        if (const JsonValue* m = rpcErr->Get("message")) {
            msg = m->AsString(msg);
        }
        if (err) *err = Utf8ToWide(msg);
        return false;
    }

    const JsonValue* result = root.Get("result");
    const JsonValue* scope = result ? result : &root;

    const JsonValue* limits = nullptr;
    if (const JsonValue* byId = scope->Get("rateLimitsByLimitId"); byId && byId->IsObject()) {
        limits = byId->Get("codex");
        if (!limits && !byId->ObjectItems().empty()) {
            limits = &byId->ObjectItems().begin()->second;
        }
    }
    if (!limits) {
        limits = scope->Get("rateLimits");
    }

    if (limits && limits->IsObject()) {
        out.windows.clear();
        const JsonValue* planVal = limits->Get("planType");
        if (!planVal) planVal = scope->Get("planType");
        if (planVal && planVal->IsString()) {
            out.plan = FormatPlanTitle(planVal->AsString());
        }

        auto addCodexWin = [&](const JsonValue* wObj) {
            if (!wObj || !wObj->IsObject()) return;
            const JsonValue* usedV = wObj->Get("usedPercent");
            if (!usedV || !usedV->IsNumber()) return;
            const int mins = wObj->Get("windowDurationMins") ? wObj->Get("windowDurationMins")->AsInt(0) : 0;
            const auto [kind, label] = WindowMetaFromDuration(mins);
            AiQuotaWindow w;
            w.kind = kind;
            w.label = label;
            w.usedPercent = std::clamp(usedV->AsDouble(0.0), 0.0, 100.0);
            w.windowDurationMins = mins;
            w.resetAtUnixSec = ParseResetValue(wObj->Get("resetsAt"));
            out.windows.push_back(std::move(w));
        };

        addCodexWin(limits->Get("primary"));
        addCodexWin(limits->Get("secondary"));
        if (!out.windows.empty()) {
            out.confidence = AiQuotaConfidence::Reported;
            return true;
        }
    }

    // Резервный формат: chatgpt.com/backend-api/wham/usage
    if (const JsonValue* rateLimit = scope->Get("rate_limit"); rateLimit && rateLimit->IsObject()) {
        out.windows.clear();
        if (const JsonValue* planV = scope->Get("plan_type"); planV && planV->IsString()) {
            out.plan = FormatPlanTitle(planV->AsString());
        }
        auto addWhamWin = [&](const JsonValue* wObj) {
            if (!wObj || !wObj->IsObject()) return;
            const JsonValue* usedV = wObj->Get("used_percent");
            if (!usedV || !usedV->IsNumber()) return;
            const int secs = wObj->Get("limit_window_seconds") ? wObj->Get("limit_window_seconds")->AsInt(0) : 0;
            const int mins = secs > 0 ? (secs / 60) : 0;
            const auto [kind, label] = WindowMetaFromDuration(mins);
            AiQuotaWindow w;
            w.kind = kind;
            w.label = label;
            w.usedPercent = std::clamp(usedV->AsDouble(0.0), 0.0, 100.0);
            w.windowDurationMins = mins;
            w.resetAtUnixSec = ParseResetValue(wObj->Get("reset_at"));
            out.windows.push_back(std::move(w));
        };
        addWhamWin(rateLimit->Get("primary_window"));
        addWhamWin(rateLimit->Get("secondary_window"));
        if (!out.windows.empty()) {
            out.confidence = AiQuotaConfidence::Reported;
            return true;
        }
    }

    if (err) *err = Tr("ai.err.codex_no_windows");
    return false;
}

std::string ExtractOpenCodeKeyFromAuthJson(const std::string& jsonText) {
    JsonValue root;
    if (!ParseJson(jsonText, root) || !root.IsObject()) return {};
    for (const char* id : {"opencode-go", "opencode"}) {
        const JsonValue* entry = root.Get(id);
        if (!entry || !entry->IsObject()) continue;
        const JsonValue* type = entry->Get("type");
        const JsonValue* key = entry->Get("key");
        if (!type || !type->IsString() || type->AsString() != "api") continue;
        if (!key || !key->IsString() || key->AsString().empty() || IsForeignAiKey(key->AsString())) continue;
        return key->AsString();
    }
    return {};
}

bool IsForeignAiKey(const std::string& key) {
    return key.starts_with("sk-ant-");
}

std::string NormalizeOpenCodeSource(const std::string& source) {
    return source == "local-sqlite" ? source : std::string("go-api");
}

bool ParseOpenCodeGoUsageJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err) {
    JsonValue root;
    if (!ParseJson(jsonText, root)) {
        if (err) *err = Tr("ai.err.opencode_go_json");
        return false;
    }
    const JsonValue* usage = root.Get("usage");
    const JsonValue* scope = (usage && usage->IsObject()) ? usage : &root;
    out.windows.clear();

    auto addGoWin = [&](const char* key, AiWindowKind kind, std::wstring label, int mins) {
        const JsonValue* obj = scope->Get(key);
        if (!obj || !obj->IsObject()) return;
        const JsonValue* pct = obj->Get("percent");
        if (!pct) pct = obj->Get("usedPercent");
        if (!pct || !pct->IsNumber()) return;
        AiQuotaWindow w;
        w.kind = kind;
        w.label = std::move(label);
        w.usedPercent = std::clamp(pct->AsDouble(0.0), 0.0, 100.0);
        w.windowDurationMins = mins;
        w.resetAtUnixSec = ParseResetValue(obj->Get("resetsAt"));
        if (w.resetAtUnixSec == 0) {
            w.resetAtUnixSec = ParseResetValue(obj->Get("resetAt"));
        }
        out.windows.push_back(std::move(w));
    };

    addGoWin("rolling", AiWindowKind::Session5h, Tr("unit.5h_short"), 300);
    addGoWin("weekly", AiWindowKind::Weekly, Tr("ai.window.weekly"), 10080);
    addGoWin("monthly", AiWindowKind::Monthly, Tr("ai.window.monthly"), 43200);

    if (out.windows.empty()) {
        if (err) *err = Tr("ai.err.opencode_go_no_windows");
        return false;
    }
    out.plan = L"Go";
    out.confidence = AiQuotaConfidence::Reported;
    return true;
}

bool ParseOpenCodeZenPaygJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err) {
    JsonValue root;
    if (!ParseJson(jsonText, root)) {
        if (err) *err = Tr("ai.err.opencode_zen_json");
        return false;
    }

    const JsonValue* scope = root.Get("usage");
    if (!scope || !scope->IsObject()) scope = root.Get("billing");
    if (!scope || !scope->IsObject()) scope = &root;

    std::string currency = "USD";
    if (const JsonValue* curV = scope->Get("currency"); curV && curV->IsString()) {
        currency = curV->AsString("USD");
    }

    out.windows.clear();
    const JsonValue* balanceV = scope->Get("balance");
    if (!balanceV) balanceV = scope->Get("remaining");
    if (!balanceV) balanceV = scope->Get("credits");
    const JsonValue* usedV = scope->Get("used");
    if (!usedV) usedV = scope->Get("spend");

    if (balanceV && balanceV->IsNumber()) {
        AiQuotaWindow w;
        w.kind = AiWindowKind::CreditsPayg;
        w.label = Tr("ai.window.balance");
        w.usedPercent = -1.0;
        w.valueText = FormatCurrencyAmount(balanceV->AsDouble(0.0), currency);
        out.windows.push_back(std::move(w));
    }
    if (usedV && usedV->IsNumber()) {
        AiQuotaWindow w;
        w.kind = AiWindowKind::CreditsPayg;
        w.label = Tr("ai.window.spend");
        w.usedPercent = -1.0;
        w.valueText = FormatCurrencyAmount(usedV->AsDouble(0.0), currency);
        out.windows.push_back(std::move(w));
    }

    if (out.windows.empty()) {
        if (err) *err = Tr("ai.err.opencode_zen_no_balance");
        return false;
    }
    out.plan = L"Zen PAYG";
    out.confidence = AiQuotaConfidence::Reported;
    return true;
}

bool ParseAntigravityQuotaJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err) {
    JsonValue root;
    if (!ParseJson(jsonText, root)) {
        if (err) *err = Tr("ai.err.antigravity_json");
        return false;
    }

    const auto* command = root.Get("command");
    const auto* data = command ? command->Get("data") : nullptr;
    const auto* legacy = root.Get("response");
    const auto* groups = data ? data->Get("groups") : (legacy && legacy->IsObject() ? legacy : &root)->Get("groups");
    if (!groups || !groups->IsArray()) {
        if (err) *err = Tr("ai.err.antigravity_no_groups");
        return false;
    }

    AiQuotaWindow session{AiWindowKind::Session5h, Tr("unit.5h_short"), -1.0, 0, 300, {}};
    AiQuotaWindow weekly{AiWindowKind::Weekly, Tr("ai.window.weekly"), -1.0, 0, 10080, {}};
    AiQuotaWindow aggregate{AiWindowKind::ModelQuota, L"Gemini", -1.0, 0, 0, {}};
    for (const auto& group : groups->ArrayItems()) {
        const auto* name = group.Get(data ? "name" : "displayName");
        const auto groupName = name ? ToLowerAscii(name->AsString()) : std::string{};
        if (groupName != "gemini models" && groupName != "gemini") continue;

        const auto* buckets = group.Get("buckets");
        if (!buckets || !buckets->IsArray()) continue;
        for (const auto& bucket : buckets->ArrayItems()) {
            const auto* remaining = bucket.Get(data ? "remaining_fraction" : "remainingFraction");
            if (!remaining || !remaining->IsNumber()) continue;
            const double fraction = remaining->AsDouble(-1);
            if (!std::isfinite(fraction) || fraction < 0.0 || fraction > 1.0) continue;

            auto* target = &aggregate;
            if (data) {
                const auto* id = bucket.Get("id");
                const auto bucketId = id ? id->AsString() : std::string{};
                if (bucketId == "gemini-5h") target = &session;
                else if (bucketId == "gemini-weekly") target = &weekly;
                else continue;
            }
            const double used = (1.0 - fraction) * 100.0;
            if (used > target->usedPercent) {
                target->usedPercent = used;
                target->resetAtUnixSec = ParseResetValue(bucket.Get(data ? "reset_time" : "resetTime"));
            }
        }
    }

    std::vector<AiQuotaWindow> windows;
    for (auto* window : {&session, &weekly, &aggregate}) {
        if (window->usedPercent >= 0.0) windows.push_back(std::move(*window));
    }
    if (windows.empty()) {
        if (err) *err = Tr("ai.err.gemini_not_found");
        return false;
    }
    out.windows = std::move(windows);
    out.confidence = AiQuotaConfidence::Reported;
    return true;
}

CapsuleAiSummary PickCapsuleAiSummary(const AiQuotaSnapshot& snap) {
    CapsuleAiSummary bestNumeric;
    CapsuleAiSummary bestProblem;

    for (const auto& p : snap.providers) {
        if (p.status == AiQuotaStatus::Unavailable) continue;

        int minRem = 999;
        const AiQuotaWindow* selected = nullptr;
        for (const auto& w : p.windows) {
            const int rem = w.RemainingPercent();
            if (rem >= 0 && rem < minRem) {
                minRem = rem;
                selected = &w;
            }
        }

        if (minRem <= 100) {
            if (!bestNumeric.visible || minRem < bestNumeric.remainingPercent) {
                bestNumeric.visible = true;
                bestNumeric.providerId = p.providerId;
                bestNumeric.shortLabel = ShortProviderTag(p.providerId);
                bestNumeric.targetId = Utf8ToWide(p.providerId + ":" + p.accountId + ":") +
                    std::to_wstring(static_cast<int>(selected->kind));
                bestNumeric.windowLabel = selected->kind == AiWindowKind::Session5h ? Tr("unit.5h_short") :
                    selected->kind == AiWindowKind::Weekly ? Tr("unit.7d_short") : selected->label;
                bestNumeric.remainingPercent = minRem;
                bestNumeric.status = p.status;
                bestNumeric.stale = p.stale || (p.status == AiQuotaStatus::Stale);
                bestNumeric.isCritical = (minRem <= 10);
                bestNumeric.isWarning = (!bestNumeric.isCritical && minRem <= 25);
            }
        } else if (p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited) {
            if (!bestProblem.visible) {
                bestProblem.visible = true;
                bestProblem.providerId = p.providerId;
                bestProblem.shortLabel = ShortProviderTag(p.providerId);
                bestProblem.targetId = Utf8ToWide(p.providerId + ":" + p.accountId);
                bestProblem.remainingPercent = -1;
                bestProblem.status = p.status;
                bestProblem.stale = p.stale;
                bestProblem.isWarning = true;
            }
        }
    }

    if (bestNumeric.visible) return bestNumeric;
    return bestProblem;
}

bool ShouldShowAiQuotaBlock(const AiQuotaSnapshot& snap, bool anySupportedCliInstalled, bool userOptedIn) {
    if (userOptedIn || anySupportedCliInstalled) return true;
    return std::any_of(snap.providers.begin(), snap.providers.end(),
                       [](const AiProviderSnapshot& p) { return !p.windows.empty(); });
}

std::vector<CapsuleAiItem> BuildCapsuleAiItems(
    const AiQuotaSnapshot& snap,
    const std::string& providerMode,
    CapsuleQuotaWindowMode windowMode) {
    auto findWindow = [](const AiProviderSnapshot& p, AiWindowKind kind) -> const AiQuotaWindow* {
        for (const auto& w : p.windows) {
            if (w.kind == kind && w.RemainingPercent() >= 0) return &w;
        }
        return nullptr;
    };
    auto findLowestWindow = [](const AiProviderSnapshot& p) -> const AiQuotaWindow* {
        const AiQuotaWindow* best = nullptr;
        int minRem = 999;
        for (const auto& w : p.windows) {
            const int rem = w.RemainingPercent();
            if (rem >= 0 && rem < minRem) {
                minRem = rem;
                best = &w;
            }
        }
        return best;
    };
    auto winLabel = [](const AiQuotaWindow* w) -> std::wstring {
        if (!w) return {};
        if (w->kind == AiWindowKind::Session5h) return Tr("unit.5h_short");
        if (w->kind == AiWindowKind::Weekly) return Tr("unit.week_short");
        return w->label;
    };
    auto makeItem = [&](const AiProviderSnapshot& p, bool& hasNumeric) -> CapsuleAiItem {
        CapsuleAiItem item;
        item.providerId = p.providerId;
        item.label = ShortProviderTag(p.providerId);
        item.status = p.status;
        item.stale = p.stale || (p.status == AiQuotaStatus::Stale);
        hasNumeric = false;

        const AiQuotaWindow* w5h = findWindow(p, AiWindowKind::Session5h);
        const AiQuotaWindow* wWk = findWindow(p, AiWindowKind::Weekly);
        const AiQuotaWindow* primary = nullptr;
        const AiQuotaWindow* secondary = nullptr;

        if (windowMode == CapsuleQuotaWindowMode::Session5h) {
            primary = w5h ? w5h : findLowestWindow(p);
        } else if (windowMode == CapsuleQuotaWindowMode::Weekly) {
            primary = wWk ? wWk : findLowestWindow(p);
        } else {
            primary = w5h ? w5h : findLowestWindow(p);
            if (wWk && wWk != primary) {
                secondary = wWk;
            }
        }

        if (primary && primary->RemainingPercent() >= 0) {
            hasNumeric = true;
            item.primaryPercent = primary->RemainingPercent();
            item.primaryWindowLabel = winLabel(primary);
            item.targetId = Utf8ToWide(p.providerId + ":" + p.accountId + ":") +
                std::to_wstring(static_cast<int>(primary->kind));
            int worst = item.primaryPercent;
            if (secondary && secondary->RemainingPercent() >= 0) {
                item.secondaryPercent = secondary->RemainingPercent();
                item.secondaryWindowLabel = winLabel(secondary);
                worst = std::min(worst, item.secondaryPercent);
            }
            item.isCritical = (worst <= 10);
            item.isWarning = (!item.isCritical && worst <= 25);
        } else if (p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited) {
            item.targetId = Utf8ToWide(p.providerId + ":" + p.accountId);
            item.isWarning = true;
        }
        return item;
    };

    std::vector<CapsuleAiItem> items;
    if (providerMode == "both") {
        // Show up to 2 providers (prioritize Codex + Gemini/Antigravity, then others).
        auto tryAdd = [&](const std::string& wantedId) {
            if (items.size() >= 2) return;
            for (const auto& p : snap.providers) {
                if (p.status == AiQuotaStatus::Unavailable) continue;
                if (!wantedId.empty() && p.providerId != wantedId) continue;
                const bool already = std::any_of(items.begin(), items.end(), [&](const auto& it) {
                    return it.providerId == p.providerId;
                });
                if (already) continue;
                bool hasNum = false;
                auto item = makeItem(p, hasNum);
                if (hasNum || p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited) {
                    items.push_back(std::move(item));
                    if (items.size() >= 2) return;
                }
            }
        };
        tryAdd("codex");
        tryAdd("antigravity");
        tryAdd("");
        return items;
    }

    if (!providerMode.empty()) {
        for (const auto& p : snap.providers) {
            if (p.providerId != providerMode || p.status == AiQuotaStatus::Unavailable) continue;
            bool hasNum = false;
            auto item = makeItem(p, hasNum);
            if (hasNum || p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited) {
                items.push_back(std::move(item));
                break;
            }
        }
        return items;
    }

    // Auto mode: pick the single provider with the lowest remaining percent.
    bool hasBestNum = false;
    int bestWorst = 999;
    CapsuleAiItem bestNum;
    bool hasProblem = false;
    CapsuleAiItem bestProb;
    for (const auto& p : snap.providers) {
        if (p.status == AiQuotaStatus::Unavailable) continue;
        bool hasNum = false;
        auto item = makeItem(p, hasNum);
        if (hasNum) {
            int worst = item.primaryPercent;
            if (item.secondaryPercent >= 0) worst = std::min(worst, item.secondaryPercent);
            if (!hasBestNum || worst < bestWorst) {
                hasBestNum = true;
                bestWorst = worst;
                bestNum = std::move(item);
            }
        } else if (!hasProblem && (p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited)) {
            hasProblem = true;
            bestProb = std::move(item);
        }
    }
    if (hasBestNum) items.push_back(std::move(bestNum));
    else if (hasProblem) items.push_back(std::move(bestProb));
    return items;
}

std::string AiQuotaRegistry::MakeKey(const std::string& providerId, const std::string& accountId) {
    return providerId + ":" + (accountId.empty() ? "default" : accountId);
}

bool AiQuotaRegistry::ShouldPoll(
    const AiProviderConfig& cfg,
    int64_t nowSec,
    int pollIntervalSec,
    bool manualRefresh) const {
    if (!cfg.enabled) return false;
    const auto it = entries_.find(MakeKey(cfg.id, cfg.accountId));
    if (it == entries_.end()) return true;

    const Entry& e = it->second;
    // Уважаем Retry-After при 429 даже для ручного обновления
    if (e.snapshot.retryAfterUnixSec > 0 && nowSec < e.snapshot.retryAfterUnixSec) {
        return false;
    }
    if (manualRefresh) {
        return true;
    }
    if (e.backoffSec > 0 && e.lastAttemptUnixSec > 0 &&
        (nowSec - e.lastAttemptUnixSec) < e.backoffSec) {
        return false;
    }
    if (e.lastAttemptUnixSec > 0 && (nowSec - e.lastAttemptUnixSec) < pollIntervalSec) {
        return false;
    }
    return true;
}

void AiQuotaRegistry::ApplyFetchResult(
    const AiProviderConfig& cfg,
    const ProviderFetchResult& res,
    int64_t nowSec) {
    const std::string key = MakeKey(cfg.id, cfg.accountId);
    Entry& e = entries_[key];
    e.lastAttemptUnixSec = nowSec;
    e.snapshot.providerId = cfg.id;
    e.snapshot.label = cfg.label;
    e.snapshot.accountId = cfg.accountId.empty() ? "default" : cfg.accountId;

    if (res.status == AiQuotaStatus::Ok) {
        e.snapshot = res.snapshot;
        e.snapshot.providerId = cfg.id;
        if (e.snapshot.label.empty()) e.snapshot.label = cfg.label;
        if (e.snapshot.accountId.empty()) e.snapshot.accountId = cfg.accountId.empty() ? "default" : cfg.accountId;
        e.snapshot.status = AiQuotaStatus::Ok;
        e.snapshot.asOfUnixSec = nowSec;
        e.snapshot.retryAfterUnixSec = 0;
        e.snapshot.stale = false;
        e.snapshot.statusMessage.clear();
        e.consecutiveErrors = 0;
        e.backoffSec = 0;
        return;
    }

    if (res.status == AiQuotaStatus::RateLimited) {
        ++e.consecutiveErrors;
        const int expBackoff = std::min(3600, 60 * (1 << std::min(e.consecutiveErrors - 1, 5)));
        const int waitSec = std::clamp(std::max(res.retryAfterSec, expBackoff), 30, 3600);
        e.backoffSec = waitSec;
        e.snapshot.retryAfterUnixSec = nowSec + waitSec;
        e.snapshot.status = AiQuotaStatus::RateLimited;
        e.snapshot.stale = !e.snapshot.windows.empty();
        e.snapshot.statusMessage = res.errorMessage.empty() ? Tr("ai.status.rate_limited_msg") : res.errorMessage;
        return;
    }

    if (res.status == AiQuotaStatus::AuthRequired) {
        // Не обнуляем прошлые проценты, но честно показываем ошибку авторизации
        e.snapshot.status = AiQuotaStatus::AuthRequired;
        e.snapshot.stale = !e.snapshot.windows.empty();
        e.snapshot.statusMessage = res.errorMessage.empty() ? Tr("ai.status.auth_required") : res.errorMessage;
        e.consecutiveErrors = 0;
        e.backoffSec = 300;
        return;
    }

    if (res.status == AiQuotaStatus::Unavailable) {
        e.snapshot.status = AiQuotaStatus::Unavailable;
        e.snapshot.stale = !e.snapshot.windows.empty();
        e.snapshot.statusMessage = res.errorMessage.empty() ? Tr("ai.status.unavailable_msg") : res.errorMessage;
        e.consecutiveErrors = 0;
        e.backoffSec = 0;
        return;
    }

    // Error: сохраняем прошлые окна с пометкой stale
    ++e.consecutiveErrors;
    e.backoffSec = std::min(600, 60 * (1 << std::min(e.consecutiveErrors - 1, 3)));
    e.snapshot.statusMessage = res.errorMessage.empty() ? Tr("ai.status.poll_error") : res.errorMessage;
    if (!e.snapshot.windows.empty()) {
        e.snapshot.status = AiQuotaStatus::Stale;
        e.snapshot.stale = true;
    } else {
        e.snapshot.status = AiQuotaStatus::Error;
        e.snapshot.stale = false;
    }
}

AiQuotaSnapshot AiQuotaRegistry::BuildSnapshot(
    const std::vector<AiProviderConfig>& configs,
    int64_t nowSec,
    int staleAfterSec,
    bool isRefreshing) const {
    AiQuotaSnapshot snap;
    snap.isRefreshing = isRefreshing;
    snap.lastRefreshUnixSec = nowSec;

    for (const auto& cfg : configs) {
        if (!cfg.enabled) continue;
        const auto it = entries_.find(MakeKey(cfg.id, cfg.accountId));
        if (it == entries_.end()) {
            AiProviderSnapshot pending;
            pending.providerId = cfg.id;
            pending.label = cfg.label;
            pending.accountId = cfg.accountId;
            pending.status = isRefreshing ? AiQuotaStatus::Loading : AiQuotaStatus::Unavailable;
            pending.statusMessage = isRefreshing ? Tr("ai.status.refreshing") : Tr("ai.status.waiting");
            snap.providers.push_back(std::move(pending));
            continue;
        }

        AiProviderSnapshot item = it->second.snapshot;
        if (item.label.empty()) item.label = cfg.label;
        if (item.status == AiQuotaStatus::Ok && item.asOfUnixSec > 0 &&
            staleAfterSec > 0 && (nowSec - item.asOfUnixSec) > staleAfterSec) {
            item.status = AiQuotaStatus::Stale;
            item.stale = true;
        }
        snap.providers.push_back(std::move(item));
    }
    return snap;
}

void AiQuotaRegistry::PutLoadedEntry(const std::string& key, Entry entry) {
    entries_[key] = std::move(entry);
}

std::string SerializeQuotaCacheJson(const AiQuotaRegistry& reg) {
    std::ostringstream oss;
    oss << "{\n  \"entries\": [\n";
    const auto& entries = reg.Entries();
    size_t idx = 0;
    for (const auto& [key, entry] : entries) {
        const auto& s = entry.snapshot;
        oss << "    {\n"
            << "      \"key\": \"" << EscapeJsonString(key) << "\",\n"
            << "      \"providerId\": \"" << EscapeJsonString(s.providerId) << "\",\n"
            << "      \"label\": \"" << EscapeJsonString(WideToUtf8(s.label)) << "\",\n"
            << "      \"accountId\": \"" << EscapeJsonString(s.accountId) << "\",\n"
            << "      \"plan\": \"" << EscapeJsonString(WideToUtf8(s.plan)) << "\",\n"
            << "      \"sourceLabel\": \"" << EscapeJsonString(WideToUtf8(s.sourceLabel)) << "\",\n"
            << "      \"estimated\": " << (s.confidence == AiQuotaConfidence::Estimated ? "true" : "false") << ",\n"
            << "      \"status\": \"" << StatusToWire(s.status) << "\",\n"
            << "      \"asOfUnixSec\": " << s.asOfUnixSec << ",\n"
            << "      \"stale\": " << (s.stale ? "true" : "false") << ",\n"
            << "      \"statusMessage\": \"" << EscapeJsonString(WideToUtf8(s.statusMessage)) << "\",\n"
            << "      \"windows\": [";
        for (size_t wi = 0; wi < s.windows.size(); ++wi) {
            const auto& w = s.windows[wi];
            oss << "{\"kind\":\"" << WindowKindToWire(w.kind)
                << "\",\"label\":\"" << EscapeJsonString(WideToUtf8(w.label))
                << "\",\"usedPercent\":" << w.usedPercent
                << ",\"resetAtUnixSec\":" << w.resetAtUnixSec
                << ",\"windowDurationMins\":" << w.windowDurationMins
                << ",\"valueText\":\"" << EscapeJsonString(WideToUtf8(w.valueText)) << "\"}";
            if (wi + 1 < s.windows.size()) oss << ",";
        }
        oss << "]\n    }";
        if (++idx < entries.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

bool ParseQuotaCacheJson(const std::string& jsonUtf8, AiQuotaRegistry& reg) {
    JsonValue root;
    if (!ParseJson(jsonUtf8, root)) return false;
    const JsonValue* arr = root.Get("entries");
    if (!arr || !arr->IsArray()) return false;

    for (const auto& item : arr->ArrayItems()) {
        if (!item.IsObject()) continue;
        AiQuotaRegistry::Entry e;
        auto& s = e.snapshot;
        if (const JsonValue* v = item.Get("providerId")) s.providerId = v->AsString();
        if (s.providerId.empty() || IsBlockedAiProviderId(s.providerId)) continue;
        if (const JsonValue* v = item.Get("label")) s.label = Utf8ToWide(v->AsString());
        if (const JsonValue* v = item.Get("accountId")) s.accountId = v->AsString("default");
        if (const JsonValue* v = item.Get("plan")) s.plan = Utf8ToWide(v->AsString());
        if (const JsonValue* v = item.Get("sourceLabel")) s.sourceLabel = Utf8ToWide(v->AsString());
        if (const JsonValue* v = item.Get("estimated")) {
            s.confidence = v->AsBool(false) ? AiQuotaConfidence::Estimated : AiQuotaConfidence::Reported;
        }
        if (const JsonValue* v = item.Get("status")) s.status = WireToStatus(v->AsString());
        if (const JsonValue* v = item.Get("asOfUnixSec")) s.asOfUnixSec = v->AsInt64(0);
        if (const JsonValue* v = item.Get("stale")) s.stale = v->AsBool(false);
        if (const JsonValue* v = item.Get("statusMessage")) s.statusMessage = Utf8ToWide(v->AsString());

        if (const JsonValue* wins = item.Get("windows"); wins && wins->IsArray()) {
            for (const auto& wObj : wins->ArrayItems()) {
                if (!wObj.IsObject()) continue;
                AiQuotaWindow w;
                if (const JsonValue* v = wObj.Get("kind")) w.kind = WireToWindowKind(v->AsString());
                if (const JsonValue* v = wObj.Get("label")) w.label = Utf8ToWide(v->AsString());
                if (const JsonValue* v = wObj.Get("usedPercent")) w.usedPercent = v->AsDouble(-1.0);
                if (const JsonValue* v = wObj.Get("resetAtUnixSec")) w.resetAtUnixSec = v->AsInt64(0);
                if (const JsonValue* v = wObj.Get("windowDurationMins")) w.windowDurationMins = v->AsInt(0);
                if (const JsonValue* v = wObj.Get("valueText")) w.valueText = Utf8ToWide(v->AsString());
                s.windows.push_back(std::move(w));
            }
        }
        if (s.providerId == "antigravity") {
            if (s.sourceLabel != L"agy-usage") continue;
            std::erase_if(s.windows, [](const auto& w) {
                return w.kind != AiWindowKind::Session5h && w.kind != AiWindowKind::Weekly;
            });
        }
        const std::string key = AiQuotaRegistry::MakeKey(s.providerId, s.accountId);
        reg.PutLoadedEntry(key, std::move(e));
    }
    return true;
}

} // namespace tamado
