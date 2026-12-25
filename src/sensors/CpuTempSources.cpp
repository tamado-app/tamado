#include "sensors/CpuTempSources.h"

#include "ai/MiniJson.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <limits>

namespace tamado {

namespace {

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::wstring ToLowerWideAscii(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        out.push_back(static_cast<wchar_t>(std::towlower(c)));
    }
    return out;
}

bool ContainsAscii(std::string_view haystackLower, std::string_view needleLower) {
    return haystackLower.find(needleLower) != std::string_view::npos;
}

bool ContainsWide(std::wstring_view haystackLower, std::wstring_view needleLower) {
    return haystackLower.find(needleLower) != std::wstring_view::npos;
}

std::string_view FixedCharView(const char* buf, size_t maxLen) {
    size_t len = 0;
    while (len < maxLen && buf[len] != '\0') ++len;
    return std::string_view(buf, len);
}

double FahrenheitToCelsius(double f) {
    return (f - 32.0) * (5.0 / 9.0);
}

bool IsFahrenheitUnit(std::string_view unit) {
    const std::string low = ToLowerAscii(unit);
    return ContainsAscii(low, "f") && !ContainsAscii(low, "c");
}

bool IsTemperatureUnit(std::string_view unit) {
    const std::string low = ToLowerAscii(unit);
    if (low.empty()) return false;
    if (ContainsAscii(low, "%") || ContainsAscii(low, "hz") ||
        ContainsAscii(low, "rpm") || ContainsAscii(low, "fps") ||
        ContainsAscii(low, "mb") || ContainsAscii(low, "gb") ||
        ContainsAscii(low, "ms") || ContainsAscii(low, "mv") ||
        low == "w" || low == "v") {
        return false;
    }
    const bool hasDeg = ContainsAscii(low, "\xc2\xb0") || ContainsAscii(low, "\xb0");
    return hasDeg || low == "c" || low == "f" ||
           ContainsAscii(low, "celsius") || ContainsAscii(low, "fahrenheit");
}

// Parses a localized number string such as "45.2 °C", "45,2 °C", "113.0 °F", or "52".
// Rejects non-temperature units (%, V, W, MHz, RPM) when a unit suffix is present.
bool ParseTempString(std::string_view raw, bool requireTempUnit, double& outCelsius) {
    size_t i = 0;
    while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i]))) ++i;
    if (i >= raw.size()) return false;

    std::string numBuf;
    numBuf.reserve(24);
    if (raw[i] == '+' || raw[i] == '-') {
        numBuf.push_back(raw[i++]);
    }
    bool sawDigit = false;
    bool sawDot = false;
    while (i < raw.size()) {
        const char ch = raw[i];
        if (ch >= '0' && ch <= '9') {
            numBuf.push_back(ch);
            sawDigit = true;
            ++i;
        } else if ((ch == '.' || ch == ',') && !sawDot) {
            numBuf.push_back('.');
            sawDot = true;
            ++i;
        } else {
            break;
        }
    }
    if (!sawDigit) return false;

    char* endPtr = nullptr;
    const double val = std::strtod(numBuf.c_str(), &endPtr);
    if (!endPtr || endPtr == numBuf.c_str() || !std::isfinite(val)) return false;

    std::string_view suffix = raw.substr(i);
    while (!suffix.empty() && std::isspace(static_cast<unsigned char>(suffix.front()))) suffix.remove_prefix(1);
    const std::string lowSuffix = ToLowerAscii(suffix);

    bool isF = false;
    bool isC = false;
    if (!lowSuffix.empty()) {
        // UTF-8 degree sign U+00B0 is "\xC2\xB0", Windows-1252 is "\xB0".
        const bool hasDeg = ContainsAscii(lowSuffix, "\xc2\xb0") || ContainsAscii(lowSuffix, "\xb0");
        isC = ContainsAscii(lowSuffix, "c");
        isF = ContainsAscii(lowSuffix, "f") && !isC;
        if (!isC && !isF) {
            if (requireTempUnit || !hasDeg) return false;
        }
    } else if (requireTempUnit) {
        return false;
    }

    const double celsius = isF ? FahrenheitToCelsius(val) : val;
    if (!IsPlausibleCpuTempC(celsius)) return false;
    outCelsius = celsius;
    return true;
}

