#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <windows.h>
#include <pdh.h>

namespace tamado {

struct TopProcessInfo {
    std::wstring name;
    int cpuPercent = 0;
    double ramMb = 0.0;
};

struct SystemSensorsSnapshot {
    int cpuPercent = -1;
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
};

struct SensorSampleMask {
    bool cpu = true;
    bool ram = true;
    bool vram = false;
    bool gpu = false;
    bool gpuTemp = false;
    bool disk = false;
    bool network = false;
    bool topProcesses = false;

    bool Any() const {
        return cpu || ram || vram || gpu || gpuTemp || disk || network || topProcesses;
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

private:
    int SampleCpu();
    int SampleCpuFallback();
    void CloseCpuPdh();
    void SampleRam(SystemSensorsSnapshot& out);
    void SampleNetwork(SystemSensorsSnapshot& out);
    void SamplePdh(SystemSensorsSnapshot& out, bool wantGpu, bool wantDisk);
    void ClosePdh();
    void InitializeVram();
    void SampleVram(SystemSensorsSnapshot& out, uint64_t intervalMs);
    void SampleTopProcesses(SystemSensorsSnapshot& out);
    int SampleGpuTemp();

    bool initialized_ = false;
    bool hasPrevCpu_ = false;
    uint64_t prevIdle_ = 0;
    uint64_t prevKernel_ = 0;
    uint64_t prevUser_ = 0;

    PDH_HQUERY cpuPdhQuery_ = nullptr;
    PDH_HCOUNTER cpuUtilityCounter_ = nullptr;
    bool cpuPdhInitialized_ = false;

    bool hasPrevNet_ = false;
    uint64_t prevNetRx_ = 0;
    uint64_t prevNetTx_ = 0;
    uint64_t prevNetTickMs_ = 0;

    PDH_HQUERY pdhQuery_ = nullptr;
    PDH_HCOUNTER diskCounter_ = nullptr;
    PDH_HCOUNTER gpuCounter_ = nullptr;
    bool pdhInitialized_ = false;

    bool vramInitialized_ = false;
    LUID vramAdapterLuid_{};
    std::vector<ULONG> vramSegments_;
    uint64_t vramCapacityBytes_ = 0;
    uint64_t lastVramSampleMs_ = 0;

    HMODULE nvmlModule_ = nullptr;
    bool nvmlChecked_ = false;

    std::map<DWORD, uint64_t> prevProcCpu100ns_;
    uint64_t prevProcTickMs_ = 0;

    SystemSensorsSnapshot last_{};
};

} // namespace tamado
