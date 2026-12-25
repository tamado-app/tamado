#pragma once

// Clean-room, Win32-free parsers for optional read-only CPU temperature sources
// (Core Temp shared memory, LibreHardwareMonitor local HTTP JSON, MSI Afterburner MAHM
// shared memory, HWiNFO64 shared memory v2, AIDA64 XML shared memory) and a 4-stage
// liveness filter for Windows ACPI Thermal Zone counters.
//
// No third-party SDK headers or DLLs are used. Licensed under GPL-3.0 with the Section 7
// read-only IPC/shared-memory exception (see LICENSE-EXCEPTION.txt).

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tamado {

enum class CpuTempSource {
    None = 0,
    CoreTemp,
    LibreHardwareMonitor,
    MsiAfterburner,
    HWiNFO,
    Aida64,
    AcpiThermalZone
};

struct CpuTempReading {
    int tempC = -1;
    CpuTempSource source = CpuTempSource::None;
    bool isAcpiPlatform = false;

    bool IsValid() const { return tempC > 0 && source != CpuTempSource::None; }
};

constexpr bool IsPlausibleCpuTempC(double tempC) {
    return tempC > 0.1 && tempC < 125.0;
}

constexpr bool IsPlausibleCpuTempInt(int tempC) {
    return tempC >= 1 && tempC <= 124;
}

// Rounds a plausible Celsius reading to whole degrees; returns -1 on NaN/Inf/out-of-range.
int CpuTempToCelsiusInt(double tempC);

// ---------------------------------------------------------------------------
// 1. Core Temp Shared Memory (CoreTempMappingObjectEx / CoreTempMappingObject)
// ---------------------------------------------------------------------------
// Clean-room binary layout with 4-byte packing per public field specification.
#pragma pack(push, 4)
struct CoreTempSharedDataV1 {
    uint32_t load[256];
    uint32_t tjMax[128];
    uint32_t coreCount;
    uint32_t cpuCount;
    float temp[256];
    float vid;
    float cpuSpeed;
    float fsbSpeed;
    float multiplier;
    char cpuName[100];
    uint8_t fahrenheit;
    uint8_t deltaToTjMax;
};

struct CoreTempSharedDataV2 {
    uint32_t load[256];
    uint32_t tjMax[128];
    uint32_t coreCount;
    uint32_t cpuCount;
    float temp[256];
    float vid;
    float cpuSpeed;
    float fsbSpeed;
    float multiplier;
    char cpuName[100];
    uint8_t fahrenheit;
    uint8_t deltaToTjMax;
    uint8_t tdpSupported;
    uint8_t powerSupported;
    uint32_t structVersion;
    uint32_t tdp[128];
    float power[128];
    float multipliers[256];
};
#pragma pack(pop)
static_assert(sizeof(CoreTempSharedDataV1) == 2688, "CoreTempSharedDataV1 layout mismatch");
static_assert(sizeof(CoreTempSharedDataV2) == 4740, "CoreTempSharedDataV2 layout mismatch");

// Parses a copied Core Temp shared-memory snapshot (accepts v1 or v2 size).
// Returns the hottest plausible CPU core/CCD temperature in Celsius, or -1 if invalid.
int ParseCoreTempSharedMem(std::span<const std::byte> bytes);

// ---------------------------------------------------------------------------
// 2. LibreHardwareMonitor HTTP JSON (http://127.0.0.1:8085/data.json)
// ---------------------------------------------------------------------------
// Parses the hierarchical LHM/OHM data.json tree and returns the best CPU temperature
// (Package / Tctl-Tdie > Tctl / Average / CCD > hottest core) in Celsius, or -1 if none.
// Handles localized decimal commas ("45,2 °C") and Fahrenheit ("113.0 °F").
int ParseLibreHardwareMonitorJson(std::string_view jsonUtf8);

// ---------------------------------------------------------------------------
// 3. MSI Afterburner Hardware Monitoring Shared Memory (MAHMSharedMemory)
// ---------------------------------------------------------------------------
// Clean-room binary layout matching the public MAHM v1/v2 shared-memory format.
inline constexpr uint32_t kMahmSignature = 0x4D41484Du; // 'MAHM' (0xDEAD when closed)
inline constexpr uint32_t kMahmSrcIdCpuTemp = 0x00000080u;
inline constexpr int64_t kMahmMaxStaleSec = 15;
inline constexpr size_t kMahmMaxPath = 260;

#pragma pack(push, 1)
struct MahmHeaderV1 {
    uint32_t signature;
    uint32_t version;
    uint32_t headerSize;
    uint32_t entryCount;
    uint32_t entrySize;
    uint32_t time; // 32-bit Unix timestamp of last poll
};

struct MahmHeaderV2 {
    uint32_t signature;
    uint32_t version;
    uint32_t headerSize;
    uint32_t entryCount;
    uint32_t entrySize;
    uint32_t time;
    uint32_t gpuEntryCount;
    uint32_t gpuEntrySize;
};

struct MahmEntryV1 {
    char srcName[kMahmMaxPath];
    char srcUnits[kMahmMaxPath];
    char localizedSrcName[kMahmMaxPath];
    char localizedSrcUnits[kMahmMaxPath];
    char recommendedFormat[kMahmMaxPath];
    float data;
    float minLimit;
    float maxLimit;
    uint32_t flags;
};

struct MahmEntryV2 {
    char srcName[kMahmMaxPath];
    char srcUnits[kMahmMaxPath];
    char localizedSrcName[kMahmMaxPath];
    char localizedSrcUnits[kMahmMaxPath];
    char recommendedFormat[kMahmMaxPath];
    float data;
    float minLimit;
    float maxLimit;
    uint32_t flags;
    uint32_t gpu;
    uint32_t srcId;
};
#pragma pack(pop)
static_assert(sizeof(MahmHeaderV1) == 24, "MahmHeaderV1 layout mismatch");
static_assert(sizeof(MahmHeaderV2) == 32, "MahmHeaderV2 layout mismatch");
static_assert(sizeof(MahmEntryV1) == 1316, "MahmEntryV1 layout mismatch");
static_assert(sizeof(MahmEntryV2) == 1324, "MahmEntryV2 layout mismatch");

// Parses a copied MSI Afterburner MAHM shared-memory snapshot, verifying signature,
// bounds, and timestamp freshness. Prefers overall "CPU temperature" over per-core temps.
int ParseMsiAfterburnerSharedMem(std::span<const std::byte> bytes,
                                 int64_t nowUnixSec,
                                 int64_t maxStaleSec = kMahmMaxStaleSec);

// ---------------------------------------------------------------------------
// 4. HWiNFO64 Shared Memory v2 (Global\HWiNFO_SENS_SM2)
// ---------------------------------------------------------------------------
// Clean-room 1-byte-packed layout matching the HWiNFO v2 binary protocol.
inline constexpr uint32_t kHwInfoSignatureLe = 0x53695748u; // ASCII bytes "HWiS" in little-endian
inline constexpr uint32_t kHwInfoReadingTypeTemp = 1u;
inline constexpr int64_t kHwInfoMaxStaleSec = 10;

#pragma pack(push, 1)
struct HwInfoHeaderV2 {
    uint32_t signature;
    uint32_t version;
    uint32_t revision;
    int64_t lastUpdateUnix;
    uint32_t sensorSectionOffset;
    uint32_t sensorElementSize;
    uint32_t sensorElementCount;
    uint32_t readingSectionOffset;
    uint32_t readingElementSize;
    uint32_t readingElementCount;
};

struct HwInfoSensorV2 {
    uint32_t id;
    uint32_t instance;
    char nameOrig[128];
    char nameUser[128];
};

struct HwInfoReadingV2 {
    uint32_t readingType;
    uint32_t sensorIndex;
    uint32_t readingId;
    char labelOrig[128];
    char labelUser[128];
    char unit[16];
    double value;
    double valueMin;
    double valueMax;
    double valueAvg;
};
#pragma pack(pop)
static_assert(sizeof(HwInfoHeaderV2) == 44, "HwInfoHeaderV2 layout mismatch");
static_assert(sizeof(HwInfoSensorV2) == 264, "HwInfoSensorV2 layout mismatch");
static_assert(sizeof(HwInfoReadingV2) == 316, "HwInfoReadingV2 layout mismatch");

// Parses a copied HWiNFO64 shared-memory snapshot, verifying signature, table bounds,
int ParseHWiNFOSharedMem(std::span<const std::byte> bytes,
                         int64_t nowUnixSec,
                         int64_t maxStaleSec = kHwInfoMaxStaleSec);

// ---------------------------------------------------------------------------
// 4. AIDA64 Shared Memory XML fragment (AIDA64_SensorValues)
// ---------------------------------------------------------------------------
// Parses the rootless XML fragment "<temp><id>...</id><label>...</label><value>...</value></temp>..."
// copied after VirtualQuery + strnlen. Picks CPU Package / Diode / Die / CPU over cores,
// and ignores GPU / iGPU / GT / motherboard / drive sensors.
int ParseAida64Xml(std::string_view xml);

// ---------------------------------------------------------------------------
// 5. ACPI Thermal Zone 4-stage liveness filter (PDH \Thermal Zone Information)
// ---------------------------------------------------------------------------
enum class AcpiZoneState {
    Pending = 0,       // Seen plausible values, awaiting real dynamic changes
    SuspectStub,       // Initial value matches a known BIOS stub (27.85/29.85/26.85/16.85 C)
    VerifiedLive,      // Changed >= threshold across >= 3 distinct values in sliding window
    RejectedFrozen     // Did not move during a sustained CPU load spike (>= 40% for >= 10 s)
};

struct AcpiZoneSample {
    std::wstring name;     // PDH instance name, e.g. L"\\_TZ.TZ00"
    double tempC = 0.0;    // Converted Celsius (raw/10 - 273.15 or raw - 273.15)
    bool highPrecision = true;
};

struct AcpiFilterResult {
    int tempC = -1;
    std::wstring selectedZone;
};

// Passive 4-stage liveness filter:
//  1) Discards garbage (<= 0.1 C or >= 125.0 C).
//  2) Quarantines known BIOS stub constants (27.85 / 29.85 / 26.85 / 16.85 C).
//  3) Promotes a zone to VerifiedLive only after a real shift (>= 0.2 C high-precision,
//     >= 1.0 C integer) AND >= 3 distinct values within a 180 s window; rejects zones
//     that stay completely flat during a sustained CPU load spike (>= 40% for >= 10 s).
//  4) Among VerifiedLive zones, selects the one with the strongest positive correlation
//     with recent CPU load (1-5 s lag) in 30..105 C, breaking ties by zone name hints.
class AcpiThermalFilter {
public:
    static constexpr uint64_t kWindowMs = 180000;
    static constexpr uint64_t kLoadSpikeDurationMs = 10000;
    static constexpr int kLoadSpikeCpuPercent = 40;
    static constexpr double kMinShiftHighPrecC = 0.2;
    static constexpr double kMinShiftIntegerC = 1.0;

    static bool IsKnownBiosStub(double tempC, bool highPrecision);

    AcpiFilterResult Update(uint64_t nowMs,
                            int cpuPercent,
                            std::span<const AcpiZoneSample> zones);

    AcpiZoneState ZoneState(std::wstring_view name) const;
    void Reset();

private:
    struct HistoryPoint {
        uint64_t ms = 0;
        double tempC = 0.0;
        int cpuPercent = -1;
    };

    struct ZoneTrack {
        std::wstring name;
        AcpiZoneState state = AcpiZoneState::Pending;
        bool highPrecision = true;
        double lastTempC = 0.0;
        uint64_t lastSeenMs = 0;
        bool hasLoadAnchor = false;
        uint64_t loadSpikeStartMs = 0;
        double loadSpikeAnchorTempC = 0.0;
        std::deque<HistoryPoint> history;
    };

    ZoneTrack* FindOrAdd(std::wstring_view name, bool highPrecision, double initialTempC);
    static int NamePriorityBonus(std::wstring_view name);
    static double ComputeLoadCorrelation(const std::deque<HistoryPoint>& hist);

    std::vector<ZoneTrack> zones_;
};

} // namespace tamado
