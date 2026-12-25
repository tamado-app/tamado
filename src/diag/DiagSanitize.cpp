#include "diag/DiagSanitize.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cwctype>

#include "ai/MiniJson.h"

namespace tamado::diag {

namespace {

// Length-preserving. std::towlower only knows ASCII in the default "C" locale, so a Cyrillic user name in
// another case would have stayed in the report.
std::wstring ToLower(std::wstring_view s) {
    std::wstring out(s);
    if (!out.empty()) {
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, s.data(), static_cast<int>(s.size()), out.data(),
                      static_cast<int>(out.size()), nullptr, nullptr, 0);
    }
    return out;
}

bool IsWordChar(wchar_t ch) {
    return std::iswalnum(ch) != 0;
}

// Case-insensitive replacement of every occurrence of `needle` (`wholeWord`: not inside a longer word).
void ReplaceAllInsensitive(std::wstring& text, const std::wstring& needle, const std::wstring& replacement,
                           bool wholeWord = false) {
    if (needle.empty()) return;
    const std::wstring lowNeedle = ToLower(needle);
    std::wstring low = ToLower(text);
    size_t pos = 0;
    while ((pos = low.find(lowNeedle, pos)) != std::wstring::npos) {
        const size_t end = pos + needle.size();
        if (wholeWord && ((pos > 0 && IsWordChar(text[pos - 1])) || (end < text.size() && IsWordChar(text[end])))) {
            pos = end;
            continue;
        }
        text.replace(pos, needle.size(), replacement);
        low.replace(pos, needle.size(), ToLower(replacement));
        pos += replacement.size();
    }
}

bool IsTokenChar(wchar_t ch) {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') ||
           ch == L'_' || ch == L'-' || ch == L'.' || ch == L'+' || ch == L'/' || ch == L'=';
}

bool StartsWith(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool LooksLikeSecret(std::wstring_view word) {
    static constexpr const wchar_t* kPrefixes[] = {
        L"sk-", L"sk_", L"ghp_", L"gho_", L"ghu_", L"ghs_", L"ghr_", L"github_pat_", L"xoxb-", L"xoxp-",
        L"xoxa-", L"xoxs-", L"AKIA", L"ASIA", L"AIza", L"ya29.", L"eyJ", L"glpat-", L"npm_", L"hf_"};
    for (const wchar_t* p : kPrefixes) {
        if (StartsWith(word, p) && word.size() >= 16) return true;
    }
    if (word.size() >= 32) {
        int digits = 0, letters = 0, dots = 0;
        for (wchar_t ch : word) {
            if (ch >= L'0' && ch <= L'9') ++digits;
            else if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')) ++letters;
            else if (ch == L'.') ++dots;
        }
        if (digits > 0 && letters > 0 && dots < 3) return true;  // long random run (keys, tokens, hashes)
    }
    return false;
}

void MaskTokens(std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    bool hideNext = false;
    size_t i = 0;
    while (i < text.size()) {
        if (!IsTokenChar(text[i])) {
            out.push_back(text[i]);
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && IsTokenChar(text[j])) ++j;
        const std::wstring_view word(text.data() + i, j - i);
        if (hideNext || LooksLikeSecret(word)) {
            out += L"[скрыто]";
            hideNext = false;
        } else {
            out.append(word);
            const std::wstring low = ToLower(word);
            hideNext = (low == L"bearer" || low == L"token" || low == L"apikey" || low == L"api_key" ||
                        low == L"password" || low == L"secret");
        }
        i = j;
    }
    text.swap(out);
}

void MaskUsersSegments(std::wstring& text) {
    // "...\Users\<name>\..." and "/Users/<name>/" -> <user>
    std::wstring low = ToLower(text);
    for (const wchar_t* marker : {L"\\users\\", L"/users/"}) {
        const std::wstring m(marker);
        size_t pos = 0;
        while ((pos = low.find(m, pos)) != std::wstring::npos) {
            const size_t nameStart = pos + m.size();
            size_t nameEnd = nameStart;
            while (nameEnd < text.size() && text[nameEnd] != L'\\' && text[nameEnd] != L'/' &&
                   text[nameEnd] != L'"' && text[nameEnd] != L' ' && text[nameEnd] != L'\n') {
                ++nameEnd;
            }
            const std::wstring seg = low.substr(nameStart, nameEnd - nameStart);
            if (nameEnd > nameStart && seg != L"<user>" && seg != L"public" && seg != L"default") {
                text.replace(nameStart, nameEnd - nameStart, L"<user>");
                low.replace(nameStart, nameEnd - nameStart, L"<user>");
            }
            pos = nameStart;
        }
    }
}

} // namespace

namespace {

// Brands and product lines: enough on their own to call the rest of the name a model.
constexpr std::wstring_view kStrongWords[] = {
    L"airpods", L"beats", L"powerbeats", L"sony", L"jbl", L"bose", L"marshall", L"sennheiser", L"jabra", L"ugreen",
    L"hitune", L"soundcore", L"anker", L"edifier", L"mifa", L"tronsmart", L"redmi", L"xiaomi", L"mi", L"huawei",
    L"freebuds", L"freeclip", L"freelace", L"honor", L"samsung", L"galaxy", L"oneplus", L"oppo", L"enco", L"realme", L"dizo", L"nothing", L"pixel", L"qcy",
    L"haylou", L"soundpeats", L"baseus", L"philips", L"panasonic", L"technics", L"audio-technica", L"akg",
    L"shokz", L"aftershokz", L"skullcandy", L"harman", L"kardon", L"yandex", L"яндекс", L"sber", L"logitech",
    L"logi", L"mx", L"microsoft", L"surface", L"xbox", L"dualsense", L"dualshock", L"keychron", L"nuphy", L"aula",
    L"royal", L"razer", L"steelseries", L"arctis", L"corsair", L"hyperx", L"asus", L"rog", L"hp",
    L"dell", L"lenovo", L"thinkpad", L"thinkplus", L"acer", L"rapoo", L"a4tech", L"bloody", L"ajazz", L"darmoshark",
    L"attack", L"pebble", L"creative", L"tozo", L"cmf", L"defender", L"sven", L"urbanears", L"denon", L"jvc",
    L"pioneer", L"bang", L"olufsen", L"beoplay", L"beosound", L"fiio", L"moondrop", L"kz", L"epos", L"plantronics",
    L"poly", L"magic", L"apple",
};

// Words of model names that mean nothing (or a person: "Max") alone: kept only right after a model word.
constexpr std::wstring_view kModelWords[] = {
    L"pro", L"max", L"air", L"plus", L"mini", L"ultra", L"lite", L"neo", L"nano", L"go", L"studio", L"solo", L"flex",
    L"fit", L"buds", L"bud", L"live", L"tune", L"flip", L"charge", L"xtreme", L"clip", L"boombox", L"partybox", L"pulse",
    L"wave", L"beam", L"vibe", L"quantum", L"quietcomfort", L"soundlink", L"sport", L"earbuds", L"earbud", L"ear",
    L"stick", L"momentum", L"elite", L"evolve", L"evolve2", L"liberty", L"life", L"space", L"motion", L"boom", L"major",
    L"minor", L"emberton", L"willen", L"stanmore", L"acton", L"woburn", L"master", L"keys", L"anywhere", L"ergo",
    L"vertical", L"pop", L"signature", L"lift", L"craft", L"triathlon", L"wireless", L"controller", L"elite",
    L"edge", L"shark", L"kb", L"tws", L"anc", L"nc", L"bt", L"se", L"gen", L"generation", L"trackpad",
    L"keyboard", L"mouse", L"open", L"openrun", L"openmove", L"nova", L"cloud", L"deathadder", L"viper", L"basilisk",
    L"barracuda", L"kraken", L"станция", L"station", L"link", L"linkbuds", L"nord", L"ult", L"core", L"fe", L"ace", L"active", L"one", L"series", L"headset",
    L"headphones", L"speaker", L"new", L"classic", L"slim", L"business", L"precision", L"modern", L"designer",
};

// Neutral words that identify neither a model nor a person.
constexpr std::wstring_view kGenericWords[] = {
    L"наушники", L"наушник", L"гарнитура", L"гарнитуры", L"микрофон", L"динамики", L"динамик", L"колонка",
    L"клавиатура", L"мышь", L"устройство", L"геймпад", L"headphones", L"headphone", L"headset", L"earphones",
    L"earbuds", L"speaker", L"speakers", L"microphone", L"keyboard", L"mouse", L"gamepad", L"controller",
    L"wireless", L"bluetooth", L"stereo", L"hands-free", L"ag", L"audio", L"device", L"hid", L"le", L"ble", L"bt",
    L"avrcp", L"transport", L"input",
};

template <size_t N>
bool InList(const std::wstring_view (&list)[N], std::wstring_view word) {
    return std::find(std::begin(list), std::end(list), word) != std::end(list);
}

bool IsAsciiLetter(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

bool IsAsciiDigit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

// "1000XM5", "T450BT", "Q30", "3S", "5.0", "Max5c": digits with letter runs of at most two characters or
// known model words. "Ivan95" is not a code. Input: lowercase.
bool IsModelCode(std::wstring_view word) {
    if (word.empty() || word.size() > 12) return false;
    bool digit = false;
    for (size_t i = 0; i < word.size();) {
        if (IsAsciiDigit(word[i])) {
            digit = true;
            ++i;
        } else if (word[i] == L'.' && i > 0) {
            ++i;
        } else if (IsAsciiLetter(word[i])) {
            size_t j = i;
            while (j < word.size() && IsAsciiLetter(word[j])) ++j;
            const auto run = word.substr(i, j - i);
            if (run.size() > 2 && !InList(kModelWords, run) && !InList(kStrongWords, run)) return false;
            i = j;
        } else {
            return false;
        }
    }
    return digit;
}

// Model families named by a prefix, without a brand: "WH-1000XM5", "G435", "MDR-XB950".
bool IsStandaloneModelCode(std::wstring_view word) {
    for (const std::wstring_view prefix : {std::wstring_view(L"wh-"), std::wstring_view(L"wf-"), std::wstring_view(L"wi-"),
                                           std::wstring_view(L"srs-"), std::wstring_view(L"mdr-"), std::wstring_view(L"ath-")}) {
        if (word.size() > prefix.size() && word.substr(0, prefix.size()) == prefix) {
            const auto rest = word.substr(prefix.size());
            return IsModelCode(rest);
        }
    }
    for (const std::wstring_view exact : {std::wstring_view(L"g435"), std::wstring_view(L"k380"), std::wstring_view(L"k480"),
                                          std::wstring_view(L"m720"), std::wstring_view(L"qc35"), std::wstring_view(L"qc45")}) {
        if (word == exact) return true;
    }
    return false;
}

struct NameWord {
    std::wstring text;
    std::wstring low;
    bool afterBreak = false;  // something other than spaces separates it from the previous word
    bool possessive = false;  // "Marshall's": an owner, even if the word is also a brand
};

std::vector<NameWord> SplitName(std::wstring_view name) {
    std::vector<NameWord> words;
    bool brk = true;
    size_t i = 0;
    while (i < name.size()) {
        const wchar_t c = name[i];
        if (!IsWordChar(c)) {
            if (!std::iswspace(c) && c != L'_') brk = true;
            ++i;
            continue;
        }
        size_t j = i;
        while (j < name.size() &&
               (IsWordChar(name[j]) || ((name[j] == L'-' || name[j] == L'.') && j + 1 < name.size() && IsWordChar(name[j + 1])))) {
            ++j;
        }
        NameWord w;
        w.text.assign(name.substr(i, j - i));
        w.low = ToLower(w.text);
        w.afterBreak = brk;
        if (j + 1 < name.size() && (name[j] == L'\'' || name[j] == 0x2019) && (name[j + 1] == L's' || name[j + 1] == L'S') &&
            (j + 2 == name.size() || !IsWordChar(name[j + 2]))) {
            w.possessive = true;
            j += 2;
        }
        brk = false;
        // "AULA-F75": a brand glued to its model.
        const size_t dash = w.low.find(L'-');
        if (dash != std::wstring::npos && !w.possessive && !InList(kStrongWords, w.low) && !InList(kGenericWords, w.low) &&
            !IsStandaloneModelCode(w.low)) {
            size_t from = 0;
            bool first = true;
            while (from <= w.low.size()) {
                const size_t to = std::min(w.low.find(L'-', from), w.low.size());
                NameWord part;
                part.text = w.text.substr(from, to - from);
                part.low = w.low.substr(from, to - from);
                part.afterBreak = first && w.afterBreak;
                first = false;
                if (!part.low.empty()) words.push_back(std::move(part));
                from = to + 1;
            }
        } else {
            words.push_back(std::move(w));
        }
        i = j;
    }
    return words;
}

// Marks the words that belong to a recognized model.
std::vector<bool> MarkModelWords(const std::vector<NameWord>& words) {
    std::vector<bool> keep(words.size(), false);
    for (size_t i = 0; i < words.size(); ++i) {
        const auto& w = words[i];
        if (w.possessive) continue;
        if (InList(kStrongWords, w.low) || IsStandaloneModelCode(w.low)) {
            keep[i] = true;
        } else if (i > 0 && keep[i - 1] && !w.afterBreak) {
            keep[i] = InList(kModelWords, w.low) || IsModelCode(w.low);
        }
    }
    return keep;
}

} // namespace

std::wstring BluetoothModelName(std::wstring_view name) {
    const auto words = SplitName(name);
    const auto keep = MarkModelWords(words);
    std::wstring out;
    for (size_t i = 0; i < words.size(); ++i) {
        if (!keep[i]) continue;
        if (!out.empty()) out += L' ';
        out += words[i].text;
    }
    return out;
}

bool HasPersonalPart(std::wstring_view name) {
    const auto words = SplitName(name);
    const auto keep = MarkModelWords(words);
    for (size_t i = 0; i < words.size(); ++i) {
        if (words[i].possessive) return true;
        if (!keep[i] && !InList(kGenericWords, words[i].low)) return true;
    }
    return false;
}

std::wstring AnonymizeBluetoothName(std::wstring_view name, std::wstring_view category, std::wstring_view hash) {
    if (name.empty() || !HasPersonalPart(name)) return std::wstring(name);
    const std::wstring cat(category.empty() ? std::wstring_view(L"устройство") : category);
    const std::wstring id = hash.empty() ? std::wstring() : L"#" + std::wstring(hash);
    const std::wstring model = BluetoothModelName(name);
    if (model.empty()) return L"Bluetooth-" + cat + (id.empty() ? L"" : L" " + id);
    return model + L" (BT, " + cat + (id.empty() ? L"" : L", " + id) + L")";
}

std::wstring SanitizeDiagText(std::wstring_view input, const DiagPrivacyContext& ctx) {
    std::wstring text(input);
    for (const auto& [name, label] : ctx.bluetoothNames) ReplaceAllInsensitive(text, name, label, true);
    if (ctx.userProfile.size() >= 4) ReplaceAllInsensitive(text, ctx.userProfile, L"%USERPROFILE%");
    MaskUsersSegments(text);
    // Longer names first, so "DESKTOP-IVAN" is replaced before a user name "ivan" inside it.
    std::vector<std::pair<std::wstring, std::wstring>> names;
    if (ctx.computerName.size() >= 2) names.push_back({ctx.computerName, L"<pc>"});
    if (ctx.userDomain.size() >= 2 && ToLower(ctx.userDomain) != ToLower(ctx.computerName)) {
        names.push_back({ctx.userDomain, L"<domain>"});
    }
    if (ctx.userName.size() >= 2) names.push_back({ctx.userName, L"<user>"});
    std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    // A short name ("an", "max") is replaced only as a whole word: "Standard" and "Maximum" stay readable.
    for (const auto& [name, placeholder] : names) ReplaceAllInsensitive(text, name, placeholder, name.size() < 4);
    MaskTokens(text);
    return text;
}

std::string SaltedShortHash(std::string_view salt, std::wstring_view value) {
    if (value.empty()) return {};
    const std::string utf8 = WideToUtf8(std::wstring(value));
    std::string input(salt);
    input += utf8;
    std::array<uint8_t, 32> digest{};
    BCRYPT_ALG_HANDLE alg = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        ok = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(input.data()), static_cast<ULONG>(input.size()),
                        digest.data(), static_cast<ULONG>(digest.size())) == 0;
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    if (!ok) return "00000000";
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < 4; ++i) {
        out.push_back(kHex[(digest[i] >> 4) & 0xF]);
        out.push_back(kHex[digest[i] & 0xF]);
    }
    return out;
}