bool IsIgnoredCpuTempLabel(std::string_view labelLower) {
    return ContainsAscii(labelLower, "distance") ||
           ContainsAscii(labelLower, "tjmax") ||
           ContainsAscii(labelLower, "tj max") ||
           ContainsAscii(labelLower, "throttl") ||
           ContainsAscii(labelLower, "limit") ||
           ContainsAscii(labelLower, "offset") ||
           ContainsAscii(labelLower, "critical") ||
           ContainsAscii(labelLower, "igpu") ||
           ContainsAscii(labelLower, "gpu") ||
           ContainsAscii(labelLower, "gt core") ||
           ContainsAscii(labelLower, "vrm") ||
           ContainsAscii(labelLower, "pch") ||
           ContainsAscii(labelLower, "dimm") ||
           ContainsAscii(labelLower, "ram") ||
           ContainsAscii(labelLower, "nvme") ||
           ContainsAscii(labelLower, "drive");
}

// Returns priority tier: 1 = Package / Tctl/Tdie / Die / Core Max, 2 = Tctl / Average / CCD / CPU,
// 3 = individual core, 0 = not recognized as a CPU temperature label.
int ClassifyCpuTempLabel(std::string_view labelLower) {
    if (labelLower.empty() || IsIgnoredCpuTempLabel(labelLower)) return 0;

    if (ContainsAscii(labelLower, "cpu package") ||
        ContainsAscii(labelLower, "tctl/tdie") ||
        ContainsAscii(labelLower, "tdie") ||
        ContainsAscii(labelLower, "cpu die") ||
        ContainsAscii(labelLower, "core max") ||
        labelLower == "package") {
        return 1;
    }
    if (ContainsAscii(labelLower, "tctl") ||
        ContainsAscii(labelLower, "core average") ||
        ContainsAscii(labelLower, "ccd") ||
        ContainsAscii(labelLower, "package") ||
        labelLower == "cpu" ||
        labelLower == "cpu diode" ||
        labelLower == "cpu (tctl/tdie)" ||
        ContainsAscii(labelLower, "cpu temp")) {
        return 2;
    }
    if (ContainsAscii(labelLower, "core") ||
        ContainsAscii(labelLower, "p-core") ||
        ContainsAscii(labelLower, "e-core") ||
        ContainsAscii(labelLower, "cpu")) {
        return 3;
    }
    return 0;
}

struct BestTempCandidate {
    int bestTier = 99;
    double bestTempC = -1.0;

    void Consider(int tier, double tempC) {
        if (tier <= 0 || !IsPlausibleCpuTempC(tempC)) return;
        if (tier < bestTier) {
            bestTier = tier;
            bestTempC = tempC;
        } else if (tier == bestTier) {
            // Within the same tier (especially Tier 3 individual cores), report the hottest core.
            if (tier == 3) {
                if (tempC > bestTempC) bestTempC = tempC;
            } else if (bestTempC < 0.0) {
                bestTempC = tempC;
            }
        }
    }

    int Finalize() const {
        return bestTempC > 0.0 ? CpuTempToCelsiusInt(bestTempC) : -1;
    }
};

// ---------------------------------------------------------------------------
// LibreHardwareMonitor JSON tree walker
// ---------------------------------------------------------------------------
bool IsLhmCpuHardwareNode(std::string_view sensorIdLower, std::string_view imageUrlLower, std::string_view textLower) {
    if (ContainsAscii(sensorIdLower, "/intelcpu/") ||
        ContainsAscii(sensorIdLower, "/amdcpu/") ||
        ContainsAscii(sensorIdLower, "/cpu/")) {
        return true;
    }
    if (ContainsAscii(imageUrlLower, "cpu.png")) return true;
    if (ContainsAscii(textLower, "geforce") || ContainsAscii(textLower, "radeon") ||
        ContainsAscii(textLower, "nvidia") || ContainsAscii(textLower, "rtx") ||
        ContainsAscii(textLower, "gtx") || ContainsAscii(textLower, "graphics") ||
        ContainsAscii(textLower, "arc ") || ContainsAscii(textLower, "nvme") ||
        ContainsAscii(textLower, "ssd")) {
        return false;
    }
    return ContainsAscii(textLower, "ryzen") ||
           ContainsAscii(textLower, "intel core") ||
           ContainsAscii(textLower, "core ultra") ||
           ContainsAscii(textLower, "xeon") ||
           ContainsAscii(textLower, "epyc") ||
           ContainsAscii(textLower, "threadripper") ||
           ContainsAscii(textLower, "athlon");
}

