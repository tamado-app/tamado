#include "sensors/GpuVendorTemp.h"

#include <algorithm>

#include <psapi.h>

#include "sensors/SensorMath.h"
#include "sensors/vendor/AdlxMinimal.h"
#include "sensors/vendor/LevelZeroMinimal.h"

namespace tamado {

namespace {

constexpr uint64_t kRetryAfterFailureMs = 30ULL * 60 * 1000;
constexpr int kMissesBeforeClose = 3;
// Every load / unload of a vendor stack leaves a little behind (measured with ADLX on a Radeon 780M:
// +0.25 MB private per cycle), so a working library stays loaded and loads per process are capped.
constexpr int kMaxLoadsPerProcess = 3;
// Budget guard: a vendor stack that grows Tamado's private memory by more than this is not kept
// (ADLX measured +9.5 MB; the idle budget of the whole app is 45 MB).
constexpr SIZE_T kMaxPrivateGrowthBytes = 24u * 1024u * 1024u;
constexpr int kMaxGpus = 8;
constexpr int kMaxSensors = 16;

// Read results of the raw (SEH-guarded) helpers.
constexpr int kRawFault = -2;   // access violation inside the vendor library: never touch it again
constexpr int kRawNoData = 0;

SIZE_T PrivateBytes() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) return 0;
    return pmc.PrivateUsage;
}

bool InSessionZero() {
    DWORD session = 0;
    return ProcessIdToSessionId(GetCurrentProcessId(), &session) && session == 0;
}

