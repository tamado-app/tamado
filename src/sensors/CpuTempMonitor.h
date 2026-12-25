#pragma once

// Win32 read-only CPU temperature cascade (zero UAC, zero kernel drivers, ~0% CPU in idle).
// Level 1: Optional read-only bridges to user-launched monitors (Open -> Copy -> Close):
//          Core Temp, LibreHardwareMonitor HTTP (:8085/data.json), MSI Afterburner MAHM,
//          HWiNFO64 SM2, AIDA64.
// Level 2: Cautious PDH ACPI Thermal Zone fallback via 4-stage AcpiThermalFilter.
// Level 3: Honestly report unavailable (-1) when no trustworthy source exists.
//
// Licensed under GPL-3.0 with the Section 7 read-only IPC/shared-memory exception
// (see LICENSE-EXCEPTION.txt).

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>
#include <pdh.h>

#include "sensors/CpuTempSources.h"

namespace tamado {

struct CpuTempProbeDiagnostics {
    CpuTempReading reading;
    int coreTempC = -1;
    int lhmTempC = -1;
    int afterburnerTempC = -1;
    int hwInfoTempC = -1;
    int aida64TempC = -1;
    std::vector<AcpiZoneSample> rawAcpiZones;
};

class CpuTempMonitor {
public:
    CpuTempMonitor() = default;
    ~CpuTempMonitor();

    CpuTempMonitor(const CpuTempMonitor&) = delete;
    CpuTempMonitor& operator=(const CpuTempMonitor&) = delete;

    // Samples the 3-level cascade. Pass current CPU load % (or -1 if unknown) for the ACPI filter.
    CpuTempReading Sample(bool enableExternal, bool enableAcpi, int cpuPercent);

    // Releases active PDH handles (called when CPU temp is no longer needed, e.g. popup closed)
    // while keeping verified/rejected ACPI filter knowledge until Shutdown() / sleep.
    void ReleaseHandles();

    // Full reset (sleep / lock / shutdown).
    void Shutdown();

    // One-shot diagnostic probe for --probe-sensors (bypasses discovery backoff).
    CpuTempProbeDiagnostics ProbeOnce(bool enableExternal, bool enableAcpi, int cpuPercent);

private:
    static constexpr uint64_t kExternalDiscoveryBackoffMs = 15000;
    static constexpr uint64_t kLhmNonLhmBackoffMs = 60000;

    int ReadExternalSource(CpuTempSource src, uint64_t nowMs);
    int ReadCoreTemp();
    int ReadLibreHardwareMonitor(uint64_t nowMs);
    int ReadMsiAfterburner();
    int ReadHWiNFO();
    int ReadAida64();

    bool EnsureAcpiPdh();
    void CloseAcpiPdh();
    bool ReadAcpiZones(std::vector<AcpiZoneSample>& out);

    CpuTempSource activeExternal_ = CpuTempSource::None;
    uint64_t lastExternalProbeMs_ = 0;
    uint64_t lhmBackoffUntilMs_ = 0;

    PDH_HQUERY acpiPdhQuery_ = nullptr;
    PDH_HCOUNTER acpiCounter_ = nullptr;
    bool acpiPdhInitialized_ = false;
    bool acpiHighPrecision_ = true;
    std::vector<BYTE> acpiPdhBuf_;
    std::vector<AcpiZoneSample> acpiZones_;
    AcpiThermalFilter acpiFilter_;
};

} // namespace tamado
