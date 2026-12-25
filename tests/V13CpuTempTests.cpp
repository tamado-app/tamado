#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "app/AppConfig.h"
#include "app/ConfigStore.h"
#include "app/I18n.h"
#include "sensors/CpuTempSources.h"
#include "sensors/SensorFormat.h"

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

template <typename T>
std::vector<std::byte> ToBytes(const T& v) {
    std::vector<std::byte> out(sizeof(T));
    std::memcpy(out.data(), &v, sizeof(T));
    return out;
}

void CopyFixed(char* dst, size_t dstSize, const char* src) {
    std::memset(dst, 0, dstSize);
    const size_t n = std::min(dstSize - 1, std::strlen(src));
    std::memcpy(dst, src, n);
}

void TestCoreTemp() {
    // 1. Standard Celsius v2 reading: picks hottest valid core.
    tamado::CoreTempSharedDataV2 ct{};
    ct.coreCount = 4;
    ct.cpuCount = 1;
    ct.structVersion = 2;
    ct.temp[0] = 52.2f;
    ct.temp[1] = 61.6f;
    ct.temp[2] = 58.0f;
    ct.temp[3] = 55.1f;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct)) == 62, "CoreTemp v2 picks hottest core (62 C)");

    // 2. v1 size buffer works too.
    tamado::CoreTempSharedDataV1 ct1{};
    ct1.coreCount = 2;
    ct1.cpuCount = 1;
    ct1.temp[0] = 48.0f;
    ct1.temp[1] = 49.4f;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == 49, "CoreTemp v1 buffer works");

    // 3. Fahrenheit conversion: 140 F == 60 C.
    ct1.fahrenheit = 1;
    ct1.temp[0] = 131.0f; // 55 C
    ct1.temp[1] = 140.0f; // 60 C
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == 60, "CoreTemp Fahrenheit converts to Celsius");

    // 4. Delta to TjMax: TjMax 100 - delta 37 = 63 C.
    ct1.fahrenheit = 0;
    ct1.deltaToTjMax = 1;
    ct1.tjMax[0] = 100;
    ct1.temp[0] = 42.0f; // 58 C
    ct1.temp[1] = 37.0f; // 63 C
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == 63, "CoreTemp deltaToTjMax computes TjMax - delta");

    // 5. Invalid counts / NaN / truncated buffers return -1 safely.
    ct1.coreCount = 0;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == -1, "CoreTemp rejects coreCount=0");
    ct1.coreCount = 300;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == -1, "CoreTemp rejects coreCount>256");
    ct1.coreCount = 2;
    ct1.cpuCount = 200;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == -1, "CoreTemp rejects cpuCount>128");
    ct1.cpuCount = 1;
    ct1.deltaToTjMax = 0;
    ct1.temp[0] = std::numeric_limits<float>::quiet_NaN();
    ct1.temp[1] = 200.0f;
    Expect(tamado::ParseCoreTempSharedMem(ToBytes(ct1)) == -1, "CoreTemp rejects NaN and out-of-range");

    std::vector<std::byte> tiny(64);
    Expect(tamado::ParseCoreTempSharedMem(tiny) == -1, "CoreTemp rejects truncated buffer");
}