void WalkLhmNode(const JsonValue& node, bool inCpu, bool inTemps, int depth, BestTempCandidate& best) {
    if (depth > 16 || !node.IsObject()) return;

    std::string textLower;
    if (const auto* t = node.Get("Text"); t && t->IsString()) textLower = ToLowerAscii(t->AsString());
    std::string sensorIdLower;
    if (const auto* s = node.Get("SensorId"); s && s->IsString()) sensorIdLower = ToLowerAscii(s->AsString());
    std::string imageUrlLower;
    if (const auto* img = node.Get("ImageURL"); img && img->IsString()) imageUrlLower = ToLowerAscii(img->AsString());

    const bool nodeIsCpu = inCpu || IsLhmCpuHardwareNode(sensorIdLower, imageUrlLower, textLower);
    const bool nodeIsTempGroup = inTemps || textLower == "temperatures" ||
                                 ContainsAscii(sensorIdLower, "/temperature/");

    const auto* children = node.Get("Children");
    const bool isLeaf = !children || !children->IsArray() || children->ArrayItems().empty();

    if (isLeaf && nodeIsCpu && nodeIsTempGroup) {
        if (const auto* val = node.Get("Value"); val && val->IsString()) {
            double tempC = 0.0;
            if (ParseTempString(val->AsString(), false, tempC)) {
                int tier = ClassifyCpuTempLabel(textLower);
                if (tier == 0 && !IsIgnoredCpuTempLabel(textLower) && ContainsAscii(sensorIdLower, "/temperature/")) {
                    tier = 3;
                }
                best.Consider(tier, tempC);
            }
        }
    }

    if (children && children->IsArray()) {
        for (const auto& child : children->ArrayItems()) {
            WalkLhmNode(child, nodeIsCpu, nodeIsTempGroup, depth + 1, best);
        }
    }
}

bool IsHwInfoCpuSensorName(std::string_view nameLower) {
    if (ContainsAscii(nameLower, "gpu") || ContainsAscii(nameLower, "radeon") ||
        ContainsAscii(nameLower, "geforce") || ContainsAscii(nameLower, "nvidia") ||
        ContainsAscii(nameLower, "rtx") || ContainsAscii(nameLower, "gtx") ||
        ContainsAscii(nameLower, "arc ") || ContainsAscii(nameLower, "nvme") ||
        ContainsAscii(nameLower, "ssd") || ContainsAscii(nameLower, "hdd") ||
        ContainsAscii(nameLower, "drive") || ContainsAscii(nameLower, "dimm") ||
        ContainsAscii(nameLower, "battery") || ContainsAscii(nameLower, "psu") ||
        ContainsAscii(nameLower, "network") || ContainsAscii(nameLower, "wifi")) {
        return false;
    }
    return ContainsAscii(nameLower, "cpu") ||
           ContainsAscii(nameLower, "ryzen") ||
           ContainsAscii(nameLower, "intel core") ||
           ContainsAscii(nameLower, "core ultra") ||
           ContainsAscii(nameLower, "xeon") ||
           ContainsAscii(nameLower, "epyc") ||
           ContainsAscii(nameLower, "threadripper") ||
           ContainsAscii(nameLower, "dts") ||
           ContainsAscii(nameLower, "enhanced");
}

bool ExtractXmlTag(std::string_view block, std::string_view openTag, std::string_view closeTag, std::string_view& out) {
    const size_t start = block.find(openTag);
    if (start == std::string_view::npos) return false;
    const size_t contentStart = start + openTag.size();
    const size_t end = block.find(closeTag, contentStart);
    if (end == std::string_view::npos) return false;
    out = block.substr(contentStart, end - contentStart);
    return true;
}

} // namespace