std::string MakeDiagSalt() {
    std::array<uint8_t, 16> buf{};
    if (BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        const ULONGLONG t = GetTickCount64() ^ (static_cast<ULONGLONG>(GetCurrentProcessId()) << 32);
        for (size_t i = 0; i < buf.size(); ++i) buf[i] = static_cast<uint8_t>((t >> ((i % 8) * 8)) ^ (i * 37));
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : buf) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

std::string JsonQuote(std::wstring_view text) {
    return "\"" + EscapeJsonString(WideToUtf8(std::wstring(text))) + "\"";
}

uint32_t Crc32(const uint8_t* data, size_t len) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

std::string BuildStoredZip(const std::vector<ZipEntry>& entries, uint16_t dosTime, uint16_t dosDate) {
    std::string out;
    std::string central;
    auto put16 = [](std::string& s, uint16_t v) {
        s.push_back(static_cast<char>(v & 0xFF));
        s.push_back(static_cast<char>((v >> 8) & 0xFF));
    };
    auto put32 = [](std::string& s, uint32_t v) {
        for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    for (const auto& e : entries) {
        const uint32_t crc = Crc32(reinterpret_cast<const uint8_t*>(e.data.data()), e.data.size());
        const uint32_t size = static_cast<uint32_t>(e.data.size());
        const uint32_t offset = static_cast<uint32_t>(out.size());
        put32(out, 0x04034b50u);
        put16(out, 20);
        put16(out, 0x0800);  // UTF-8 names
        put16(out, 0);       // stored
        put16(out, dosTime);
        put16(out, dosDate);
        put32(out, crc);
        put32(out, size);
        put32(out, size);
        put16(out, static_cast<uint16_t>(e.name.size()));
        put16(out, 0);
        out += e.name;
        out += e.data;

        put32(central, 0x02014b50u);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, 0);
        put16(central, dosTime);
        put16(central, dosDate);
        put32(central, crc);
        put32(central, size);
        put32(central, size);
        put16(central, static_cast<uint16_t>(e.name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, offset);
        central += e.name;
    }
    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    out += central;
    put32(out, 0x06054b50u);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint16_t>(entries.size()));
    put16(out, static_cast<uint16_t>(entries.size()));
    put32(out, static_cast<uint32_t>(central.size()));
    put32(out, cdOffset);
    put16(out, 0);
    return out;
}

std::wstring FormatBleUuid(uint32_t data1, uint16_t data2, uint16_t data3, const uint8_t data4[8]) {
    static constexpr uint8_t kBluetoothBaseTail[8] = {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB};
    if ((data1 & 0xFFFF0000u) == 0 && data2 == 0x0000u && data3 == 0x1000u &&
        std::equal(std::begin(kBluetoothBaseTail), std::end(kBluetoothBaseTail), data4)) {
        wchar_t buf[16]{};
        swprintf_s(buf, L"0x%04X", static_cast<unsigned>(data1 & 0xFFFFu));
        return buf;
    }
    wchar_t buf[64]{};
    swprintf_s(buf, L"%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
               data1, data2, data3,
               data4[0], data4[1], data4[2], data4[3],
               data4[4], data4[5], data4[6], data4[7]);
    return buf;
}

bool IsListenHidCandidate(
    const wireless::HidCollectionInfo& c,
    const std::vector<wireless::DeviceProfile>& profiles) {
    if (c.inLen <= 0) return false;
    if (wireless::IsForbiddenCollection(c, profiles)) return false;
    // Never capture standard keyboard/mouse/system/media keys.
    if (c.usagePage == 0x0007) return false;
    if (c.usagePage == 0x0001) {
        return c.usage == 0x0004 || c.usage == 0x0005; // joystick / gamepad only
    }
    if (c.usagePage == 0x000C && c.usage == 0x0001) return false; // consumer media keys
    if (c.usagePage >= 0xFF00) return true; // vendor-defined pages
    if (c.usagePage == 0x0006 || c.usagePage == 0x0084 || c.usagePage == 0x0085 || !c.batteryUsages.empty()) {
        return true; // generic device / power / battery collections
    }
    // Non-standard input channels (e.g., MI_02 000A:0000 with inLen >= 4 used by 2.4 GHz receivers).
    return c.inLen >= 4;
}

} // namespace tamado::diag