void TestLibreHardwareMonitorJson() {
    // 1. AMD Ryzen with localized decimal comma + GPU temperature that must be ignored.
    const std::string amdJson = R"json({
      "Text": "Sensor",
      "Children": [
        {
          "Text": "MY-PC",
          "Children": [
            {
              "Text": "AMD Ryzen 7 7840HS",
              "ImageURL": "images_icon/cpu.png",
              "Children": [
                {
                  "Text": "Temperatures",
                  "Children": [
                    { "Text": "Core (Tctl/Tdie)", "SensorId": "/amdcpu/0/temperature/2", "Value": "58,4 °C" },
                    { "Text": "CCD1 (Tdie)", "SensorId": "/amdcpu/0/temperature/3", "Value": "51,0 °C" },
                    { "Text": "Distance to TjMax", "SensorId": "/amdcpu/0/temperature/9", "Value": "41,6 °C" }
                  ]
                },
                {
                  "Text": "Load",
                  "Children": [
                    { "Text": "CPU Total", "SensorId": "/amdcpu/0/load/0", "Value": "22.5 %" }
                  ]
                }
              ]
            },
            {
              "Text": "AMD Radeon 780M Graphics",
              "ImageURL": "images_icon/ati.png",
              "Children": [
                {
                  "Text": "Temperatures",
                  "Children": [
                    { "Text": "GPU Core", "SensorId": "/gpu-amd/0/temperature/0", "Value": "44.0 °C" }
                  ]
                }
              ]
            }
          ]
        }
      ]
    })json";
    Expect(tamado::ParseLibreHardwareMonitorJson(amdJson) == 58, "LHM AMD parses localized comma Tctl/Tdie");

    // 2. Intel CPU prefers CPU Package over individual cores and ignores Distance to TjMax.
    const std::string intelJson = R"({
      "Text": "Sensor",
      "Children": [
        {
          "Text": "Intel Core Ultra 7 265K",
          "Children": [
            {
              "Text": "Temperatures",
              "Children": [
                { "Text": "Core #1", "SensorId": "/intelcpu/0/temperature/0", "Value": "61.0 °C" },
                { "Text": "Core #2", "SensorId": "/intelcpu/0/temperature/1", "Value": "66.0 °C" },
                { "Text": "CPU Package", "SensorId": "/intelcpu/0/temperature/10", "Value": "64.2 °C" },
                { "Text": "Core #1 Distance to TjMax", "SensorId": "/intelcpu/0/temperature/11", "Value": "39.0 °C" }
              ]
            }
          ]
        }
      ]
    })";
    Expect(tamado::ParseLibreHardwareMonitorJson(intelJson) == 64, "LHM Intel prefers CPU Package over cores");

    // 3. Fahrenheit support: 131.0 F == 55 C.
    const std::string fahrJson = R"({
      "Text": "Sensor",
      "Children": [
        {
          "Text": "CPU",
          "ImageURL": "images_icon/cpu.png",
          "Children": [
            {
              "Text": "Temperatures",
              "Children": [
                { "Text": "CPU Package", "SensorId": "/intelcpu/0/temperature/0", "Value": "131.0 °F" }
              ]
            }
          ]
        }
      ]
    })";
    Expect(tamado::ParseLibreHardwareMonitorJson(fahrJson) == 55, "LHM converts Fahrenheit to Celsius");

    // 4. GPU-only JSON returns -1.
    const std::string gpuOnlyJson = R"({
      "Text": "Sensor",
      "Children": [
        {
          "Text": "NVIDIA GeForce RTX 4070",
          "ImageURL": "images_icon/nvidia.png",
          "Children": [
            {
              "Text": "Temperatures",
              "Children": [
                { "Text": "GPU Core", "SensorId": "/gpu-nvidia/0/temperature/0", "Value": "48.0 °C" }
              ]
            }
          ]
        }
      ]
    })";
    Expect(tamado::ParseLibreHardwareMonitorJson(gpuOnlyJson) == -1, "LHM ignores GPU-only JSON");
    Expect(tamado::ParseLibreHardwareMonitorJson("{not json") == -1, "LHM rejects invalid JSON");
}

