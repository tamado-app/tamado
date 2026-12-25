#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>
#include <pdh.h>

#include "sensors/CpuTempMonitor.h"
#include "sensors/GpuVendorTemp.h"
#include "sensors/SensorMath.h"

namespace tamado {

struct TopProcessInfo {
    std::wstring name;
    int cpuPercent = 0;  // 0 with a non-empty name in topCpu means "< 1%"
    double ramMb = 0.0;
};

struct SystemSensorsSnapshot {
    int cpuPercent = -1;
    int cpuTempC = -1;
    CpuTempSource cpuTempSource = CpuTempSource::None;
    bool cpuTempIsAcpi = false;
    int ramPercent = 0;
    double ramUsedGb = 0.0;
    double ramTotalGb = 0.0;
    int gpuPercent = -1;
    int gpuTempC = -1;
    int diskPercent = -1;
    double netDownBytesPerSec = 0.0;
    double netUpBytesPerSec = 0.0;
    bool hasData = false;
    int vramPercent = -1;
    double vramUsedGb = 0.0;
    double vramTotalGb = 0.0;
    std::wstring gpuName;
    std::vector<TopProcessInfo> topCpu;
    std::vector<TopProcessInfo> topRam;
    // A delta-based sensor (network, disk, top CPU) only took its baseline in this tick:
    // the worker should resample soon instead of waiting a full interval.
    bool warmingUp = false;
};

struct SensorSampleMask {
    bool cpu = true;
    bool cpuTemp = false;
    bool cpuTempExternal = true;
    bool cpuTempAcpi = true;
    bool ram = true;
    bool vram = false;
    bool gpu = false;
    bool gpuTemp = false;
    bool disk = false;
    bool network = false;
    bool topProcesses = false;

    bool Any() const {
        return cpu || cpuTemp || ram || vram || gpu || gpuTemp || disk || network || topProcesses;
    }
};

class SystemSensorsMonitor {
public:
    SystemSensorsMonitor() = default;
    ~SystemSensorsMonitor();

    SystemSensorsMonitor(const SystemSensorsMonitor&) = delete;
    SystemSensorsMonitor& operator=(const SystemSensorsMonitor&) = delete;

    void Initialize();
    void Shutdown();

    SystemSensorsSnapshot Sample(const SensorSampleMask& mask, uint64_t vramIntervalMs = 1500);
    SystemSensorsSnapshot SampleFast();
    SystemSensorsSnapshot SampleFull(bool includeTopProcesses = false);
    // Diagnostics (--probe-sensors): the vendor-library fallback read directly, even when D3DKMT
    // already reports a temperature. `source` names the library ("ADLX" / "Level Zero").
    int ProbeVendorGpuTemp(std::wstring& source);
    // Diagnostics (--probe-sensors): one-shot probe of all optional CPU temperature sources and raw ACPI zones.
    CpuTempProbeDiagnostics ProbeCpuTemp(bool enableExternal = true, bool enableAcpi = true);

private:
    struct GpuInventory {
        std::vector<uint64_t> hardwareLuids;  // render-capable, non-software, non-indirect adapters
        uint64_t preferredLuid = 0;           // adapter with the largest dedicated VRAM
        struct HybridDevNode {
            uint64_t luid = 0;
            DWORD devInst = 0;                // 0 when the PnP node could not be resolved
        };
        std::vector<HybridDevNode> hybridDiscrete;  // laptop dGPUs (Optimus / AMD switchable)
        GpuVendorPresence vendors;                  // PCI vendors of the hardware adapters
        uint64_t refreshedMs = 0;
    };

    struct DiskCounter {
        HANDLE handle = INVALID_HANDLE_VALUE;
        bool hasPrev = false;
        uint64_t prevIdle = 0;
        uint64_t prevQuery = 0;
        uint32_t prevIoCount = 0;  // ReadCount + WriteCount, wraps like the driver counters
    };

    int SampleCpu();
    int SampleCpuFallback();
    void CloseCpuPdh();
    void SampleRam(SystemSensorsSnapshot& out);
    void SampleNetwork(SystemSensorsSnapshot& out);
    void SamplePdh(SystemSensorsSnapshot& out, bool wantGpu, bool wantDiskFallback);
    void ClosePdh();
    void SampleDisk(SystemSensorsSnapshot& out, bool& needPdhFallback);
    void OpenDisks();
    void CloseDisks();
    void EnsureGpuInventory();
    bool IsHybridGpuAwake(uint64_t luid) const;
    bool AnyHybridGpuAsleep() const;
    void InitializeVram();
    void SampleVram(SystemSensorsSnapshot& out, uint64_t intervalMs);
    void SampleTopProcesses(SystemSensorsSnapshot& out);
    void ReleaseTopProcesses();
    int SampleGpuTemp();
    void ReleaseGpuDriverLibraries();
    double HybridGpuBusyPercent(uint64_t nowMs);  // GPU time of the switchable dGPUs since the last call

    bool initialized_ = false;
    bool hasPrevCpu_ = false;
    uint64_t prevIdle_ = 0;
    uint64_t prevKernel_ = 0;
    uint64_t prevUser_ = 0;

    PDH_HQUERY cpuPdhQuery_ = nullptr;
    PDH_HCOUNTER cpuUtilityCounter_ = nullptr;
    bool cpuPdhInitialized_ = false;

    bool hasPrevNet_ = false;
    std::vector<NetCounterState> prevNet_;
    std::vector<NetInterfaceSample> netRows_;
    uint64_t prevNetTickMs_ = 0;

    PDH_HQUERY pdhQuery_ = nullptr;
    PDH_HCOUNTER diskIdleCounter_ = nullptr;
    PDH_HCOUNTER gpuCounter_ = nullptr;
    bool pdhInitialized_ = false;
    std::vector<BYTE> gpuCounterBuf_;
    std::vector<GpuEngineSample> gpuSamples_;
    GpuInventory gpuInventory_;

    std::vector<DiskCounter> disks_;
    bool disksOpened_ = false;

    bool vramInitialized_ = false;
    LUID vramAdapterLuid_{};
    std::vector<ULONG> vramSegments_;
    uint64_t vramCapacityBytes_ = 0;
    uint64_t lastVramSampleMs_ = 0;

    HMODULE nvmlModule_ = nullptr;
    bool nvmlChecked_ = false;
    int nvmlLoads_ = 0;  // capped like the ADLX / Level Zero loads
    HybridGpuTempPolicy hybridTempPolicy_;
    int hybridTempC_ = -1;  // last reading of the switchable dGPU
    uint64_t hybridBusyPrev100ns_ = 0;
    uint64_t hybridBusyPrevMs_ = 0;
    int d3dkmtTempMisses_ = 0;  // avoid loading NVML / ADLX / Level Zero (+10-18 MB) on a single 0 C warm-up read
    GpuVendorTemp vendorTemp_;
    CpuTempMonitor cpuTemp_;

    std::vector<std::byte> procBuffer_;
    std::vector<ProcessSample> procSamples_;
    std::vector<ProcessCycleState> prevProcCycles_;

    SystemSensorsSnapshot last_{};
};

} // namespace tamado