// Driver libraries come only from System32: never from the application folder or the current
// directory (a portable copy in Downloads must not pick up a planted amdadlx64.dll).
HMODULE LoadSystemLibrary(const wchar_t* name) {
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template <typename Fn>
Fn Proc(HMODULE module, const char* name) {
    return reinterpret_cast<Fn>(GetProcAddress(module, name));
}

// ---------------------------------------------------------------------------------------------
// Raw helpers: plain pointers only (no C++ objects with destructors), so a fault inside third-party
// driver code is caught by SEH and disables that vendor instead of taking Tamado down.
// ---------------------------------------------------------------------------------------------

bool RawAdlxQueryVersion(adlx_min::ADLXQueryFullVersion_Fn fn, adlx_min::adlx_uint64* version) {
    __try {
        return adlx_min::AdlxSucceeded(fn(version));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Returns the number of GPUs reporting a temperature (acquired into `gpus`), or kRawFault / -1.
int RawAdlxOpen(adlx_min::ADLXInitialize_Fn init, adlx_min::adlx_uint64 version, adlx_min::IADLXSystem** system,
                adlx_min::IADLXPerformanceMonitoringServices** perf, adlx_min::IADLXGPU** gpus, int maxGpus) {
    using namespace adlx_min;
    __try {
        if (!AdlxSucceeded(init(version, system)) || !*system) return -1;
        if (!AdlxSucceeded((*system)->GetPerformanceMonitoringServices(perf)) || !*perf) return -1;
        IADLXGPUList* list = nullptr;
        if (!AdlxSucceeded((*system)->GetGPUs(&list)) || !list) return -1;
        int count = 0;
        for (adlx_uint i = list->Begin(); i != list->End() && count < maxGpus; ++i) {
            IADLXGPU* gpu = nullptr;
            if (!AdlxSucceeded(list->At(i, &gpu)) || !gpu) continue;
            IADLXGPUMetricsSupport* support = nullptr;
            adlx_bool supported = false;
            if (AdlxSucceeded((*perf)->GetSupportedGPUMetrics(gpu, &support)) && support) {
                if (!AdlxSucceeded(support->IsSupportedGPUTemperature(&supported))) supported = false;
                support->Release();
            }
            if (supported) {
                gpus[count++] = gpu;
            } else {
                gpu->Release();
            }
        }
        list->Release();
        return count;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kRawFault;
    }
}

int RawAdlxRead(adlx_min::IADLXPerformanceMonitoringServices* perf, adlx_min::IADLXGPU* const* gpus, int count,
                double* best) {
    using namespace adlx_min;
    __try {
        bool any = false;
        for (int i = 0; i < count; ++i) {
            IADLXGPUMetrics* metrics = nullptr;
            if (!AdlxSucceeded(perf->GetCurrentGPUMetrics(gpus[i], &metrics)) || !metrics) continue;
            adlx_double temp = 0.0;
            if (AdlxSucceeded(metrics->GPUTemperature(&temp)) && (!any || temp > *best)) {
                *best = temp;
                any = true;
            }
            metrics->Release();
        }
        return any ? 1 : kRawNoData;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kRawFault;
    }
}

void RawAdlxClose(adlx_min::IADLXPerformanceMonitoringServices* perf, adlx_min::IADLXGPU* const* gpus, int count,
                  adlx_min::ADLXTerminate_Fn terminate) {
    __try {
        for (int i = 0; i < count; ++i) {
            if (gpus[i]) gpus[i]->Release();
        }
        if (perf) perf->Release();
        if (terminate) terminate();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

struct ZeFns {
    ze_min::zesInit_Fn init = nullptr;
    ze_min::zesDriverGet_Fn driverGet = nullptr;
    ze_min::zesDeviceGet_Fn deviceGet = nullptr;
    ze_min::zesDeviceEnumTemperatureSensors_Fn enumSensors = nullptr;
    ze_min::zesTemperatureGetProperties_Fn getProps = nullptr;
    ze_min::zesTemperatureGetState_Fn getState = nullptr;
};

// GPU sensors first; a device without them contributes its global (whole package) sensor.
int RawZeOpen(const ZeFns* fns, ze_min::zes_temp_handle_t* out, int maxOut) {
    using namespace ze_min;
    __try {
        if (fns->init(0) != ZE_RESULT_SUCCESS) return -1;
        uint32_t driverCount = 0;
        if (fns->driverGet(&driverCount, nullptr) != ZE_RESULT_SUCCESS || driverCount == 0) return 0;
        zes_driver_handle_t drivers[4]{};
        driverCount = std::min<uint32_t>(driverCount, 4);
        if (fns->driverGet(&driverCount, drivers) != ZE_RESULT_SUCCESS) return 0;

        int count = 0;
        for (uint32_t d = 0; d < driverCount; ++d) {
            uint32_t deviceCount = 0;
            if (fns->deviceGet(drivers[d], &deviceCount, nullptr) != ZE_RESULT_SUCCESS || deviceCount == 0) continue;
            zes_device_handle_t devices[kMaxGpus]{};
            deviceCount = std::min<uint32_t>(deviceCount, kMaxGpus);
            if (fns->deviceGet(drivers[d], &deviceCount, devices) != ZE_RESULT_SUCCESS) continue;
            for (uint32_t i = 0; i < deviceCount; ++i) {
                uint32_t sensorCount = 0;
                if (fns->enumSensors(devices[i], &sensorCount, nullptr) != ZE_RESULT_SUCCESS || sensorCount == 0) continue;
                zes_temp_handle_t sensors[kMaxSensors]{};
                sensorCount = std::min<uint32_t>(sensorCount, kMaxSensors);
                if (fns->enumSensors(devices[i], &sensorCount, sensors) != ZE_RESULT_SUCCESS) continue;
                zes_temp_handle_t global = nullptr;
                bool anyGpu = false;
                for (uint32_t s = 0; s < sensorCount && count < maxOut; ++s) {
                    zes_temp_properties_t props{};
                    props.stype = ZES_STRUCTURE_TYPE_TEMP_PROPERTIES;
                    if (fns->getProps(sensors[s], &props) != ZE_RESULT_SUCCESS) continue;
                    if (props.type == ZES_TEMP_SENSORS_GPU) {
                        out[count++] = sensors[s];
                        anyGpu = true;
                    } else if (props.type == ZES_TEMP_SENSORS_GLOBAL && !global) {
                        global = sensors[s];
                    }
                }
                if (!anyGpu && global && count < maxOut) out[count++] = global;
            }
        }
        return count;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kRawFault;
    }
}

int RawZeRead(ze_min::zesTemperatureGetState_Fn getState, void* const* sensors, int count, double* best) {
    __try {
        bool any = false;
        for (int i = 0; i < count; ++i) {
            double temp = 0.0;
            if (getState(static_cast<ze_min::zes_temp_handle_t>(sensors[i]), &temp) == ze_min::ZE_RESULT_SUCCESS &&
                (!any || temp > *best)) {
                *best = temp;
                any = true;
            }
        }
        return any ? 1 : kRawNoData;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kRawFault;
    }
}

void RawFreeLibrary(HMODULE module) {
    __try {
        FreeLibrary(module);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

} // namespace

GpuVendorTemp::~GpuVendorTemp() {
    Release();
}

int GpuVendorTemp::Read(bool amdPresent, bool intelPresent, uint64_t nowMs) {
    source_ = L"";
    if (InSessionZero()) return -1;

    if (amdPresent && !adlxFaulted_ &&
        (adlxModule_ || (nowMs >= adlxRetryAtMs_ && adlxLoads_ < kMaxLoadsPerProcess))) {
        if (adlxModule_ || OpenAdlx()) {
            const int t = ReadAdlx();
            if (t > 0) {
                adlxMisses_ = 0;
                source_ = L"ADLX";
                return t;
            }
            // A few empty reads in a row (sensor not reporting): unload instead of asking forever.
            if (adlxModule_ && ++adlxMisses_ >= kMissesBeforeClose) CloseAdlx();
        }
        if (!adlxModule_) {
            adlxMisses_ = 0;
            adlxRetryAtMs_ = nowMs + kRetryAfterFailureMs;
        }
    }
    if (intelPresent && !zeFaulted_ &&
        (zeModule_ || (nowMs >= zeRetryAtMs_ && zeLoads_ < kMaxLoadsPerProcess))) {
        if (zeModule_ || OpenLevelZero()) {
            const int t = ReadLevelZero();
            if (t > 0) {
                zeMisses_ = 0;
                source_ = L"Level Zero";
                return t;
            }
            if (zeModule_ && ++zeMisses_ >= kMissesBeforeClose) CloseLevelZero();
        }
        if (!zeModule_) {
            zeMisses_ = 0;
            zeRetryAtMs_ = nowMs + kRetryAfterFailureMs;
        }
    }
    return -1;
}

void GpuVendorTemp::Release() {
    CloseAdlx();
    CloseLevelZero();
}

void GpuVendorTemp::ForgetFailures() {
    adlxRetryAtMs_ = 0;
    zeRetryAtMs_ = 0;
    adlxMisses_ = 0;
    zeMisses_ = 0;
}

bool GpuVendorTemp::OpenAdlx() {
    const SIZE_T privateBefore = PrivateBytes();
    ++adlxLoads_;
    adlxModule_ = LoadSystemLibrary(adlx_min::kAdlxDllName);
    if (!adlxModule_) {
        adlxLoads_ = kMaxLoadsPerProcess;  // no driver library at all: nothing to retry
        return false;
    }
    const auto queryVersion = Proc<adlx_min::ADLXQueryFullVersion_Fn>(adlxModule_, adlx_min::kAdlxQueryFullVersionName);
    const auto init = Proc<adlx_min::ADLXInitialize_Fn>(adlxModule_, adlx_min::kAdlxInitializeName);
    const auto terminate = Proc<adlx_min::ADLXTerminate_Fn>(adlxModule_, adlx_min::kAdlxTerminateName);
    if (!init || !terminate) {
        RawFreeLibrary(adlxModule_);
        adlxModule_ = nullptr;
        return false;
    }
    adlx_min::adlx_uint64 driverVersion = 0;
    if (queryVersion && !RawAdlxQueryVersion(queryVersion, &driverVersion)) driverVersion = 0;
    const adlx_min::adlx_uint64 request = ChooseAdlxRequestVersion(driverVersion, adlx_min::kAdlxHeaderFullVersion);

    adlx_min::IADLXGPU* gpus[kMaxGpus]{};
    const int count = RawAdlxOpen(init, request, &adlxSystem_, &adlxPerf_, gpus, kMaxGpus);
    adlxTerminate_ = reinterpret_cast<void*>(terminate);
    if (count <= 0) {
        // Initialized ADLX (or part of it) is torn down before the module goes away.
        RawAdlxClose(adlxPerf_, gpus, std::max(count, 0), adlxSystem_ ? terminate : nullptr);
        adlxPerf_ = nullptr;
        adlxSystem_ = nullptr;
        adlxTerminate_ = nullptr;
        RawFreeLibrary(adlxModule_);
        adlxModule_ = nullptr;
        if (count == kRawFault) adlxFaulted_ = true;  // faulted once: not in this process again
        return false;
    }
    adlxGpus_.assign(gpus, gpus + count);
    const SIZE_T privateAfter = PrivateBytes();
    if (privateBefore != 0 && privateAfter > privateBefore + kMaxPrivateGrowthBytes) {
        CloseAdlx();
        adlxLoads_ = kMaxLoadsPerProcess;  // too heavy for the memory budget: not in this process again
        return false;
    }
    return true;
}

int GpuVendorTemp::ReadAdlx() {
    if (!adlxModule_ || !adlxPerf_ || adlxGpus_.empty()) return -1;
    double best = 0.0;
    const int r = RawAdlxRead(adlxPerf_, adlxGpus_.data(), static_cast<int>(adlxGpus_.size()), &best);
    if (r == kRawFault) {
        CloseAdlx();
        adlxFaulted_ = true;
        return -1;
    }
    return r > 0 ? VendorTempToCelsius(best) : -1;
}

void GpuVendorTemp::CloseAdlx() {
    if (!adlxModule_) return;
    RawAdlxClose(adlxPerf_, adlxGpus_.data(), static_cast<int>(adlxGpus_.size()),
                 reinterpret_cast<adlx_min::ADLXTerminate_Fn>(adlxTerminate_));
    adlxGpus_.clear();
    adlxPerf_ = nullptr;
    adlxSystem_ = nullptr;
    adlxTerminate_ = nullptr;
    RawFreeLibrary(adlxModule_);
    adlxModule_ = nullptr;
}

bool GpuVendorTemp::OpenLevelZero() {
    const SIZE_T privateBefore = PrivateBytes();
    ++zeLoads_;
    zeModule_ = LoadSystemLibrary(ze_min::kLevelZeroDllName);
    if (!zeModule_) {
        zeLoads_ = kMaxLoadsPerProcess;
        return false;
    }
    ZeFns fns;
    fns.init = Proc<ze_min::zesInit_Fn>(zeModule_, "zesInit");  // loader 1.5+: Sysman without ZES_ENABLE_SYSMAN
    fns.driverGet = Proc<ze_min::zesDriverGet_Fn>(zeModule_, "zesDriverGet");
    fns.deviceGet = Proc<ze_min::zesDeviceGet_Fn>(zeModule_, "zesDeviceGet");
    fns.enumSensors = Proc<ze_min::zesDeviceEnumTemperatureSensors_Fn>(zeModule_, "zesDeviceEnumTemperatureSensors");
    fns.getProps = Proc<ze_min::zesTemperatureGetProperties_Fn>(zeModule_, "zesTemperatureGetProperties");
    fns.getState = Proc<ze_min::zesTemperatureGetState_Fn>(zeModule_, "zesTemperatureGetState");
    int count = -1;
    ze_min::zes_temp_handle_t sensors[kMaxSensors]{};
    if (fns.init && fns.driverGet && fns.deviceGet && fns.enumSensors && fns.getProps && fns.getState) {
        count = RawZeOpen(&fns, sensors, kMaxSensors);
    }
    if (count <= 0) {
        RawFreeLibrary(zeModule_);
        zeModule_ = nullptr;
        if (count == kRawFault) zeFaulted_ = true;
        return false;
    }
    zeGetState_ = reinterpret_cast<void*>(fns.getState);
    zeSensors_.assign(sensors, sensors + count);
    const SIZE_T privateAfter = PrivateBytes();
    if (privateBefore != 0 && privateAfter > privateBefore + kMaxPrivateGrowthBytes) {
        CloseLevelZero();
        zeLoads_ = kMaxLoadsPerProcess;
        return false;
    }
    return true;
}

int GpuVendorTemp::ReadLevelZero() {
    if (!zeModule_ || !zeGetState_ || zeSensors_.empty()) return -1;
    double best = 0.0;
    const int r = RawZeRead(reinterpret_cast<ze_min::zesTemperatureGetState_Fn>(zeGetState_), zeSensors_.data(),
                            static_cast<int>(zeSensors_.size()), &best);
    if (r == kRawFault) {
        CloseLevelZero();
        zeFaulted_ = true;
        return -1;
    }
    return r > 0 ? VendorTempToCelsius(best) : -1;
}

void GpuVendorTemp::CloseLevelZero() {
    if (!zeModule_) return;
    zeSensors_.clear();
    zeGetState_ = nullptr;
    RawFreeLibrary(zeModule_);
    zeModule_ = nullptr;
}

} // namespace tamado