std::vector<std::byte> BuildHwInfoBuffer(int64_t lastUpdate,
                                         const std::vector<tamado::HwInfoSensorV2>& sensors,
                                         const std::vector<tamado::HwInfoReadingV2>& readings,
                                         uint32_t extraReadingStride = 0) {
    const uint32_t sensorSize = sizeof(tamado::HwInfoSensorV2);
    const uint32_t readingSize = sizeof(tamado::HwInfoReadingV2) + extraReadingStride;
    const uint32_t sensorOff = sizeof(tamado::HwInfoHeaderV2);
    const uint32_t readingOff = sensorOff + sensorSize * static_cast<uint32_t>(sensors.size());
    const size_t total = readingOff + static_cast<size_t>(readingSize) * readings.size();

    std::vector<std::byte> buf(total, std::byte{0});
    tamado::HwInfoHeaderV2 hdr{};
    hdr.signature = tamado::kHwInfoSignatureLe;
    hdr.version = 2;
    hdr.revision = 0;
    hdr.lastUpdateUnix = lastUpdate;
    hdr.sensorSectionOffset = sensorOff;
    hdr.sensorElementSize = sensorSize;
    hdr.sensorElementCount = static_cast<uint32_t>(sensors.size());
    hdr.readingSectionOffset = readingOff;
    hdr.readingElementSize = readingSize;
    hdr.readingElementCount = static_cast<uint32_t>(readings.size());
    std::memcpy(buf.data(), &hdr, sizeof(hdr));

    for (size_t i = 0; i < sensors.size(); ++i) {
        std::memcpy(buf.data() + sensorOff + i * sensorSize, &sensors[i], sizeof(tamado::HwInfoSensorV2));
    }
    for (size_t i = 0; i < readings.size(); ++i) {
        std::memcpy(buf.data() + readingOff + i * readingSize, &readings[i], sizeof(tamado::HwInfoReadingV2));
    }
    return buf;
}

std::vector<std::byte> BuildMahmBuffer(uint32_t signature,
                                       uint32_t timestamp,
                                       const std::vector<tamado::MahmEntryV2>& entries,
                                       bool v1Layout = false) {
    const uint32_t hdrSize = v1Layout ? sizeof(tamado::MahmHeaderV1) : sizeof(tamado::MahmHeaderV2);
    const uint32_t entrySize = v1Layout ? sizeof(tamado::MahmEntryV1) : sizeof(tamado::MahmEntryV2);
    const size_t total = hdrSize + static_cast<size_t>(entrySize) * entries.size();
    std::vector<std::byte> buf(total, std::byte{0});

    tamado::MahmHeaderV2 hdr{};
    hdr.signature = signature;
    hdr.version = v1Layout ? 0x00010000u : 0x00020000u;
    hdr.headerSize = hdrSize;
    hdr.entryCount = static_cast<uint32_t>(entries.size());
    hdr.entrySize = entrySize;
    hdr.time = timestamp;
    std::memcpy(buf.data(), &hdr, hdrSize);

    for (size_t i = 0; i < entries.size(); ++i) {
        std::memcpy(buf.data() + hdrSize + i * entrySize, &entries[i], entrySize);
    }
    return buf;
}

