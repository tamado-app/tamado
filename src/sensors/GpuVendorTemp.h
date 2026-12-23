#pragma once

#include <cstdint>
#include <vector>
#include <windows.h>

namespace adlx_min {
class IADLXSystem;
class IADLXPerformanceMonitoringServices;
class IADLXGPU;
}

namespace tamado {

// Fallback GPU temperature when D3DKMT (KMTQAITYPE_ADAPTERPERFDATA) has none: AMD ADLX
// (amdadlx64.dll, performance metrics only — never tuning) and Intel Level Zero Sysman (ze_loader.dll).
// Rules: driver DLLs are loaded only from System32 and only for a vendor whose adapter is present;
// never inside Session 0; a failed or unsupported vendor is not retried for 30 minutes and is loaded
// at most 3 times per process (each load / unload cycle leaks a little inside the vendor stack, so a
// working library stays loaded); a stack growing private memory by more than 24 MB is dropped.
// Calls into the libraries are SEH-guarded: a fault disables that vendor for the process.
// Single-threaded: used only from the sensor worker thread.
class GpuVendorTemp {
public:
    GpuVendorTemp() = default;
    ~GpuVendorTemp();

    GpuVendorTemp(const GpuVendorTemp&) = delete;
    GpuVendorTemp& operator=(const GpuVendorTemp&) = delete;

    // Degrees Celsius, or -1 when no vendor library can tell.
    int Read(bool amdPresent, bool intelPresent, uint64_t nowMs);
    void Release();         // unload (a sleeping laptop dGPU must not be kept awake by a driver library)
    void ForgetFailures();  // after resume from sleep: an unsupported vendor may be asked once more
    const wchar_t* LastSource() const { return source_; }

private:
    bool OpenAdlx();
    int ReadAdlx();
    void CloseAdlx();
    bool OpenLevelZero();
    int ReadLevelZero();
    void CloseLevelZero();

    HMODULE adlxModule_ = nullptr;
    void* adlxTerminate_ = nullptr;
    adlx_min::IADLXSystem* adlxSystem_ = nullptr;
    adlx_min::IADLXPerformanceMonitoringServices* adlxPerf_ = nullptr;
    std::vector<adlx_min::IADLXGPU*> adlxGpus_;  // GPUs reporting a temperature, acquired
    uint64_t adlxRetryAtMs_ = 0;
    int adlxMisses_ = 0;
    int adlxLoads_ = 0;
    bool adlxFaulted_ = false;  // an access violation inside the library: never loaded again

    HMODULE zeModule_ = nullptr;
    void* zeGetState_ = nullptr;
    std::vector<void*> zeSensors_;  // zes_temp_handle_t of GPU / global sensors
    uint64_t zeRetryAtMs_ = 0;
    int zeMisses_ = 0;
    int zeLoads_ = 0;
    bool zeFaulted_ = false;

    const wchar_t* source_ = L"";
};

} // namespace tamado