int CpuTempToCelsiusInt(double tempC) {
    if (!std::isfinite(tempC) || !IsPlausibleCpuTempC(tempC)) return -1;
    const int rounded = static_cast<int>(std::lround(tempC));
    return IsPlausibleCpuTempInt(rounded) ? rounded : -1;
}

int ParseCoreTempSharedMem(std::span<const std::byte> bytes) {
    if (bytes.size() < sizeof(CoreTempSharedDataV1)) return -1;

    CoreTempSharedDataV1 data{};
    std::memcpy(&data, bytes.data(), sizeof(data));

    if (data.coreCount == 0 || data.coreCount > 256) return -1;
    if (data.cpuCount == 0 || data.cpuCount > 128) return -1;

    const uint64_t totalEntries = static_cast<uint64_t>(data.coreCount) * static_cast<uint64_t>(data.cpuCount);
    const size_t count = static_cast<size_t>(std::min<uint64_t>(totalEntries, 256u));

    double hottestC = -1.0;
    for (size_t i = 0; i < count; ++i) {
        const float raw = data.temp[i];
        if (!std::isfinite(raw)) continue;

        double tempVal = static_cast<double>(raw);
        if (data.deltaToTjMax != 0) {
            const size_t cpuIdx = std::min<size_t>(i / data.coreCount, data.cpuCount - 1);
            const uint32_t tj = data.tjMax[cpuIdx];
            // TjMax is typically 70..115 C (or ~158..240 F when fahrenheit flag is set).
            const uint32_t maxTj = data.fahrenheit != 0 ? 260u : 150u;
            if (tj == 0 || tj > maxTj) continue;
            tempVal = static_cast<double>(tj) - tempVal;
        }
        if (data.fahrenheit != 0) {
            tempVal = FahrenheitToCelsius(tempVal);
        }
        if (IsPlausibleCpuTempC(tempVal) && tempVal > hottestC) {
            hottestC = tempVal;
        }
    }
    return CpuTempToCelsiusInt(hottestC);
}

int ParseLibreHardwareMonitorJson(std::string_view jsonUtf8) {
    if (jsonUtf8.empty()) return -1;
    if (jsonUtf8.starts_with("\xef\xbb\xbf")) jsonUtf8.remove_prefix(3);

    JsonValue root;
    if (!ParseJson(std::string(jsonUtf8), root) || !root.IsObject()) return -1;

    BestTempCandidate best;
    WalkLhmNode(root, false, false, 0, best);
    return best.Finalize();
}