void TestMsiAfterburnerSharedMem() {
    auto makeEntry = [](const char* name, const char* units, float val, uint32_t srcId) {
        tamado::MahmEntryV2 e{};
        CopyFixed(e.srcName, sizeof(e.srcName), name);
        CopyFixed(e.srcUnits, sizeof(e.srcUnits), units);
        e.data = val;
        e.gpu = 0xFFFFFFFFu;
        e.srcId = srcId;
        return e;
    };

    const uint32_t now = 1798000000u;

    // 1. Prefers overall "CPU temperature" over per-core temps and ignores GPU/usage/power/FLT_MAX.
    auto eGpu = makeEntry("GPU temperature", "\xB0" "C", 68.0f, 0x00u);
    eGpu.gpu = 0;
    auto eUsage = makeEntry("CPU usage", "%", 42.0f, 0x90u);
    auto ePower = makeEntry("CPU power", "W", 58.0f, 0x100u);
    auto eCore1 = makeEntry("CPU1 temperature", "\xB0" "C", 57.0f, tamado::kMahmSrcIdCpuTemp);
    auto eCore2 = makeEntry("CPU2 temperature", "\xB0" "C", 63.0f, tamado::kMahmSrcIdCpuTemp);
    auto eCpu = makeEntry("CPU temperature", "\xB0" "C", 54.4f, tamado::kMahmSrcIdCpuTemp);
    auto eInactive = makeEntry("CPU3 temperature", "\xB0" "C", std::numeric_limits<float>::max(), tamado::kMahmSrcIdCpuTemp);

    auto buf = BuildMahmBuffer(tamado::kMahmSignature, now - 2, {eGpu, eUsage, ePower, eCore1, eCore2, eCpu, eInactive});
    Expect(tamado::ParseMsiAfterburnerSharedMem(buf, now) == 54,
           "MSI Afterburner v2 prefers overall CPU temperature (54 C)");

    // 2. Falls back to hottest per-core temperature when overall "CPU temperature" is inactive (FLT_MAX).
    auto eCpuOff = eCpu;
    eCpuOff.data = std::numeric_limits<float>::max();
    auto coresBuf = BuildMahmBuffer(tamado::kMahmSignature, now, {eGpu, eUsage, eCore1, eCore2, eCpuOff});
    Expect(tamado::ParseMsiAfterburnerSharedMem(coresBuf, now) == 63,
           "MSI Afterburner falls back to hottest active core when overall temp is FLT_MAX");

    // 3. Fahrenheit unit conversion: 140 F == 60 C.
    auto eFahr = makeEntry("CPU temperature", "\xC2\xB0" "F", 140.0f, tamado::kMahmSrcIdCpuTemp);
    auto fahrBuf = BuildMahmBuffer(tamado::kMahmSignature, now, {eFahr});
    Expect(tamado::ParseMsiAfterburnerSharedMem(fahrBuf, now) == 60,
           "MSI Afterburner converts Fahrenheit to Celsius");

    // 4. v1 layout (no dwGpu/dwSrcId) parses by name & units.
    auto v1Buf = BuildMahmBuffer(tamado::kMahmSignature, now, {eGpu, eUsage, eCpu}, true);
    Expect(tamado::ParseMsiAfterburnerSharedMem(v1Buf, now) == 54,
           "MSI Afterburner v1 layout parses CPU temperature");

    // 5. Rejects closed (0xDEAD), stale (> 15 s), and truncated/corrupted buffers.
    auto deadBuf = BuildMahmBuffer(0x0000DEADu, now, {eCpu});
    Expect(tamado::ParseMsiAfterburnerSharedMem(deadBuf, now) == -1,
           "MSI Afterburner rejects 0xDEAD closed signature");

    auto staleBuf = BuildMahmBuffer(tamado::kMahmSignature, now - 30, {eCpu});
    Expect(tamado::ParseMsiAfterburnerSharedMem(staleBuf, now) == -1,
           "MSI Afterburner rejects stale timestamp (> 15 s)");

    auto badBuf = BuildMahmBuffer(tamado::kMahmSignature, now, {eCpu});
    tamado::MahmHeaderV2 badHdr{};
    std::memcpy(&badHdr, badBuf.data(), sizeof(badHdr));
    badHdr.entryCount = 999;
    std::memcpy(badBuf.data(), &badHdr, sizeof(badHdr));
    Expect(tamado::ParseMsiAfterburnerSharedMem(badBuf, now) == -1,
           "MSI Afterburner rejects out-of-bounds entryCount");
}

