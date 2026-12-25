#include "battery/BatteryRegistry.h"

#include <algorithm>
#include <cwctype>

#include "app/I18n.h"

namespace tamado {

namespace {

constexpr int64_t kDisconnectedKeepMaxSec = 6 * 3600;

std::wstring ToLowerCopy(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

std::wstring TrimCopy(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) {
        --end;
    }
    return s.substr(start, end - start);
}

bool ContainsAny(const std::wstring& lowerText, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (lowerText.find(n) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

bool EndsWithInsensitive(const std::wstring& text, const std::wstring& suffix) {
    if (text.size() < suffix.size()) return false;
    const std::wstring tail = ToLowerCopy(text.substr(text.size() - suffix.size()));
    return tail == ToLowerCopy(suffix);
}

int CategoryRank(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Mouse:
        return 0;
    case DeviceCategory::Headset:
        return 1;
    case DeviceCategory::Keyboard:
        return 2;
    case DeviceCategory::Controller:
        return 3;
    case DeviceCategory::Other:
    default:
        return 4;
    }
}

int SourcePriority(BatterySource src) {
    switch (src) {
    case BatterySource::LogitechHidpp:
    case BatterySource::LogitechBle:
    case BatterySource::Receiver24:
        return 3;
    case BatterySource::Gamepad:
        return 2;
    case BatterySource::HidStandard:
        return 1;
    case BatterySource::BluetoothLe:
        return 2;
    case BatterySource::AppleBle:
    case BatterySource::TwsRfcomm:
        return 2;  // above the classic Bluetooth card of the same headphones
    case BatterySource::BluetoothClassic:
        return 1;
    case BatterySource::Unknown:
    default:
        return 0;
    }
}

bool IsGenericDeviceName(const std::wstring& name) {
    if (name.empty()) return true;
    const std::wstring low = ToLowerCopy(name);
    return ContainsAny(low, {
        L"hid-compliant",
        L"usb receiver",
        L"unifying receiver",
        L"bolt receiver",
        L"lightspeed receiver",
        L"bluetooth device",
        L"bluetooth low energy",
        L"hid keyboard device",
        L"hid-compliant mouse",
        L"устройство hid",
        L"usb-устройство ввода"
    });
}

int AccuracyRank(BatteryAccuracy acc) {
    switch (acc) {
    case BatteryAccuracy::Exact:
        return 2;
    case BatteryAccuracy::Coarse:
        return 1;
    case BatteryAccuracy::Unknown:
    default:
        return 0;
    }
}

std::wstring MakeMergeKey(const BatteryReading& r) {
    const std::wstring normCid = NormalizeContainerId(r.containerId);
    if (!normCid.empty()) {
        return normCid;
    }
    if (!r.id.empty()) {
        return r.id;
    }
    return L"src:" + std::to_wstring(static_cast<int>(r.source)) + L":" + ToLowerCopy(r.name);
}

bool IsFreshReading(const BatteryReading& r, int64_t nowUnixSec, int staleAfterSec) {
    if (!r.hasBatteryReport || r.percent < 0 || !r.isConnected) {
        return false;
    }
    if (r.updatedAtUnixSec <= 0) {
        return false;
    }
    if (nowUnixSec > r.updatedAtUnixSec && (nowUnixSec - r.updatedAtUnixSec) > staleAfterSec) {
        return false;
    }
    return true;
}

} // namespace

std::wstring NormalizeContainerId(const std::wstring& raw) {
    std::wstring s = ToLowerCopy(TrimCopy(raw));
    if (s.empty()) return {};

    // Удаляем внешние фигурные скобки, если есть, чтобы проверить формат
    if (s.front() == L'{' && s.back() == L'}' && s.size() >= 2) {
        s = s.substr(1, s.size() - 2);
    }
    s = TrimCopy(s);
    if (s.empty()) return {};

    // Проверяем нулевой GUID
    bool allZeroOrDash = true;
    int hexCount = 0;
    for (wchar_t ch : s) {
        if (ch == L'-') continue;
        if ((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f')) {
            ++hexCount;
            if (ch != L'0') {
                allZeroOrDash = false;
            }
        } else {
            return {};
        }
    }
    if (hexCount != 32 || allZeroOrDash) {
        return {};
    }

    return L"{" + s + L"}";
}

DeviceCategory InferDeviceCategory(const std::wstring& name) {
    const std::wstring low = ToLowerCopy(name);
    if (ContainsAny(low, {
            L"mouse", L"мышь", L"mx master", L"mx anywhere", L"g pro", L"superlight",
            L"g305", L"g502", L"g604", L"g703", L"g903", L"pebble", L"lift", L"viper",
            L"deathadder", L"basilisk", L"orochi", L"aerox", L"m650", L"m720", L"m590"
        })) {
        return DeviceCategory::Mouse;
    }
    if (ContainsAny(low, {
            L"keyboard", L"клавиатура", L"mx keys", L"k380", L"k780", L"g915", L"g715",
            L"keychron", L"craft", L"ergo k860", L"pop keys", L"nuphy", L"akko", L"aula",
            L" kb", L"-kb", L"_kb"
        }) || EndsWithInsensitive(low, L" kb")) {
        return DeviceCategory::Keyboard;
    }
    if (ContainsAny(low, {
            L"headphone", L"headset", L"hitune", L"max5", L"ugreen", L"buds", L"pods",
            L"airpods", L"freebuds", L"earphone", L"earbud", L"tws", L"наушник", L"гарнитур",
            L"wh-1000", L"wf-1000", L"bose", L"jbl", L"sony", L"sennheiser", L"marshall",
            L"hyperx", L"arctis", L"g733", L"g435", L"pro x", L"momentum", L"quietcomfort",
            L"speaker", L"колонка", L"soundbar", L"soundcore", L"edifier", L"mifa", L"hands-free"
        })) {
        return DeviceCategory::Headset;
    }
    if (ContainsAny(low, {
            L"xbox", L"dualsense", L"dualshock", L"controller", L"gamepad", L"геймпад", L"8bitdo"
        })) {
        return DeviceCategory::Controller;
    }
    return DeviceCategory::Other;
}

DeviceCategory InferDeviceCategoryFromBluetoothCod(uint32_t classOfDevice) {
    if (classOfDevice == 0) return DeviceCategory::Other;
    const uint32_t major = (classOfDevice >> 8) & 0x1Fu;
    if (major == 0x04u) {
        // Major Class: Audio/Video (headsets, headphones, hands-free, loudspeakers, portable/HiFi audio).
        const uint32_t minor = (classOfDevice >> 2) & 0x3Fu;
        const bool audioService = (classOfDevice & 0x240000u) != 0;
        if (audioService || minor == 0x01u || minor == 0x02u || minor == 0x04u ||
            minor == 0x05u || minor == 0x06u || minor == 0x07u || minor == 0x08u || minor == 0x0Au) {
            return DeviceCategory::Headset;
        }
    } else if (major == 0x05u) {
        // Major Class: Peripheral (bits 7..6 = keyboard/pointing, bits 5..2 = joystick/gamepad/remote).
        const uint32_t highMinor = (classOfDevice >> 6) & 0x03u;
        const uint32_t lowMinor = (classOfDevice >> 2) & 0x0Fu;
        if (lowMinor == 0x01u || lowMinor == 0x02u) {
            return DeviceCategory::Controller;
        }
        if (highMinor == 0x02u) {
            return DeviceCategory::Mouse;
        }
        if (highMinor == 0x01u) {
            return DeviceCategory::Keyboard;
        }
    }
    return DeviceCategory::Other;
}

DeviceCategory InferDeviceCategoryFromBleAppearance(uint16_t appearance) {
    if (appearance == 0) return DeviceCategory::Other;
    const uint16_t category = static_cast<uint16_t>((appearance >> 6) & 0x3FFu);
    const uint16_t subCategory = static_cast<uint16_t>(appearance & 0x3Fu);
    if (category == 15u) {
        // Human Interface Device (0x03C0..0x03FF)
        if (subCategory == 1u) return DeviceCategory::Keyboard;
        if (subCategory == 2u) return DeviceCategory::Mouse;
        if (subCategory == 3u || subCategory == 4u) return DeviceCategory::Controller;
    } else if (category == 33u || category == 37u) {
        // Audio Sink (speakers/soundbars) or Wearable Audio Device (earbuds/headsets/headphones)
        return DeviceCategory::Headset;
    }
    return DeviceCategory::Other;
}

bool ParseBleBatteryPowerState2A1A(const uint8_t* data, size_t len, bool& outIsCharging) {
    if (!data || len < 1) return false;
    const uint8_t chargeBits = static_cast<uint8_t>((data[0] >> 4) & 0x03u);
    if (chargeBits == 0x03u) {
        outIsCharging = true;
        return true;
    }
    if (chargeBits == 0x02u || chargeBits == 0x01u) {
        outIsCharging = false;
        return true;
    }
    return false;
}

bool ParseBleBatteryLevelStatus2BED(const uint8_t* data, size_t len, bool& outIsCharging) {
    if (!data || len < 3) return false;
    const uint16_t powerState =
        static_cast<uint16_t>(data[1]) | (static_cast<uint16_t>(data[2]) << 8);
    const uint16_t chargeState = (powerState >> 5) & 0x03u;
    if (chargeState == 0x01u) {
        outIsCharging = true;
        return true;
    }
    if (chargeState == 0x02u || chargeState == 0x03u) {
        outIsCharging = false;
        return true;
    }
    return false;
}

std::wstring FormatZmkPartLabel(const std::wstring& userDesc, uint16_t formatDesc, size_t index, size_t total) {
    const std::wstring low = ToLowerCopy(TrimCopy(userDesc));
    if (ContainsAny(low, {L"left", L"лев"})) return Tr("battery.part.left");
    if (ContainsAny(low, {L"right", L"прав"})) return Tr("battery.part.right");
    if (ContainsAny(low, {L"central", L"main", L"primary", L"центр"})) return Tr("battery.part.left");
    if (ContainsAny(low, {L"peripheral", L"secondary"})) return Tr("battery.part.right");
    if (ContainsAny(low, {L"case", L"dock", L"кейс"})) return Tr("battery.part.case");
    if (!low.empty()) {
        std::wstring clean = TrimCopy(userDesc);
        if (clean.size() > 8) clean.resize(8);
        return clean;
    }
    // Bluetooth SIG GATT Presentation Format descriptor namespace descriptions (0x2904)
    if (formatDesc == 0x010D) return Tr("battery.part.left");  // left
    if (formatDesc == 0x010E) return Tr("battery.part.right"); // right
    if (formatDesc == 0x0106) return Tr("battery.part.left");  // main
    if (total == 2) return index == 0 ? Tr("battery.part.left") : Tr("battery.part.right");
    return L"#" + std::to_wstring(index + 1);
}

void ApplyZmkParts(BatteryReading& reading, const std::vector<BatteryPart>& parts) {
    if (parts.empty()) return;
    if (parts.size() == 1 && parts[0].label.empty()) {
        reading.percent = std::clamp(parts[0].percent, 0, 100);
        reading.isCharging = parts[0].isCharging;
        reading.accuracy = BatteryAccuracy::Exact;
        reading.hasBatteryReport = (reading.percent >= 0);
        reading.partList.clear();
        reading.parts.clear();
        return;
    }
    int minPct = 101;
    bool anyCharging = false;
    std::wstring summary;
    std::vector<BatteryPart> validParts;
    for (const auto& p : parts) {
        if (p.percent < 0) continue;
        const int clamped = std::clamp(p.percent, 0, 100);
        if (clamped < minPct) minPct = clamped;
        if (p.isCharging) anyCharging = true;
        BatteryPart vp = p;
        vp.percent = clamped;
        if (!summary.empty()) summary += L" · ";
        summary += vp.label + L" " + std::to_wstring(vp.percent) + L"%";
        validParts.push_back(std::move(vp));
    }
    if (validParts.empty()) return;
    reading.partList = std::move(validParts);
    reading.parts = std::move(summary);
    reading.percent = minPct;
    reading.isCharging = anyCharging;
    reading.accuracy = BatteryAccuracy::Exact;
    reading.hasBatteryReport = true;
}

std::wstring ShortenBatteryDeviceName(const std::wstring& rawName) {
    std::wstring s = TrimCopy(rawName);
    if (s.empty()) return {};

    // Срезаем частые префиксы BLE на Windows ("LE_Sony WH-1000XM5", "LE-Bose QC45", "LE Keychron")
    {
        const std::wstring low = ToLowerCopy(s);
        if (low.rfind(L"le_", 0) == 0 || low.rfind(L"le-", 0) == 0 || low.rfind(L"le ", 0) == 0) {
            const std::wstring rest = TrimCopy(s.substr(3));
            if (rest.size() >= 2) s = rest;
        }
    }

    static constexpr const wchar_t* kSuffixes[] = {
        L" Hands-Free AG Audio",
        L" Hands-Free",
        L" Avrcp Transport",
        L" - Find My",
        L" — Find My",
        L" – Find My",
        L" Find My",
        L" Stereo",
        L" Audio",
        L" LE"
    };

    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const wchar_t* suf : kSuffixes) {
            const std::wstring suffix(suf);
            if (EndsWithInsensitive(s, suffix)) {
                s = TrimCopy(s.substr(0, s.size() - suffix.size()));
                stripped = true;
                break;
            }
        }
    }