int ParseMsiAfterburnerSharedMem(std::span<const std::byte> bytes, int64_t nowUnixSec, int64_t maxStaleSec) {
    if (bytes.size() < sizeof(MahmHeaderV1)) return -1;

    MahmHeaderV1 hdr{};
    std::memcpy(&hdr, bytes.data(), sizeof(hdr));
    if (hdr.signature != kMahmSignature) return -1;

    if (nowUnixSec > 0 && maxStaleSec >= 0) {
        const int64_t ts = static_cast<int64_t>(hdr.time);
        const int64_t delta = nowUnixSec >= ts ? (nowUnixSec - ts) : (ts - nowUnixSec);
        if (delta > maxStaleSec) return -1;
    }

    if (hdr.headerSize < sizeof(MahmHeaderV1) || hdr.headerSize > bytes.size()) return -1;
    if (hdr.entryCount == 0 || hdr.entryCount > 4096) return -1;
    if (hdr.entrySize < sizeof(MahmEntryV1)) return -1;

    const uint64_t entriesBytes = static_cast<uint64_t>(hdr.entrySize) * hdr.entryCount;
    if (static_cast<uint64_t>(hdr.headerSize) + entriesBytes > bytes.size()) return -1;

    const bool hasV2Fields = hdr.entrySize >= sizeof(MahmEntryV2);
    BestTempCandidate best;

    for (uint32_t i = 0; i < hdr.entryCount; ++i) {
        const size_t off = static_cast<size_t>(hdr.headerSize) +
                           static_cast<size_t>(i) * hdr.entrySize;
        MahmEntryV2 rec{};
        std::memcpy(&rec, bytes.data() + off, hasV2Fields ? sizeof(MahmEntryV2) : sizeof(MahmEntryV1));

        // Inactive Afterburner sensors report FLT_MAX (~3.4e38) or non-finite values.
        if (!std::isfinite(rec.data)) continue;

        const std::string nameLower = ToLowerAscii(FixedCharView(rec.srcName, sizeof(rec.srcName)));
        const std::string_view unitsView = FixedCharView(rec.srcUnits, sizeof(rec.srcUnits));
        const bool unitsEmpty = unitsView.empty();
        if (!unitsEmpty && !IsTemperatureUnit(unitsView)) continue;

        if (IsIgnoredCpuTempLabel(nameLower) ||
            ContainsAscii(nameLower, "usage") ||
            ContainsAscii(nameLower, "clock") ||
            ContainsAscii(nameLower, "power") ||
            ContainsAscii(nameLower, "voltage") ||
            ContainsAscii(nameLower, "fan") ||
            ContainsAscii(nameLower, "frame") ||
            ContainsAscii(nameLower, "memory") ||
            ContainsAscii(nameLower, "pagefile")) {
            continue;
        }

        const bool isCpuTempSrcId = hasV2Fields && rec.srcId == kMahmSrcIdCpuTemp;
        int tier = 0;
        if (nameLower == "cpu temperature" ||
            nameLower == "cpu package" ||
            ContainsAscii(nameLower, "tctl/tdie") ||
            ContainsAscii(nameLower, "cpu die")) {
            tier = 1;
        } else if (isCpuTempSrcId) {
            // Per-core entries in Afterburner are named "CPU1 temperature", "CPU2 temperature", etc.
            const bool looksPerCore = nameLower.size() > 3 && nameLower.starts_with("cpu") &&
                                      nameLower[3] >= '0' && nameLower[3] <= '9';
            tier = looksPerCore ? 3 : 2;
        } else if (ContainsAscii(nameLower, "temp") || !unitsEmpty) {
            tier = ClassifyCpuTempLabel(nameLower);
        }

        if (tier == 0) continue;

        double tempC = static_cast<double>(rec.data);
        if (IsFahrenheitUnit(unitsView)) {
            tempC = FahrenheitToCelsius(tempC);
        }
        best.Consider(tier, tempC);
    }

    return best.Finalize();
}