void TestHWiNFOSharedMem() {
    tamado::HwInfoSensorV2 cpuSens{};
    CopyFixed(cpuSens.nameOrig, sizeof(cpuSens.nameOrig), "CPU [#0]: AMD Ryzen 7 7840HS: Enhanced");
    tamado::HwInfoSensorV2 gpuSens{};
    CopyFixed(gpuSens.nameOrig, sizeof(gpuSens.nameOrig), "GPU [#0]: NVIDIA GeForce RTX 4070");

    tamado::HwInfoReadingV2 rGpu{};
    rGpu.readingType = tamado::kHwInfoReadingTypeTemp;
    rGpu.sensorIndex = 1;
    CopyFixed(rGpu.labelOrig, sizeof(rGpu.labelOrig), "GPU Temperature");
    CopyFixed(rGpu.unit, sizeof(rGpu.unit), "C");
    rGpu.value = 45.0;

    tamado::HwInfoReadingV2 rDist{};
    rDist.readingType = tamado::kHwInfoReadingTypeTemp;
    rDist.sensorIndex = 0;
    CopyFixed(rDist.labelOrig, sizeof(rDist.labelOrig), "Core Distance to TjMAX");
    CopyFixed(rDist.unit, sizeof(rDist.unit), "C");
    rDist.value = 38.0;

    tamado::HwInfoReadingV2 rCore{};
    rCore.readingType = tamado::kHwInfoReadingTypeTemp;
    rCore.sensorIndex = 0;
    CopyFixed(rCore.labelOrig, sizeof(rCore.labelOrig), "Core 0");
    CopyFixed(rCore.unit, sizeof(rCore.unit), "C");
    rCore.value = 60.0;

    tamado::HwInfoReadingV2 rPkg{};
    rPkg.readingType = tamado::kHwInfoReadingTypeTemp;
    rPkg.sensorIndex = 0;
    CopyFixed(rPkg.labelOrig, sizeof(rPkg.labelOrig), "CPU (Tctl/Tdie)");
    CopyFixed(rPkg.unit, sizeof(rPkg.unit), "C");
    rPkg.value = 67.4;

    const int64_t now = 1798000000;
    // 1. Fresh snapshot with extra UTF-8 stride (newer HWiNFO versions).
    auto buf = BuildHwInfoBuffer(now - 2, {cpuSens, gpuSens}, {rGpu, rDist, rCore, rPkg}, 144);
    Expect(tamado::ParseHWiNFOSharedMem(buf, now) == 67, "HWiNFO picks CPU (Tctl/Tdie) with extended stride");

    // 2. Stale snapshot (> 10 s old, e.g. 12 h freeware cutoff) rejected.
    auto stale = BuildHwInfoBuffer(now - 15, {cpuSens, gpuSens}, {rPkg});
    Expect(tamado::ParseHWiNFOSharedMem(stale, now) == -1, "HWiNFO rejects stale timestamp (>10 s)");

    // 3. Fahrenheit unit conversion: 158 F == 70 C.
    tamado::HwInfoReadingV2 rFahr = rPkg;
    CopyFixed(rFahr.unit, sizeof(rFahr.unit), "\xB0" "F");
    rFahr.value = 158.0;
    auto fahrBuf = BuildHwInfoBuffer(now, {cpuSens}, {rFahr});
    Expect(tamado::ParseHWiNFOSharedMem(fahrBuf, now) == 70, "HWiNFO converts Fahrenheit unit");

    // 4. Corrupted bounds safely return -1.
    auto bad = BuildHwInfoBuffer(now, {cpuSens}, {rPkg});
    tamado::HwInfoHeaderV2 hdr{};
    std::memcpy(&hdr, bad.data(), sizeof(hdr));
    hdr.readingElementCount = 9999;
    std::memcpy(bad.data(), &hdr, sizeof(hdr));
    Expect(tamado::ParseHWiNFOSharedMem(bad, now) == -1, "HWiNFO rejects out-of-bounds reading count");
}

void TestAida64Xml() {
    // 1. Prefers TCPUPKG over TCPU / cores and ignores TCPUGT (iGPU) and TGPU1.
    const std::string xml =
        "<temp><id>TMOBO</id><label>Motherboard</label><value>34</value></temp>"
        "<temp><id>TCPUGT</id><label>CPU GT Cores</label><value>49</value></temp>"
        "<temp><id>TGPU1</id><label>GPU Diode</label><value>52</value></temp>"
        "<temp><id>TCPU</id><label>CPU</label><value>56</value></temp>"
        "<temp><id>TCPU1C1</id><label>CPU Core #1</label><value>61</value></temp>"
        "<temp><id>TCPUPKG</id><label>CPU Package</label><value>64.6</value></temp>";
    Expect(tamado::ParseAida64Xml(xml) == 65, "AIDA64 prefers TCPUPKG over TCPU and ignores iGPU/GPU");

    // 2. Falls back to hottest core when no package/diode is exported.
    const std::string coresOnly =
        "<temp><id>TCPU1C1</id><label>CPU #1 / Core #1</label><value>53</value></temp>"
        "<temp><id>TCPU1C2</id><label>CPU #1 / Core #2</label><value>59</value></temp>"
        "<temp><id>TCPUGT</id><label>CPU GT</label><value>80</value></temp>";
    Expect(tamado::ParseAida64Xml(coresOnly) == 59, "AIDA64 takes hottest core and skips TCPUGT");

    // 3. Truncated / malformed XML does not crash.
    Expect(tamado::ParseAida64Xml("<temp><id>TCPUPKG</id><value>55") == -1, "AIDA64 rejects unclosed temp tag");
}

