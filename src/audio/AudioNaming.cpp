#include "audio/AudioNaming.h"

#include <algorithm>
#include <array>

#include "app/I18n.h"

namespace tamado {

namespace {

// Case folding for ASCII and Cyrillic, enough for device names and the category lists.
wchar_t Fold(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c - L'A' + L'a');
    if (c >= 0x0410 && c <= 0x042F) return static_cast<wchar_t>(c + 0x20);  // А..Я
    if (c == 0x0401) return 0x0451;                                         // Ё
    return c;
}

bool EqualsFolded(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (Fold(a[i]) != Fold(b[i])) return false;
    }
    return true;
}

bool StartsWithFolded(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && EqualsFolded(s.substr(0, prefix.size()), prefix);
}

bool IsSpace(wchar_t c) {
    return c == L' ' || c == L'\t' || c == 0x00A0;
}

bool IsDigit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

std::wstring Trim(std::wstring s) {
    size_t b = 0;
    while (b < s.size() && IsSpace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && IsSpace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

void CollapseSpaces(std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    bool prevSpace = false;
    for (const wchar_t c : s) {
        const bool sp = IsSpace(c);
        if (sp && prevSpace) continue;
        out.push_back(sp ? L' ' : c);
        prevSpace = sp;
    }
    s = Trim(std::move(out));
}

void TrimTrailingSeparators(std::wstring& s) {
    while (!s.empty() && (IsSpace(s.back()) || s.back() == L'-' || s.back() == L',' || s.back() == L'_')) s.pop_back();
}

void EraseAllFolded(std::wstring& s, std::wstring_view token) {
    for (size_t i = 0; i + token.size() <= s.size();) {
        if (EqualsFolded(std::wstring_view(s).substr(i, token.size()), token)) {
            s.erase(i, token.size());
        } else {
            ++i;
        }
    }
}

// "2- USB PnP Sound Device" -> "USB PnP Sound Device"; "Динамики (2)" -> "Динамики"; ®, ™, (R), (TM).
std::wstring LightClean(std::wstring_view raw) {
    std::wstring s = Trim(std::wstring(raw));

    size_t i = 0;
    while (i < s.size() && IsDigit(s[i])) ++i;
    if (i > 0) {
        size_t j = i;
        while (j < s.size() && IsSpace(s[j])) ++j;
        if (j < s.size() && s[j] == L'-') {
            ++j;
            const size_t afterDash = j;
            while (j < s.size() && IsSpace(s[j])) ++j;
            // Windows numbers duplicates as "2- Name"; "3-D Sound" (no space after the dash) stays.
            if (j > afterDash && j < s.size()) s.erase(0, j);
        }
    }

    if (!s.empty() && s.back() == L')') {
        const size_t open = s.rfind(L'(');
        if (open != std::wstring::npos && open + 2 < s.size()) {
            bool digits = true;
            for (size_t k = open + 1; k + 1 < s.size(); ++k) digits = digits && IsDigit(s[k]);
            if (digits) s.erase(open);
        }
    }

    for (const std::wstring_view mark : {std::wstring_view(L"(R)"), std::wstring_view(L"(TM)"),
                                          std::wstring_view(L"\u00AE"), std::wstring_view(L"\u2122")}) {
        EraseAllFolded(s, mark);
    }
    CollapseSpaces(s);
    TrimTrailingSeparators(s);
    return s;
}

// The content of the last "(...)" of "Наушники гарнитуры (G435 Wireless Gaming Headset)".
std::wstring LastParenthesized(std::wstring_view s) {
    if (s.empty() || s.back() != L')') return {};
    int depth = 0;
    for (size_t i = s.size(); i-- > 0;) {
        if (s[i] == L')') ++depth;
        else if (s[i] == L'(' && --depth == 0) return std::wstring(s.substr(i + 1, s.size() - i - 2));
    }
    return {};
}

enum class AudioCategoryKind {
    Speakers,
    Speaker,
    Headphones,
    Headset,
    Microphone,
    LineOut,
    LineIn,
    DigitalOut,
    Spdif
};

struct TemplateCategoryEntry {
    std::wstring_view raw;
    AudioCategoryKind kind;
};

// Extensible table of template categories Windows and drivers ship verbatim (RU + EN; ready for DE/ES/FR).
// Verbose templates like "Microphone Array" are shortened so the mic pill never clips.
constexpr std::array<TemplateCategoryEntry, 37> kTemplateCategories = {{
    // Russian Windows / driver strings
    {L"\u0434\u0438\u043d\u0430\u043c\u0438\u043a\u0438", AudioCategoryKind::Speakers},
    {L"\u0434\u0438\u043d\u0430\u043c\u0438\u043a", AudioCategoryKind::Speaker},
    {L"\u043d\u0430\u0443\u0448\u043d\u0438\u043a\u0438", AudioCategoryKind::Headphones},
    {L"\u043d\u0430\u0443\u0448\u043d\u0438\u043a\u0438 \u0433\u0430\u0440\u043d\u0438\u0442\u0443\u0440\u044b", AudioCategoryKind::Headphones},
    {L"\u0433\u043e\u043b\u043e\u0432\u043d\u043e\u0439 \u0442\u0435\u043b\u0435\u0444\u043e\u043d", AudioCategoryKind::Headset},
    {L"\u0433\u0430\u0440\u043d\u0438\u0442\u0443\u0440\u0430", AudioCategoryKind::Headset},
    {L"\u0433\u043e\u043b\u043e\u0432\u043d\u0430\u044f \u0433\u0430\u0440\u043d\u0438\u0442\u0443\u0440\u0430", AudioCategoryKind::Headset},
    {L"\u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d", AudioCategoryKind::Microphone},
    {L"\u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d \u0433\u0430\u0440\u043d\u0438\u0442\u0443\u0440\u044b", AudioCategoryKind::Microphone},
    {L"\u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d\u043d\u044b\u0439 \u043c\u0430\u0441\u0441\u0438\u0432", AudioCategoryKind::Microphone},
    {L"\u043c\u0430\u0441\u0441\u0438\u0432 \u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d\u043e\u0432", AudioCategoryKind::Microphone},
    {L"\u0432\u0441\u0442\u0440\u043e\u0435\u043d\u043d\u044b\u0439 \u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d", AudioCategoryKind::Microphone},
    {L"\u0432\u043d\u0435\u0448\u043d\u0438\u0439 \u043c\u0438\u043a\u0440\u043e\u0444\u043e\u043d", AudioCategoryKind::Microphone},
    {L"\u043b\u0438\u043d\u0435\u0439\u043d\u044b\u0439 \u0432\u044b\u0445\u043e\u0434", AudioCategoryKind::LineOut},
    {L"\u043b\u0438\u043d\u0435\u0439\u043d\u044b\u0439 \u0432\u0445\u043e\u0434", AudioCategoryKind::LineIn},
    {L"\u0446\u0438\u0444\u0440\u043e\u0432\u043e\u0439 \u0432\u044b\u0445\u043e\u0434", AudioCategoryKind::DigitalOut},
    {L"\u0446\u0438\u0444\u0440\u043e\u0432\u043e\u0435 \u0430\u0443\u0434\u0438\u043e (s/pdif)", AudioCategoryKind::Spdif},
    {L"\u0446\u0438\u0444\u0440\u043e\u0432\u043e\u0439 \u0430\u0443\u0434\u0438\u043e\u0438\u043d\u0442\u0435\u0440\u0444\u0435\u0439\u0441 (s/pdif)", AudioCategoryKind::Spdif},
    // English Windows / driver strings (drivers often ship them even on non-English systems)
    {L"speakers", AudioCategoryKind::Speakers},
    {L"speaker", AudioCategoryKind::Speaker},
    {L"headphones", AudioCategoryKind::Headphones},
    {L"headphone", AudioCategoryKind::Headphones},
    {L"headset", AudioCategoryKind::Headset},
    {L"headset earphone", AudioCategoryKind::Headset},
    {L"headset microphone", AudioCategoryKind::Microphone},
    {L"earphones", AudioCategoryKind::Headphones},
    {L"microphone", AudioCategoryKind::Microphone},
    {L"microphone array", AudioCategoryKind::Microphone},
    {L"internal microphone", AudioCategoryKind::Microphone},
    {L"external microphone", AudioCategoryKind::Microphone},
    {L"line out", AudioCategoryKind::LineOut},
    {L"line in", AudioCategoryKind::LineIn},
    {L"line", AudioCategoryKind::LineOut},
    {L"digital output", AudioCategoryKind::DigitalOut},
    {L"digital audio (s/pdif)", AudioCategoryKind::Spdif},
    {L"spdif out", AudioCategoryKind::Spdif},
    {L"s/pdif out", AudioCategoryKind::Spdif},
}};

std::wstring LocalizedAudioCategoryLabel(AudioCategoryKind kind) {
    switch (kind) {
    case AudioCategoryKind::Speakers:   return Tr("audio.cat.speakers");
    case AudioCategoryKind::Speaker:    return Tr("audio.cat.speaker");
    case AudioCategoryKind::Headphones: return Tr("audio.cat.headphones");
    case AudioCategoryKind::Headset:    return Tr("audio.cat.headset");
    case AudioCategoryKind::Microphone: return Tr("audio.cat.microphone");
    case AudioCategoryKind::LineOut:    return Tr("audio.cat.line_out");
    case AudioCategoryKind::LineIn:     return Tr("audio.cat.line_in");
    case AudioCategoryKind::DigitalOut: return Tr("audio.cat.digital");
    case AudioCategoryKind::Spdif:      return L"S/PDIF";
    }
    return {};
}

const TemplateCategoryEntry* FindTemplateAudioCategory(std::wstring_view cleanDesc) {
    for (const auto& entry : kTemplateCategories) {
        if (EqualsFolded(cleanDesc, entry.raw)) return &entry;
    }
    return nullptr;
}

// Repeated vendor tails, longest first so "Wireless Gaming Headset" wins over "Headset" variants.
constexpr std::array<std::wstring_view, 18> kNoiseTails = {
    L"Wireless Gaming Headset", L"High Definition Audio Device", L"Hands-Free AG Audio", L"Virtual Audio Device",
    L"High Definition Audio", L"Wireless Headset", L"USB Audio Device", L"Gaming Headset", L"Hands-Free AG",
    L"Sound Device", L"Audio Device", L"Hands-Free", L"USB Audio", L"HD Audio", L"Stereo", L"Device",
    L"(SST)", L"Audio",
};

} // namespace

AudioBus ClassifyAudioBus(std::wstring_view enumeratorName) {
    if (EqualsFolded(enumeratorName, L"HDAUDIO") || EqualsFolded(enumeratorName, L"INTELAUDIO") ||
        EqualsFolded(enumeratorName, L"ACP") || EqualsFolded(enumeratorName, L"AMDACP")) {
        return AudioBus::Internal;
    }
    if (StartsWithFolded(enumeratorName, L"USB")) return AudioBus::Usb;
    if (StartsWithFolded(enumeratorName, L"BTH")) return AudioBus::Bluetooth;
    if (EqualsFolded(enumeratorName, L"ROOT") || EqualsFolded(enumeratorName, L"SWD") || EqualsFolded(enumeratorName, L"SW")) {
        return AudioBus::Virtual;
    }
    return AudioBus::Other;
}

AudioFormFactor ToAudioFormFactor(uint32_t raw) {
    return raw <= static_cast<uint32_t>(AudioFormFactor::Unknown) ? static_cast<AudioFormFactor>(raw) : AudioFormFactor::Unknown;
}

bool IsTemplateAudioCategory(std::wstring_view deviceDesc) {
    const std::wstring clean = LightClean(deviceDesc);
    if (clean.empty()) return true;
    return FindTemplateAudioCategory(clean) != nullptr;
}

std::wstring CleanAudioName(std::wstring_view raw) {
    std::wstring s = LightClean(raw);
    bool changed = true;
    while (changed) {
        changed = false;
        for (const std::wstring_view tail : kNoiseTails) {
            if (s.size() < tail.size()) continue;
            const size_t at = s.size() - tail.size();
            if (!EqualsFolded(std::wstring_view(s).substr(at), tail)) continue;
            if (at > 0 && !IsSpace(s[at - 1]) && s[at - 1] != L'-' && tail.front() != L'(') continue;  // whole words only
            std::wstring candidate = s.substr(0, at);
            TrimTrailingSeparators(candidate);
            if (candidate.size() < 3) continue;  // safeguard: never strip a name down to nothing
            s = std::move(candidate);
            changed = true;
            break;
        }
    }
    return s;
}

std::wstring FormatShortAudioDeviceName(const AudioNameSource& src) {
    const std::wstring desc = LightClean(src.deviceDesc);
    const TemplateCategoryEntry* tpl = desc.empty() ? nullptr : FindTemplateAudioCategory(desc);
    // 1. A user rename, an HDMI monitor ("Q24V4W1G5") or a mixer channel ("SteelSeries Sonar - Gaming").
    if (!desc.empty() && !tpl) return desc;
    const std::wstring shortDesc = tpl ? LocalizedAudioCategoryLabel(tpl->kind) : desc;
    // 2. The PC's own codec: "Динамики (Realtek(R) Audio)" reads better as "Динамики" than "Realtek".
    if (src.bus == AudioBus::Internal && !shortDesc.empty()) return shortDesc;
    // 3. External device: its product name.
    std::wstring iface(src.interfaceName);
    if (iface.empty()) iface = LastParenthesized(src.friendlyName);
    const std::wstring product = CleanAudioName(iface);
    // A bare generic word ("Audio", "USB") tells less than the category itself.
    const bool generic = EqualsFolded(product, L"Audio") || EqualsFolded(product, L"Sound") ||
                         EqualsFolded(product, L"Device") || EqualsFolded(product, L"USB") ||
                         EqualsFolded(product, L"Headset") || EqualsFolded(product, L"Speakers");
    if (product.size() >= 2 && !(generic && !shortDesc.empty())) return product;
    if (!shortDesc.empty()) return shortDesc;
    const std::wstring full = LightClean(src.friendlyName);
    return full.empty() ? Tr("audio.device_fallback") : full;
}

namespace {

std::wstring BusTag(AudioBus bus) {
    switch (bus) {
    case AudioBus::Usb: return L"USB";
    case AudioBus::Bluetooth: return L"BT";
    case AudioBus::Virtual: return Tr("audio.tag.virtual");
    default: return {};
    }
}

std::wstring FormFactorTag(AudioFormFactor f) {
    switch (f) {
    case AudioFormFactor::Speakers: return Tr("audio.tag.speakers");
    case AudioFormFactor::Headphones: return Tr("audio.tag.headphones");
    case AudioFormFactor::Headset:
    case AudioFormFactor::Handset: return Tr("audio.tag.headset");
    case AudioFormFactor::LineLevel: return Tr("audio.tag.line");
    case AudioFormFactor::Spdif:
    case AudioFormFactor::DigitalPassthrough: return L"S/PDIF";
    case AudioFormFactor::DigitalAudioDisplay: return L"HDMI";
    case AudioFormFactor::Microphone: return Tr("audio.tag.mic");
    case AudioFormFactor::RemoteNetworkDevice: return Tr("audio.tag.network");
    default: return {};
    }
}

} // namespace

void ResolveAudioShortNameCollisions(std::vector<AudioShortNameItem>& items) {
    std::vector<bool> done(items.size(), false);
    for (size_t i = 0; i < items.size(); ++i) {
        if (done[i]) continue;
        std::vector<size_t> group{i};
        for (size_t j = i + 1; j < items.size(); ++j) {
            if (!done[j] && EqualsFolded(items[i].shortName, items[j].shortName)) group.push_back(j);
        }
        for (const size_t g : group) done[g] = true;
        if (group.size() < 2) continue;

        const auto applyIfDistinct = [&](auto tagOf) {
            std::vector<std::wstring> tags;
            for (const size_t g : group) tags.push_back(tagOf(items[g]));
            for (size_t a = 0; a < tags.size(); ++a) {
                for (size_t b = a + 1; b < tags.size(); ++b) {
                    if (tags[a] == tags[b]) return false;
                }
            }
            for (size_t k = 0; k < group.size(); ++k) {
                if (!tags[k].empty()) items[group[k]].shortName += L" · " + tags[k];
            }
            return true;
        };
        if (applyIfDistinct([](const AudioShortNameItem& it) { return BusTag(it.bus); })) continue;
        if (applyIfDistinct([](const AudioShortNameItem& it) { return FormFactorTag(it.formFactor); })) continue;
        for (size_t k = 1; k < group.size(); ++k) {
            items[group[k]].shortName += L" " + std::to_wstring(k + 1);
        }
    }
}

bool IsHeadWornAudio(AudioFormFactor formFactor) {
    return formFactor == AudioFormFactor::Headphones || formFactor == AudioFormFactor::Headset ||
           formFactor == AudioFormFactor::Handset;
}

} // namespace tamado