int ParseHWiNFOSharedMem(std::span<const std::byte> bytes, int64_t nowUnixSec, int64_t maxStaleSec) {
    if (bytes.size() < sizeof(HwInfoHeaderV2)) return -1;

    HwInfoHeaderV2 hdr{};
    std::memcpy(&hdr, bytes.data(), sizeof(hdr));
    if (hdr.signature != kHwInfoSignatureLe) return -1;

    if (nowUnixSec > 0 && maxStaleSec >= 0) {
        const int64_t delta = nowUnixSec >= hdr.lastUpdateUnix
            ? (nowUnixSec - hdr.lastUpdateUnix)
            : (hdr.lastUpdateUnix - nowUnixSec);
        if (delta > maxStaleSec) return -1;
    }

    if (hdr.sensorElementCount > 4096 || hdr.readingElementCount == 0 || hdr.readingElementCount > 16384) {
        return -1;
    }
    if (hdr.readingElementSize < sizeof(HwInfoReadingV2)) return -1;

    const uint64_t readingBytes = static_cast<uint64_t>(hdr.readingElementSize) * hdr.readingElementCount;
    if (static_cast<uint64_t>(hdr.readingSectionOffset) + readingBytes > bytes.size()) return -1;

    const bool hasSensors = hdr.sensorElementCount > 0 &&
                            hdr.sensorElementSize >= sizeof(HwInfoSensorV2) &&
                            static_cast<uint64_t>(hdr.sensorSectionOffset) +
                                static_cast<uint64_t>(hdr.sensorElementSize) * hdr.sensorElementCount <= bytes.size();

    std::vector<bool> sensorIsCpu;
    if (hasSensors) {
        sensorIsCpu.resize(hdr.sensorElementCount, false);
        for (uint32_t i = 0; i < hdr.sensorElementCount; ++i) {
            const size_t off = static_cast<size_t>(hdr.sensorSectionOffset) +
                               static_cast<size_t>(i) * hdr.sensorElementSize;
            HwInfoSensorV2 sensor{};
            std::memcpy(&sensor, bytes.data() + off, sizeof(sensor));
            const std::string nameOrig = ToLowerAscii(FixedCharView(sensor.nameOrig, sizeof(sensor.nameOrig)));
            sensorIsCpu[i] = IsHwInfoCpuSensorName(nameOrig);
        }
    }

    BestTempCandidate best;
    for (uint32_t i = 0; i < hdr.readingElementCount; ++i) {
        const size_t off = static_cast<size_t>(hdr.readingSectionOffset) +
                           static_cast<size_t>(i) * hdr.readingElementSize;
        HwInfoReadingV2 rec{};
        std::memcpy(&rec, bytes.data() + off, sizeof(rec));
        if (rec.readingType != kHwInfoReadingTypeTemp) continue;
        if (!std::isfinite(rec.value)) continue;

        const std::string labelLower = ToLowerAscii(FixedCharView(rec.labelOrig, sizeof(rec.labelOrig)));
        const int tier = ClassifyCpuTempLabel(labelLower);
        if (tier == 0) continue;

        const bool parentIsCpu = hasSensors && rec.sensorIndex < sensorIsCpu.size() && sensorIsCpu[rec.sensorIndex];
        // Require either a CPU parent sensor or an unambiguous CPU Package / Tctl/Tdie reading label.
        if (!parentIsCpu && tier > 1) continue;

        double tempC = rec.value;
        const std::string_view unit = FixedCharView(rec.unit, sizeof(rec.unit));
        if (IsFahrenheitUnit(unit)) {
            tempC = FahrenheitToCelsius(tempC);
        }
        best.Consider(tier, tempC);
    }

    return best.Finalize();
}

int ParseAida64Xml(std::string_view xml) {
    if (xml.empty()) return -1;

    BestTempCandidate best;
    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t open = xml.find("<temp>", pos);
        if (open == std::string_view::npos) break;
        const size_t close = xml.find("</temp>", open + 6);
        if (close == std::string_view::npos) break;

        const std::string_view block = xml.substr(open + 6, close - (open + 6));
        pos = close + 7;

        std::string_view idView, labelView, valView;
        if (!ExtractXmlTag(block, "<id>", "</id>", idView)) continue;
        if (!ExtractXmlTag(block, "<value>", "</value>", valView)) continue;
        (void)ExtractXmlTag(block, "<label>", "</label>", labelView);

        double tempC = 0.0;
        if (!ParseTempString(valView, false, tempC)) continue;

        const std::string idLower = ToLowerAscii(idView);
        const std::string labelLower = ToLowerAscii(labelView);

        // Exclude iGPU ("TCPUGT"), discrete GPUs, drives, motherboard, VRM, PCH, DIMM.
        if (idLower == "tcpugt" || idLower.starts_with("tgpu") || idLower.starts_with("thdd") ||
            idLower == "tmobo" || idLower == "tvrm" || idLower == "tpch" || idLower.starts_with("tdimm")) {
            continue;
        }
        if (IsIgnoredCpuTempLabel(labelLower)) continue;

        int tier = 0;
        if (idLower == "tcpupkg" || idLower == "tcpudio" || idLower == "tcpudie") {
            tier = 1;
        } else if (idLower == "tcpu" || idLower == "tcpuia" || idLower.starts_with("tcpuccd")) {
            tier = 2;
        } else if (idLower.starts_with("tcpu1c") || idLower.starts_with("tcc-") || idLower.starts_with("tcpu")) {
            tier = 3;
        } else {
            tier = ClassifyCpuTempLabel(labelLower);
        }

        best.Consider(tier, tempC);
    }

    return best.Finalize();
}

// ---------------------------------------------------------------------------
// 5. ACPI Thermal Zone 4-stage liveness filter
// ---------------------------------------------------------------------------