void TestAcpiThermalFilter() {
    tamado::AcpiThermalFilter filter;

    // 1. Known BIOS stubs are quarantined (SuspectStub) and garbage (2732 sentinel = 0.05 C) is discarded.
    Expect(tamado::AcpiThermalFilter::IsKnownBiosStub(27.85, true), "27.85 C recognized as BIOS stub");
    Expect(tamado::AcpiThermalFilter::IsKnownBiosStub(29.85, true), "29.85 C recognized as BIOS stub");
    Expect(tamado::AcpiThermalFilter::IsKnownBiosStub(26.85, true), "26.85 C recognized as BIOS stub");
    Expect(tamado::AcpiThermalFilter::IsKnownBiosStub(16.85, true), "16.85 C recognized as BIOS stub");
    Expect(!tamado::AcpiThermalFilter::IsKnownBiosStub(46.2, true), "46.2 C is not a BIOS stub");

    std::vector<tamado::AcpiZoneSample> tick0 = {
        {L"\\_TZ.BAD", 0.05, true},   // 2732 sentinel
        {L"\\_TZ.TZ00", 27.85, true}, // classic desktop BIOS stub
        {L"\\_TZ.TZ01", 45.0, true},  // frozen non-stub
        {L"\\_TZ.CPUZ", 48.0, true},  // live laptop CPU zone
        {L"\\_TZ.SKIN", 35.0, true}   // live chassis zone (weaker correlation)
    };
    auto r = filter.Update(1000, 15, tick0);
    Expect(r.tempC == -1, "ACPI hides all zones before liveness verification");
    Expect(filter.ZoneState(L"\\_TZ.TZ00") == tamado::AcpiZoneState::SuspectStub, "TZ00 starts in SuspectStub");

    // 2. Sustained CPU load spike (>= 40% for >= 10 s): TZ00 and TZ01 stay frozen -> RejectedFrozen,
    //    while CPUZ rises with load and SKIN shifts slightly negatively.
    const double cpuzSeq[] = {48.0, 48.4, 49.1, 51.2, 54.0, 56.8, 58.5};
    const double skinSeq[] = {35.0, 35.1, 35.3, 35.2, 35.0, 34.9, 34.8};
    const int cpuSeq[]     = {  50,   55,   65,   75,   80,   82,   85};
    for (size_t i = 0; i < 7; ++i) {
        const uint64_t t = 3000 + i * 2000; // spans 3000..15000 (12 s of >= 40% CPU)
        std::vector<tamado::AcpiZoneSample> samples = {
            {L"\\_TZ.TZ00", 27.85, true},
            {L"\\_TZ.TZ01", 45.0, true},
            {L"\\_TZ.CPUZ", cpuzSeq[i], true},
            {L"\\_TZ.SKIN", skinSeq[i], true}
        };
        r = filter.Update(t, cpuSeq[i], samples);
    }

    Expect(filter.ZoneState(L"\\_TZ.TZ00") == tamado::AcpiZoneState::RejectedFrozen, "Frozen stub TZ00 rejected under load");
    Expect(filter.ZoneState(L"\\_TZ.TZ01") == tamado::AcpiZoneState::RejectedFrozen, "Frozen non-stub TZ01 rejected under load");
    Expect(filter.ZoneState(L"\\_TZ.CPUZ") == tamado::AcpiZoneState::VerifiedLive, "Dynamic CPUZ promoted to VerifiedLive");
    Expect(r.tempC == 59 && r.selectedZone == L"\\_TZ.CPUZ", "Stage 4 selects load-correlated CPUZ zone (59 C)");

    // 3. Integer \Temperature counter requires >= 1.0 C shift and >= 3 unique values.
    tamado::AcpiThermalFilter intFilter;
    std::vector<tamado::AcpiZoneSample> intS1 = {{L"\\_TZ.THRM", 44.0, false}};
    std::vector<tamado::AcpiZoneSample> intS2 = {{L"\\_TZ.THRM", 45.0, false}};
    std::vector<tamado::AcpiZoneSample> intS3 = {{L"\\_TZ.THRM", 46.0, false}};
    Expect(intFilter.Update(1000, 10, intS1).tempC == -1, "Integer ACPI hidden after 1 value");
    Expect(intFilter.Update(3000, 20, intS2).tempC == -1, "Integer ACPI hidden after 2 values");
    const auto intRes = intFilter.Update(5000, 30, intS3);
    Expect(intRes.tempC == 46 && intFilter.ZoneState(L"\\_TZ.THRM") == tamado::AcpiZoneState::VerifiedLive,
           "Integer ACPI verified after >= 1 C shift and 3 unique values");
}

