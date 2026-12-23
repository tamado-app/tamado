#include "battery/AppleProximity.h"

#include "app/I18n.h"

#include <algorithm>
#include <cwctype>

namespace tamado {

namespace {

struct AppleModel {
    uint16_t model;
    const wchar_t* name;
    AppleAudioFamily family;
    bool single;
};

constexpr AppleModel kModels[] = {
    {0x0220, L"AirPods", AppleAudioFamily::AirPods, false},
    {0x0F20, L"AirPods 2", AppleAudioFamily::AirPods, false},
    {0x1320, L"AirPods 3", AppleAudioFamily::AirPods, false},
    {0x1920, L"AirPods 4", AppleAudioFamily::AirPods, false},
    {0x1B20, L"AirPods 4", AppleAudioFamily::AirPods, false},
    {0x0E20, L"AirPods Pro", AppleAudioFamily::AirPodsPro, false},
    {0x1420, L"AirPods Pro 2", AppleAudioFamily::AirPodsPro, false},
    {0x2420, L"AirPods Pro 2", AppleAudioFamily::AirPodsPro, false},
    {0x2720, L"AirPods Pro 3", AppleAudioFamily::AirPodsPro, false},
    {0x0A20, L"AirPods Max", AppleAudioFamily::AirPodsMax, true},
    {0x1F20, L"AirPods Max", AppleAudioFamily::AirPodsMax, true},
    {0x0B20, L"Powerbeats Pro", AppleAudioFamily::Beats, false},
    {0x0320, L"Powerbeats3", AppleAudioFamily::Beats, true},
    {0x0520, L"BeatsX", AppleAudioFamily::Beats, true},
    {0x0620, L"Beats Solo3", AppleAudioFamily::Beats, true},
    {0x0920, L"Beats Studio3", AppleAudioFamily::Beats, true},
    {0x0C20, L"Beats Solo Pro", AppleAudioFamily::Beats, true},
    {0x1020, L"Beats Flex", AppleAudioFamily::Beats, true},
    {0x1120, L"Beats Studio Buds", AppleAudioFamily::Beats, false},
};

const AppleModel* FindModel(uint16_t model) {
    for (const auto& m : kModels) {
        if (m.model == model) return &m;
    }
    return nullptr;
}

int NibbleToPercent(uint8_t n) {
    return n <= 10 ? n * 10 : -1;  // 0xF = unknown; 11..14 are not valid levels either
}

std::wstring Lower(const std::wstring& s) {
    std::wstring out = s;
    for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

} // namespace

bool DecodeAppleProximity(std::span<const uint8_t> d, ApplePodsStatus& out) {
    out = {};
    if (d.size() < 27 || d[0] != 0x07 || d[1] != 0x19 || d[2] != 0x01) return false;
    out.model = static_cast<uint16_t>((static_cast<unsigned>(d[3]) << 8) | d[4]);
    const AppleModel* m = FindModel(out.model);
    if (!m) return false;  // only known Apple / Beats headphones

    const uint8_t status = d[5];
    const uint8_t pods = d[6];
    const uint8_t flags = d[7];
    const bool primaryIsLeft = (status & 0x20) != 0;
    const int primary = NibbleToPercent(static_cast<uint8_t>(pods & 0x0F));
    const int secondary = NibbleToPercent(static_cast<uint8_t>(pods >> 4));
    const bool primaryCharging = (flags & 0x10) != 0;
    const bool secondaryCharging = (flags & 0x20) != 0;
    out.caseCharging = (flags & 0x40) != 0;
    out.casePercent = NibbleToPercent(static_cast<uint8_t>(flags & 0x0F));

    if (m->single) {
        out.singleUnit = true;
        out.single = primary >= 0 ? primary : secondary;
        out.leftCharging = primaryCharging || secondaryCharging;
        out.casePercent = -1;
        out.caseCharging = false;
        return out.single >= 0;
    }
    out.left = primaryIsLeft ? primary : secondary;
    out.right = primaryIsLeft ? secondary : primary;
    out.leftCharging = primaryIsLeft ? primaryCharging : secondaryCharging;
    out.rightCharging = primaryIsLeft ? secondaryCharging : primaryCharging;
    return out.left >= 0 || out.right >= 0 || out.casePercent >= 0;
}

const wchar_t* AppleModelName(uint16_t model) {
    const AppleModel* m = FindModel(model);
    return m ? m->name : nullptr;
}

AppleAudioFamily AppleModelFamily(uint16_t model) {
    const AppleModel* m = FindModel(model);
    return m ? m->family : AppleAudioFamily::Unknown;
}

AppleAudioFamily AppleFamilyFromName(const std::wstring& name) {
    const std::wstring s = Lower(name);
    if (s.find(L"airpods max") != std::wstring::npos) return AppleAudioFamily::AirPodsMax;
    if (s.find(L"airpods pro") != std::wstring::npos) return AppleAudioFamily::AirPodsPro;
    if (s.find(L"airpods") != std::wstring::npos) return AppleAudioFamily::AirPods;
    if (s.find(L"beats") != std::wstring::npos) return AppleAudioFamily::Beats;
    return AppleAudioFamily::Unknown;
}

int ApplePodsMainPercent(const ApplePodsStatus& s) {
    if (s.singleUnit) return s.single;
    if (s.left >= 0 && s.right >= 0) return std::min(s.left, s.right);
    if (s.left >= 0) return s.left;
    return s.right;  // -1 when only the case is known
}

bool ApplePodsCharging(const ApplePodsStatus& s) {
    if (s.singleUnit) return s.leftCharging;
    // The card follows the pods: charging only while every known pod charges in the case.
    const bool l = s.left < 0 || s.leftCharging;
    const bool r = s.right < 0 || s.rightCharging;
    return (s.left >= 0 || s.right >= 0) && l && r;
}

std::wstring FormatApplePodsParts(const ApplePodsStatus& s) {
    if (s.singleUnit) return {};
    std::wstring out;
    auto add = [&](const wchar_t* label, int pct) {
        if (pct < 0) return;
        if (!out.empty()) out += L" · ";
        out += label;
        out += std::to_wstring(pct);
    };
    add((Tr("battery.part.left") + L" ").c_str(), s.left);
    add((Tr("battery.part.right") + L" ").c_str(), s.right);
    add((Tr("battery.part.case") + L" ").c_str(), s.casePercent);
    return out;
}

bool AppleScanSchedule::ShouldStart(uint64_t nowMs, bool newlyConnected, bool onDemand) {
    if (!newlyConnected && Scanning(nowMs)) return false;
    const uint64_t gap = onDemand ? kOnDemandGapMs : kRescanMs;
    if (!newlyConnected && startMs_ != 0 && nowMs - startMs_ < gap) return false;
    startMs_ = nowMs;
    return true;
}

bool IsBetterAppleSample(const AppleSampleRank& candidate, const AppleSampleRank& best) {
    const uint64_t apart = candidate.tickMs > best.tickMs ? candidate.tickMs - best.tickMs : best.tickMs - candidate.tickMs;
    if (apart > AppleScanSchedule::kWindowMs) return candidate.tickMs > best.tickMs;
    return candidate.rssi > best.rssi;
}

} // namespace tamado