bool AcpiThermalFilter::IsKnownBiosStub(double tempC, bool highPrecision) {
    // 301.0 K = 27.85 C (0x0BC2), 303.0 K = 29.85 C (0x0BD6),
    // 300.0 K = 26.85 C (0x0BB8), 290.0 K = 16.85 C (0x0B54).
    static constexpr double kStubs[] = {27.85, 29.85, 26.85, 16.85};
    const double tol = highPrecision ? 0.16 : 0.55;
    for (double stub : kStubs) {
        if (std::fabs(tempC - stub) <= tol) return true;
    }
    return false;
}

AcpiThermalFilter::ZoneTrack* AcpiThermalFilter::FindOrAdd(std::wstring_view name,
                                                           bool highPrecision,
                                                           double initialTempC) {
    for (auto& z : zones_) {
        if (z.name == name) return &z;
    }
    if (zones_.size() >= 32) return nullptr;
    ZoneTrack z{};
    z.name = std::wstring(name);
    z.highPrecision = highPrecision;
    z.lastTempC = initialTempC;
    z.state = IsKnownBiosStub(initialTempC, highPrecision) ? AcpiZoneState::SuspectStub
                                                           : AcpiZoneState::Pending;
    zones_.push_back(std::move(z));
    return &zones_.back();
}

int AcpiThermalFilter::NamePriorityBonus(std::wstring_view name) {
    const std::wstring low = ToLowerWideAscii(name);
    if (ContainsWide(low, L"cpuz") || ContainsWide(low, L"cpu") || ContainsWide(low, L"pkg")) return 30;
    if (ContainsWide(low, L"thrm") || ContainsWide(low, L"tz00") || ContainsWide(low, L"tz01")) return 15;
    if (ContainsWide(low, L"bat") || ContainsWide(low, L"chg") ||
        ContainsWide(low, L"skin") || ContainsWide(low, L"amb") || ContainsWide(low, L"sen")) {
        return -20;
    }
    return 0;
}

double AcpiThermalFilter::ComputeLoadCorrelation(const std::deque<HistoryPoint>& hist) {
    // Correlate temperature at t with CPU load 1..5 s earlier (falling back to same-tick CPU if sparse).
    std::vector<double> xs;
    std::vector<double> ys;
    xs.reserve(hist.size());
    ys.reserve(hist.size());

    for (size_t i = 0; i < hist.size(); ++i) {
        const auto& pt = hist[i];
        int laggedCpu = -1;
        for (size_t j = i; j-- > 0;) {
            const uint64_t dt = pt.ms >= hist[j].ms ? (pt.ms - hist[j].ms) : 0;
            if (dt >= 1000 && dt <= 5500 && hist[j].cpuPercent >= 0) {
                laggedCpu = hist[j].cpuPercent;
                break;
            }
            if (dt > 5500) break;
        }
        if (laggedCpu < 0 && pt.cpuPercent >= 0) laggedCpu = pt.cpuPercent;
        if (laggedCpu >= 0) {
            xs.push_back(static_cast<double>(laggedCpu));
            ys.push_back(pt.tempC);
        }
    }
    if (xs.size() < 4) return 0.0;

    double meanX = 0.0, meanY = 0.0;
    for (size_t i = 0; i < xs.size(); ++i) {
        meanX += xs[i];
        meanY += ys[i];
    }
    meanX /= static_cast<double>(xs.size());
    meanY /= static_cast<double>(ys.size());

    double num = 0.0, denX = 0.0, denY = 0.0;
    for (size_t i = 0; i < xs.size(); ++i) {
        const double dx = xs[i] - meanX;
        const double dy = ys[i] - meanY;
        num += dx * dy;
        denX += dx * dx;
        denY += dy * dy;
    }
    if (denX < 1e-6 || denY < 1e-6) return 0.0;
    return num / std::sqrt(denX * denY);
}