void TestConfigAndFormat() {
    tamado::UserConfig cfg;
    Expect(!cfg.capsule.cpuTemp, "capsule.cpuTemp defaults to false");
    Expect(cfg.cpuTempExternalEnabled, "cpuTempExternalEnabled defaults to true");
    Expect(cfg.cpuTempAcpiEnabled, "cpuTempAcpiEnabled defaults to true");

    cfg.capsule.cpuTemp = true;
    cfg.cpuTempExternalEnabled = false;
    cfg.cpuTempAcpiEnabled = false;

    const std::string json = tamado::SerializeConfigJson(cfg);
    tamado::UserConfig parsed;
    Expect(tamado::ParseConfigJson(json, parsed), "Config JSON round-trip parses");
    Expect(parsed.capsule.cpuTemp == true, "capsule.cpuTemp round-trips");
    Expect(parsed.cpuTempExternalEnabled == false, "cpuTempExternalEnabled round-trips");
    Expect(parsed.cpuTempAcpiEnabled == false, "cpuTempAcpiEnabled round-trips");

    Expect(tamado::EvaluateCpuThermalLevel(-1) == tamado::MetricLevel::Normal, "CPU thermal -1 is Normal");
    Expect(tamado::EvaluateCpuThermalLevel(84) == tamado::MetricLevel::Normal, "CPU thermal 84 C is Normal");
    Expect(tamado::EvaluateCpuThermalLevel(85) == tamado::MetricLevel::Warning, "CPU thermal 85 C is Warning");
    Expect(tamado::EvaluateCpuThermalLevel(95) == tamado::MetricLevel::Critical, "CPU thermal 95 C is Critical");
    Expect(tamado::FormatCpuTempSourceKey(tamado::CpuTempSource::CoreTemp) == L"core_temp", "Source key CoreTemp");
    Expect(tamado::FormatCpuTempSourceKey(tamado::CpuTempSource::MsiAfterburner) == L"msi_afterburner", "Source key MsiAfterburner");
    Expect(tamado::FormatCpuTempSource(tamado::CpuTempSource::MsiAfterburner) == L"MSI Afterburner", "Source label MsiAfterburner");
    Expect(tamado::FormatCpuTempSourceKey(tamado::CpuTempSource::AcpiThermalZone) == L"acpi_thermal_zone", "Source key ACPI");
}

} // namespace

int main() {
    tamado::SetLanguage("ru");
    TestCoreTemp();
    TestLibreHardwareMonitorJson();
    TestMsiAfterburnerSharedMem();
    TestHWiNFOSharedMem();
    TestAida64Xml();
    TestAcpiThermalFilter();
    TestConfigAndFormat();

    if (g_failures > 0) {
        std::cerr << "V13CpuTempTests failed: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "V13CpuTempTests passed!\n";
    return 0;
}