    // Убираем висящий суффикс вида " -" или " —" или " ·"
    while (!s.empty() && (s.back() == L'-' || s.back() == L'\u2014' || s.back() == L'\u2013' ||
                          s.back() == L'·' || std::iswspace(s.back()))) {
        s.pop_back();
    }
    s = TrimCopy(s);
    if (s.size() > 36) {
        s = TrimCopy(s.substr(0, 35)) + L"…";
    }
    return s;
}

std::wstring FormatBatteryAge(int64_t updatedAtUnixSec, int64_t nowUnixSec) {
    if (updatedAtUnixSec <= 0) {
        return Tr("battery.age.no_data");
    }
    const int64_t diff = std::max<int64_t>(0, nowUnixSec - updatedAtUnixSec);
    if (diff < 60) {
        return Tr("battery.age.just_now");
    }
    if (diff < 3600) {
        return TrFmt("battery.age.min_ago", {{"count", std::to_wstring(diff / 60)}});
    }
    if (diff <= 24 * 3600) {
        return TrFmt("battery.age.hour_ago", {{"count", std::to_wstring(diff / 3600)}});
    }
    return Tr("battery.age.over_24h");
}

std::wstring FormatBatterySource(BatterySource src) {
    switch (src) {
    case BatterySource::BluetoothLe:
        return L"BLE";
    case BatterySource::BluetoothClassic:
        return L"Bluetooth";
    case BatterySource::LogitechHidpp:
        return L"Logitech HID++";
    case BatterySource::LogitechBle:
        return L"Logitech BLE";
    case BatterySource::Receiver24:
        return Tr("battery.source.receiver24");
    case BatterySource::Gamepad:
        return Tr("battery.source.gamepad");
    case BatterySource::HidStandard:
        return L"USB HID";
    case BatterySource::AppleBle:
        return L"BLE";
    case BatterySource::TwsRfcomm:
        return L"Bluetooth (TWS)";
    case BatterySource::Unknown:
    default:
        return Tr("battery.source.unknown");
    }
}

std::wstring FormatBatteryTransport(BatterySource src) {
    switch (src) {
    case BatterySource::BluetoothLe:
    case BatterySource::BluetoothClassic:
    case BatterySource::AppleBle:
    case BatterySource::LogitechBle:
    case BatterySource::TwsRfcomm:
        return L"Bluetooth";
    case BatterySource::LogitechHidpp:
    case BatterySource::Receiver24:
        return Tr("battery.source.receiver24");
    case BatterySource::HidStandard:
        return L"USB";
    case BatterySource::Gamepad:
        return Tr("battery.source.gamepad");
    case BatterySource::Unknown:
    default:
        return Tr("battery.source.unknown");
    }
}

std::vector<BatteryPart> ParseBatteryPartsString(const std::wstring& parts) {
    std::vector<BatteryPart> out;
    if (parts.empty()) return out;
    size_t start = 0;
    while (start < parts.size()) {
        const size_t sep = parts.find(L'·', start);
        const std::wstring seg = TrimCopy(sep == std::wstring::npos ? parts.substr(start) : parts.substr(start, sep - start));
        if (!seg.empty()) {
            // Expect "<label> <percent>[%]" (e.g. "Л 80", "Кейс 40", "L 90%")
            const size_t sp = seg.rfind(L' ');
            if (sp != std::wstring::npos && sp + 1 < seg.size()) {
                const std::wstring lbl = TrimCopy(seg.substr(0, sp));
                std::wstring num = TrimCopy(seg.substr(sp + 1));
                if (!num.empty() && num.back() == L'%') num.pop_back();
                if (!lbl.empty() && !num.empty()) {
                    bool allDigits = true;
                    for (wchar_t ch : num) {
                        if (ch < L'0' || ch > L'9') { allDigits = false; break; }
                    }
                    if (allDigits) {
                        const int pct = std::clamp(_wtoi(num.c_str()), 0, 100);
                        out.push_back(BatteryPart{lbl, pct, false});
                    }
                }
            }
        }
        if (sep == std::wstring::npos) break;
        start = sep + 1;
    }
    return out;
}

void ApplyCustomBatteryNames(
    BatterySnapshot& snapshot,
    const std::map<std::wstring, std::wstring>& customNames) {
    if (customNames.empty()) return;
    for (auto& d : snapshot.devices) {
        auto it = customNames.find(d.id);
        if (it == customNames.end() && !d.containerId.empty()) {
            it = customNames.find(d.containerId);
        }
        if (it != customNames.end()) {
            const std::wstring trimmed = TrimCopy(it->second);
            if (!trimmed.empty()) {
                d.shortName = trimmed;
                d.isRenamed = true;
            }
        }
    }
}

std::vector<BatteryDeviceView> PickCapsuleBatteries(
    const std::vector<BatteryDeviceView>& devices,
    int maxCount,
    const std::vector<std::wstring>& priorityIds) {
    if (maxCount <= 0) return {};

    std::vector<BatteryDeviceView> candidates;
    candidates.reserve(devices.size());
    for (const auto& d : devices) {
        if (d.percent < 0) continue;
        if (!d.isConnected && d.freshness != BatteryFreshness::Fresh) continue;
        candidates.push_back(d);
    }

    std::sort(candidates.begin(), candidates.end(), [&](const BatteryDeviceView& a, const BatteryDeviceView& b) {
        if (a.isLow != b.isLow) return a.isLow > b.isLow;
        const auto rank = [&](const std::wstring& id) {
            return std::find(priorityIds.begin(), priorityIds.end(), id) - priorityIds.begin();
        };
        if (rank(a.id) != rank(b.id)) return rank(a.id) < rank(b.id);
        if (a.isConnected != b.isConnected) return a.isConnected > b.isConnected;
        const int rankA = CategoryRank(a.category);
        const int rankB = CategoryRank(b.category);
        if (rankA != rankB) return rankA < rankB;
        return a.id < b.id;
    });

    if (static_cast<int>(candidates.size()) > maxCount) {
        candidates.resize(static_cast<size_t>(maxCount));
    }
    return candidates;
}

void BatteryRegistry::ReplaceSourceReadings(
    BatterySource source,
    const std::vector<BatteryReading>& readings,
    int64_t nowUnixSec) {
    std::map<std::wstring, BatteryReading> incomingByKey;
    for (const auto& raw : readings) {
        BatteryReading r = raw;
        r.source = source;
        r.containerId = NormalizeContainerId(r.containerId);
        if (r.hasBatteryReport && r.percent >= 0 && r.updatedAtUnixSec <= 0) {
            r.updatedAtUnixSec = nowUnixSec;
        }
        const std::wstring key = MakeMergeKey(r);
        incomingByKey[key] = std::move(r);
    }

    // Обновляем уже существующие записи этого источника: если устройство пропало из свежего списка,
    // помечаем его как отключённое, сохраняя последнее известное значение (или удаляем, если заряда не было).
    for (auto it = entries_.begin(); it != entries_.end();) {
        auto& bySource = it->second.bySource;
        auto srcIt = bySource.find(source);
        if (srcIt != bySource.end() && incomingByKey.find(it->first) == incomingByKey.end()) {
            if (!srcIt->second.hasBatteryReport || srcIt->second.percent < 0) {
                bySource.erase(srcIt);
            } else {
                srcIt->second.isConnected = false;
            }
        }
        if (bySource.empty()) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto& [key, reading] : incomingByKey) {
        auto& entry = entries_[key];
        entry.mergeKey = key;
        if (!reading.containerId.empty()) {
            entry.containerId = reading.containerId;
        }
        auto prevIt = entry.bySource.find(source);
        if (prevIt != entry.bySource.end()) {
            // Если в новом чтении нет свежего заряда, но раньше был заряд для этого же устройства — сохраняем прошлый процент и время
            if (!reading.hasBatteryReport && prevIt->second.hasBatteryReport && prevIt->second.percent >= 0) {
                reading.percent = prevIt->second.percent;
                reading.accuracy = prevIt->second.accuracy;
                reading.isCharging = prevIt->second.isCharging;
                reading.updatedAtUnixSec = prevIt->second.updatedAtUnixSec;
                reading.hasBatteryReport = true;
            }
            if (reading.name.empty() && !prevIt->second.name.empty()) {
                reading.name = prevIt->second.name;
            }
        }
        entry.bySource[source] = std::move(reading);
    }
}

void BatteryRegistry::UpsertReading(const BatteryReading& raw, int64_t nowUnixSec) {
    BatteryReading r = raw;
    r.containerId = NormalizeContainerId(r.containerId);
    if (r.hasBatteryReport && r.percent >= 0 && r.updatedAtUnixSec <= 0) {
        r.updatedAtUnixSec = nowUnixSec;
    }
    const std::wstring key = MakeMergeKey(r);
    auto& entry = entries_[key];
    entry.mergeKey = key;
    if (!r.containerId.empty()) {
        entry.containerId = r.containerId;
    }
    auto prevIt = entry.bySource.find(r.source);
    if (prevIt != entry.bySource.end() && r.name.empty()) {
        r.name = prevIt->second.name;
    }
    entry.bySource[r.source] = std::move(r);
}

bool BatteryRegistry::ForgetDevice(const std::wstring& id) {
    if (id.empty()) return false;
    const std::wstring normCid = NormalizeContainerId(id);
    bool removed = false;
    for (auto it = entries_.begin(); it != entries_.end();) {
        bool match = (it->first == id) || (!normCid.empty() && it->second.containerId == normCid);
        if (!match) {
            for (const auto& [src, r] : it->second.bySource) {
                if (r.id == id || (!normCid.empty() && r.containerId == normCid)) {
                    match = true;
                    break;
                }
            }
        }
        if (match) {
            it = entries_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    return removed;
}

BatterySnapshot BatteryRegistry::BuildSnapshot(
    int64_t nowUnixSec,
    int staleAfterSec,
    int lowThresholdPercent,
    bool isRefreshing) const {
    BatterySnapshot snap;
    snap.lastRefreshUnixSec = nowUnixSec;
    snap.isRefreshing = isRefreshing;

    for (const auto& [key, entry] : entries_) {
        if (entry.bySource.empty()) continue;

        bool anyConnected = false;
        const BatteryReading* bestFresh = nullptr;
        const BatteryReading* bestStale = nullptr;
        const BatteryReading* fallbackSource = nullptr;

        for (const auto& [src, r] : entry.bySource) {
            if (r.isConnected) {
                anyConnected = true;
            }
            if (!fallbackSource || SourcePriority(r.source) > SourcePriority(fallbackSource->source)) {
                fallbackSource = &r;
            }
            if (!r.hasBatteryReport || r.percent < 0) {
                continue;
            }
            if (IsFreshReading(r, nowUnixSec, staleAfterSec)) {
                if (!bestFresh) {
                    bestFresh = &r;
                } else {
                    const int spNew = SourcePriority(r.source);
                    const int spOld = SourcePriority(bestFresh->source);
                    const int arNew = AccuracyRank(r.accuracy);
                    const int arOld = AccuracyRank(bestFresh->accuracy);
                    if (spNew > spOld ||
                        (spNew == spOld && arNew > arOld) ||
                        (spNew == spOld && arNew == arOld && r.updatedAtUnixSec > bestFresh->updatedAtUnixSec)) {
                        bestFresh = &r;
                    }
                }
            } else {
                if (!bestStale || r.updatedAtUnixSec > bestStale->updatedAtUnixSec ||
                    (r.updatedAtUnixSec == bestStale->updatedAtUnixSec && SourcePriority(r.source) > SourcePriority(bestStale->source))) {
                    bestStale = &r;
                }
            }
        }

        const BatteryReading* chosen = bestFresh ? bestFresh : (bestStale ? bestStale : fallbackSource);
        if (!chosen) continue;

        // Скрываем давно отключённые устройства или отключённые без данных о заряде
        if (!anyConnected) {
            if (!bestStale || bestStale->updatedAtUnixSec <= 0 ||
                (nowUnixSec - bestStale->updatedAtUnixSec) > kDisconnectedKeepMaxSec) {
                continue;
            }
        }

        // Выбираем лучшее имя среди источников контейнера
        std::wstring bestName;
        int bestNameScore = -1;
        DeviceCategory bestCat = DeviceCategory::Other;
        for (const auto& [src, r] : entry.bySource) {
            if (r.name.empty()) continue;
            int score = IsGenericDeviceName(r.name) ? 1 : 10;
            if (r.source == BatterySource::LogitechHidpp || r.source == BatterySource::LogitechBle ||
                r.source == BatterySource::Receiver24 || r.source == BatterySource::Gamepad) score += 2;
            else if (r.source == BatterySource::BluetoothLe) score += 1;
            if (score > bestNameScore) {
                bestNameScore = score;
                bestName = r.name;
            }
            if (bestCat == DeviceCategory::Other) {
                bestCat = (r.category != DeviceCategory::Other) ? r.category : InferDeviceCategory(r.name);
            }
        }
        if (bestName.empty()) {
            bestName = FormatBatterySource(chosen->source);
        }
        if (bestCat == DeviceCategory::Other) {
            bestCat = InferDeviceCategory(bestName);
        }

        BatteryDeviceView view;
        view.id = key;
        view.containerId = entry.containerId;
        view.name = bestName;
        view.shortName = ShortenBatteryDeviceName(bestName);
        if (view.shortName.empty()) {
            view.shortName = bestName;
        }
        view.category = bestCat;
        view.source = chosen->source;
        view.accuracy = chosen->accuracy;
        view.isConnected = anyConnected;
        for (const auto& [src, r] : entry.bySource) {
            if (!r.note.empty() && (r.isConnected || !anyConnected)) {
                view.note = r.note;
                break;
            }
        }

        if (bestFresh) {
            view.percent = std::clamp(bestFresh->percent, 0, 100);
            view.isCharging = bestFresh->isCharging;
            view.parts = bestFresh->parts;
            view.partList = bestFresh->partList;
            view.updatedAtUnixSec = bestFresh->updatedAtUnixSec;
            view.freshness = BatteryFreshness::Fresh;
        } else if (bestStale) {
            view.percent = std::clamp(bestStale->percent, 0, 100);
            view.isCharging = bestStale->isCharging;
            view.parts = bestStale->parts;
            view.partList = bestStale->partList;
            view.updatedAtUnixSec = bestStale->updatedAtUnixSec;
            view.freshness = BatteryFreshness::Stale;
        } else {
            view.percent = -1;
            view.isCharging = false;
            view.updatedAtUnixSec = 0;
            view.freshness = BatteryFreshness::NoData;
        }

        view.isLow = (view.percent >= 0 && view.percent <= lowThresholdPercent && !view.isCharging);
        snap.devices.push_back(std::move(view));
    }

    // Склейка дублей:
    //  1) BT Classic + BLE (и Logitech BLE) — два радиоинтерфейса одного устройства с разными ContainerId;
    //  2) Беспроводной канал (2.4 ГГц / BLE) + USB-кабель (HidStandard) — одно устройство на проводе
    //     (сохраняем точный беспроводной % и подхватываем факт зарядки с USB-кабеля, эффект NuPhy).
    if (snap.devices.size() > 1) {
        auto isBtFamily = [](BatterySource s) {
            return s == BatterySource::BluetoothClassic || s == BatterySource::BluetoothLe ||
                   s == BatterySource::LogitechBle || s == BatterySource::AppleBle ||
                   s == BatterySource::TwsRfcomm;
        };
        auto isWirelessChannel = [](BatterySource s) {
            return s == BatterySource::Receiver24 || s == BatterySource::LogitechHidpp ||
                   s == BatterySource::BluetoothLe || s == BatterySource::LogitechBle;
        };
        auto viewScore = [](const BatteryDeviceView& v) -> int {
            int sc = 0;
            if (v.isConnected) sc += 1000;
            if (v.freshness == BatteryFreshness::Fresh) sc += 500;
            else if (v.freshness == BatteryFreshness::Stale) sc += 100;
            sc += SourcePriority(v.source) * 20;
            sc += AccuracyRank(v.accuracy) * 5;
            if (!v.partList.empty()) sc += 15;
            if (v.percent >= 0) sc += 10;
            return sc;
        };
        std::vector<BatteryDeviceView> deduped;
        deduped.reserve(snap.devices.size());
        for (auto& d : snap.devices) {
            const std::wstring keyName = ToLowerCopy(TrimCopy(d.shortName));
            bool merged = false;
            if (!keyName.empty()) {
                for (auto& existing : deduped) {
                    if (existing.category != d.category) continue;
                    if (ToLowerCopy(TrimCopy(existing.shortName)) != keyName) continue;
                    if (existing.source == d.source) continue;

                    const bool btPair = isBtFamily(existing.source) && isBtFamily(d.source);
                    const bool wirelessUsbPair =
                        (isWirelessChannel(existing.source) && d.source == BatterySource::HidStandard) ||
                        (isWirelessChannel(d.source) && existing.source == BatterySource::HidStandard);
                    if (!btPair && !wirelessUsbPair) continue;

                    if (wirelessUsbPair) {
                        // Беспроводной канал хранит реальный %; подключённый USB-кабель даёт статус зарядки.
                        BatteryDeviceView& wireless = isWirelessChannel(existing.source) ? existing : d;
                        BatteryDeviceView& usb = (existing.source == BatterySource::HidStandard) ? existing : d;
                        if (usb.isConnected) {
                            wireless.isCharging = wireless.isCharging || usb.isCharging || usb.percent < 0;
                            wireless.isLow = (wireless.percent >= 0 && wireless.percent <= lowThresholdPercent && !wireless.isCharging);
                        }
                        if (wireless.percent < 0 && usb.percent >= 0) {
                            wireless.percent = usb.percent;
                            wireless.freshness = usb.freshness;
                            wireless.updatedAtUnixSec = usb.updatedAtUnixSec;
                        }
                        if (&wireless == &d) {
                            existing = std::move(d);
                        }
                        merged = true;
                        break;
                    }

                    if (viewScore(d) > viewScore(existing)) {
                        if (d.parts.empty() && !existing.parts.empty()) {
                            d.parts = existing.parts;
                            d.partList = existing.partList;
                        }
                        if (d.note.empty() && !existing.note.empty()) {
                            d.note = existing.note;
                        }
                        existing = std::move(d);
                    } else {
                        if (existing.parts.empty() && !d.parts.empty()) {
                            existing.parts = d.parts;
                            existing.partList = d.partList;
                        }
                        if (existing.note.empty() && !d.note.empty()) {
                            existing.note = d.note;
                        }
                    }
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                deduped.push_back(std::move(d));
            }
        }
        snap.devices = std::move(deduped);
    }

    std::sort(snap.devices.begin(), snap.devices.end(), [](const BatteryDeviceView& a, const BatteryDeviceView& b) {
        if (a.isConnected != b.isConnected) return a.isConnected > b.isConnected;
        if (a.isLow != b.isLow) return a.isLow > b.isLow;
        const int rankA = CategoryRank(a.category);
        const int rankB = CategoryRank(b.category);
        if (rankA != rankB) return rankA < rankB;
        return a.shortName < b.shortName;
    });

    return snap;
}

} // namespace tamado