AcpiFilterResult AcpiThermalFilter::Update(uint64_t nowMs,
                                           int cpuPercent,
                                           std::span<const AcpiZoneSample> zones) {
    for (const auto& sample : zones) {
        // Stage 1: discard garbage (<= 0.1 C including 2732 sentinel, or >= 125.0 C).
        if (!std::isfinite(sample.tempC) || !IsPlausibleCpuTempC(sample.tempC)) continue;

        ZoneTrack* track = FindOrAdd(sample.name, sample.highPrecision, sample.tempC);
        if (!track) continue;

        track->highPrecision = sample.highPrecision;
        track->lastTempC = sample.tempC;
        track->lastSeenMs = nowMs;

        if (track->state == AcpiZoneState::RejectedFrozen) continue;

        track->history.push_back({nowMs, sample.tempC, cpuPercent});
        while (!track->history.empty() && nowMs > track->history.front().ms &&
               (nowMs - track->history.front().ms) > kWindowMs) {
            track->history.pop_front();
        }
        // Cap memory even under synthetic rapid ticks.
        while (track->history.size() > 240) {
            track->history.pop_front();
        }

        // Stage 3: liveness & frozen-under-load detection.
        if (track->state != AcpiZoneState::VerifiedLive) {
            double minT = sample.tempC;
            double maxT = sample.tempC;
            std::vector<int> uniqueTenths;
            uniqueTenths.reserve(track->history.size());
            for (const auto& pt : track->history) {
                minT = std::min(minT, pt.tempC);
                maxT = std::max(maxT, pt.tempC);
                const int bucket = track->highPrecision
                    ? static_cast<int>(std::lround(pt.tempC * 10.0))
                    : static_cast<int>(std::lround(pt.tempC));
                if (std::find(uniqueTenths.begin(), uniqueTenths.end(), bucket) == uniqueTenths.end()) {
                    uniqueTenths.push_back(bucket);
                }
            }
            const double minShift = track->highPrecision ? kMinShiftHighPrecC : kMinShiftIntegerC;
            if ((maxT - minT) >= minShift - 1e-6 && uniqueTenths.size() >= 3) {
                track->state = AcpiZoneState::VerifiedLive;
                track->hasLoadAnchor = false;
            } else if (cpuPercent >= kLoadSpikeCpuPercent) {
                if (!track->hasLoadAnchor) {
                    track->hasLoadAnchor = true;
                    track->loadSpikeStartMs = nowMs;
                    track->loadSpikeAnchorTempC = sample.tempC;
                } else {
                    const double moved = std::fabs(sample.tempC - track->loadSpikeAnchorTempC);
                    if (moved >= 0.09) {
                        // Zone actually reacted during load — reset anchor and keep watching.
                        track->loadSpikeStartMs = nowMs;
                        track->loadSpikeAnchorTempC = sample.tempC;
                    } else if (nowMs >= track->loadSpikeStartMs &&
                               (nowMs - track->loadSpikeStartMs) >= kLoadSpikeDurationMs) {
                        track->state = AcpiZoneState::RejectedFrozen;
                        track->history.clear();
                    }
                }
            } else if (cpuPercent >= 0) {
                track->hasLoadAnchor = false;
            }
        }
    }

    // Stage 4: choose the best VerifiedLive zone seen in the current tick.
    const ZoneTrack* best = nullptr;
    double bestScore = -std::numeric_limits<double>::infinity();
    for (const auto& z : zones_) {
        if (z.state != AcpiZoneState::VerifiedLive) continue;
        if (z.lastSeenMs != nowMs) continue;

        double score = ComputeLoadCorrelation(z.history) * 100.0;
        if (z.lastTempC >= 30.0 && z.lastTempC <= 105.0) score += 20.0;
        score += static_cast<double>(NamePriorityBonus(z.name));
        if (!best || score > bestScore) {
            best = &z;
            bestScore = score;
        }
    }

    AcpiFilterResult out{};
    if (best) {
        out.tempC = CpuTempToCelsiusInt(best->lastTempC);
        if (out.tempC > 0) out.selectedZone = best->name;
    }
    return out;
}

AcpiZoneState AcpiThermalFilter::ZoneState(std::wstring_view name) const {
    for (const auto& z : zones_) {
        if (z.name == name) return z.state;
    }
    return AcpiZoneState::Pending;
}

void AcpiThermalFilter::Reset() {
    zones_.clear();
}

} // namespace tamado
