#include "sensors/SystemSensors.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <unordered_map>
#include <vector>

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <d3dkmthk.h>

namespace tamado {

namespace {

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
constexpr uint64_t kIdleVramIntervalMs = 1500;
constexpr uint64_t kOpenVramIntervalMs = 1500;

bool HasCounterData(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

uint64_t FileTimeToU64(const FILETIME& ft) {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

template <typename Visitor>
void VisitGraphicsAdapters(Visitor visit) {
    D3DKMT_ENUMADAPTERS2 request{};
    if (D3DKMTEnumAdapters2(&request) != 0 || request.NumAdapters == 0) return;

    std::vector<D3DKMT_ADAPTERINFO> adapters(request.NumAdapters);
    request.pAdapters = adapters.data();
    if (D3DKMTEnumAdapters2(&request) != 0) return;

    for (ULONG i = 0; i < request.NumAdapters; ++i) {
        visit(adapters[i]);
        const D3DKMT_CLOSEADAPTER close{adapters[i].hAdapter};
        D3DKMTCloseAdapter(&close);
    }
}

template <typename Result>
bool ReadAdapterInfo(D3DKMT_HANDLE adapter, KMTQUERYADAPTERINFOTYPE type, Result& result) {
    const D3DKMT_QUERYADAPTERINFO query{adapter, type, &result, sizeof(result)};
    return D3DKMTQueryAdapterInfo(&query) == 0;
}

// NVML fallback (только если nvml.dll уже установлен на ПК)
using FnNvmlInitV2 = int(*)();
using FnNvmlDeviceGetCountV2 = int(*)(unsigned int*);
using FnNvmlDeviceGetHandleByIndexV2 = int(*)(unsigned int, void**);
using FnNvmlDeviceGetTemperature = int(*)(void*, int, unsigned int*);

int QueryWddmGpuTempC() {
    int bestTemp = -1;
    VisitGraphicsAdapters([&](const D3DKMT_ADAPTERINFO& adapter) {
        D3DKMT_ADAPTER_PERFDATA perf{};
        if (ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERPERFDATA, perf) && perf.Temperature > 0) {
            const int tempC = static_cast<int>((perf.Temperature + 5) / 10);
            if (tempC >= 5 && tempC <= 125) {
                bestTemp = std::max(bestTemp, tempC);
            }
        }
    });
    return bestTemp;
}

struct DedicatedGpu {
    LUID luid{};
    uint64_t capacityBytes = 0;
    std::wstring name;
};

DedicatedGpu FindDedicatedGpu() {
    DedicatedGpu selected{};
    VisitGraphicsAdapters([&](const D3DKMT_ADAPTERINFO& adapter) {
        D3DKMT_ADAPTERTYPE type{};
        if (!ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERTYPE, type) || type.SoftwareDevice) return;

        D3DKMT_SEGMENTSIZEINFO size{};
        if (!ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_GETSEGMENTSIZE, size) ||
            size.DedicatedVideoMemorySize <= selected.capacityBytes) return;

        D3DKMT_ADAPTERREGISTRYINFO registry{};
        ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERREGISTRYINFO, registry);
        registry.AdapterString[_countof(registry.AdapterString) - 1] = L'\0';
        selected.luid = adapter.AdapterLuid;
        selected.capacityBytes = size.DedicatedVideoMemorySize;
        selected.name = registry.AdapterString;
    });
    return selected;
}

} // namespace

SystemSensorsMonitor::~SystemSensorsMonitor() {
    Shutdown();
}

void SystemSensorsMonitor::Initialize() {
    if (initialized_) return;
    initialized_ = true;
}

void SystemSensorsMonitor::Shutdown() {
    CloseCpuPdh();
    ClosePdh();
    {
        vramInitialized_ = false;
        vramAdapterLuid_ = {};
        vramSegments_.clear();
        vramCapacityBytes_ = 0;
        lastVramSampleMs_ = 0;
        last_.vramPercent = -1;
        last_.vramUsedGb = 0.0;
        last_.vramTotalGb = 0.0;
        last_.gpuName.clear();
    }
    if (nvmlModule_) {
        FreeLibrary(nvmlModule_);
        nvmlModule_ = nullptr;
    }
    nvmlChecked_ = false;
    hasPrevCpu_ = false;
    hasPrevNet_ = false;
    prevProcCpu100ns_.clear();
    prevProcTickMs_ = 0;
    initialized_ = false;
}

void SystemSensorsMonitor::CloseCpuPdh() {
    if (cpuPdhQuery_) PdhCloseQuery(cpuPdhQuery_);
    cpuPdhQuery_ = nullptr;
    cpuUtilityCounter_ = nullptr;
    cpuPdhInitialized_ = false;
}

int SystemSensorsMonitor::SampleCpuFallback() {
    FILETIME idleFt{}, kernelFt{}, userFt{};
    if (!GetSystemTimes(&idleFt, &kernelFt, &userFt)) {
        return last_.cpuPercent;
    }

    const uint64_t idle = FileTimeToU64(idleFt);
    const uint64_t kernel = FileTimeToU64(kernelFt);
    const uint64_t user = FileTimeToU64(userFt);

    if (!hasPrevCpu_) {
        prevIdle_ = idle;
        prevKernel_ = kernel;
        prevUser_ = user;
        hasPrevCpu_ = true;
        return 0;
    }

    const uint64_t dIdle = idle - prevIdle_;
    const uint64_t dKernel = kernel - prevKernel_;
    const uint64_t dUser = user - prevUser_;
    const uint64_t total = dKernel + dUser;

    prevIdle_ = idle;
    prevKernel_ = kernel;
    prevUser_ = user;

    if (total == 0) {
        return last_.cpuPercent >= 0 ? last_.cpuPercent : 0;
    }
    const double busy = static_cast<double>(total > dIdle ? (total - dIdle) : 0);
    const int pct = static_cast<int>((busy * 100.0) / static_cast<double>(total) + 0.5);
    return std::clamp(pct, 0, 100);
}

int SystemSensorsMonitor::SampleCpu() {
    const int fallbackPct = SampleCpuFallback();

    // Windows 11 Task Manager uses "% Processor Utility" (frequency-scaled via hardware APERF/MPERF).
    // Keep it in its own lightweight PDH query, separate from the heavier GPU Engine provider.
    if (!cpuPdhInitialized_) {
        cpuPdhInitialized_ = true;
        if (PdhOpenQueryW(nullptr, 0, &cpuPdhQuery_) == ERROR_SUCCESS) {
            if (PdhAddEnglishCounterW(cpuPdhQuery_, L"\\Processor Information(_Total)\\% Processor Utility", 0, &cpuUtilityCounter_) == ERROR_SUCCESS) {
                PdhCollectQueryData(cpuPdhQuery_);
            } else {
                PdhCloseQuery(cpuPdhQuery_);
                cpuPdhQuery_ = nullptr;
                cpuUtilityCounter_ = nullptr;
            }
        }
        return fallbackPct;
    }

    if (cpuPdhQuery_ && cpuUtilityCounter_ && PdhCollectQueryData(cpuPdhQuery_) == ERROR_SUCCESS) {
        PDH_FMT_COUNTERVALUE val{};
        if (PdhGetFormattedCounterValue(cpuUtilityCounter_, PDH_FMT_DOUBLE, nullptr, &val) == ERROR_SUCCESS &&
            HasCounterData(val.CStatus) && val.doubleValue >= 0.0) {
            return std::clamp(static_cast<int>(val.doubleValue + 0.5), 0, 100);
        }
    }

    return fallbackPct;
}

void SystemSensorsMonitor::SampleRam(SystemSensorsSnapshot& out) {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return;

    const double totalGb = static_cast<double>(ms.ullTotalPhys) / kGiB;
    const double availGb = static_cast<double>(ms.ullAvailPhys) / kGiB;
    out.ramTotalGb = totalGb;
    out.ramUsedGb = std::max(0.0, totalGb - availGb);
    out.ramPercent = static_cast<int>(ms.dwMemoryLoad);
}

void SystemSensorsMonitor::SampleNetwork(SystemSensorsSnapshot& out) {
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) {
        return;
    }

    uint64_t rxTotal = 0;
    uint64_t txTotal = 0;
    bool foundHw = false;

    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (row.OperStatus != IfOperStatusUp) continue;
        if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
        if (row.InterfaceAndOperStatusFlags.FilterInterface) continue;
        if (!row.InterfaceAndOperStatusFlags.HardwareInterface) continue;

        rxTotal += row.InOctets;
        txTotal += row.OutOctets;
        foundHw = true;
    }

    if (!foundHw) {
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp) continue;
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
            if (row.InterfaceAndOperStatusFlags.FilterInterface) continue;

            rxTotal += row.InOctets;
            txTotal += row.OutOctets;
        }
    }

    FreeMibTable(table);

    const uint64_t nowMs = GetTickCount64();
    if (!hasPrevNet_) {
        prevNetRx_ = rxTotal;
        prevNetTx_ = txTotal;
        prevNetTickMs_ = nowMs;
        hasPrevNet_ = true;
        out.netDownBytesPerSec = 0.0;
        out.netUpBytesPerSec = 0.0;
        return;
    }

    const uint64_t elapsedMs = nowMs > prevNetTickMs_ ? (nowMs - prevNetTickMs_) : 0;
    if (elapsedMs >= 100) {
        const double sec = static_cast<double>(elapsedMs) / 1000.0;
        const double dRx = rxTotal >= prevNetRx_ ? static_cast<double>(rxTotal - prevNetRx_) : 0.0;
        const double dTx = txTotal >= prevNetTx_ ? static_cast<double>(txTotal - prevNetTx_) : 0.0;
        out.netDownBytesPerSec = dRx / sec;
        out.netUpBytesPerSec = dTx / sec;
        prevNetRx_ = rxTotal;
        prevNetTx_ = txTotal;
        prevNetTickMs_ = nowMs;
    }
}

void SystemSensorsMonitor::SamplePdh(SystemSensorsSnapshot& out, bool wantGpu, bool wantDisk) {
    if (!wantDisk) out.diskPercent = -1;
    if (!wantGpu) out.gpuPercent = -1;
    if (!wantGpu && !wantDisk) {
        if (pdhInitialized_) ClosePdh();
        return;
    }
    if (!pdhInitialized_) {
        pdhInitialized_ = true;
        if (PdhOpenQueryW(nullptr, 0, &pdhQuery_) != ERROR_SUCCESS) return;
    }
    if (!pdhQuery_) return;
    if (wantDisk && !diskCounter_) {
        if (PdhAddEnglishCounterW(pdhQuery_, L"\\PhysicalDisk(_Total)\\% Disk Time", 0, &diskCounter_) != ERROR_SUCCESS) {
            diskCounter_ = nullptr;
        }
    }
    if (wantGpu && !gpuCounter_) {
        if (PdhAddEnglishCounterW(pdhQuery_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter_) != ERROR_SUCCESS) {
            gpuCounter_ = nullptr;
        }
    }
    if (!diskCounter_ && !gpuCounter_) return;
    if (PdhCollectQueryData(pdhQuery_) != ERROR_SUCCESS) return;

    if (wantDisk && diskCounter_) {
        PDH_FMT_COUNTERVALUE val{};
        if (PdhGetFormattedCounterValue(diskCounter_, PDH_FMT_DOUBLE, nullptr, &val) == ERROR_SUCCESS &&
            HasCounterData(val.CStatus)) {
            out.diskPercent = std::clamp(static_cast<int>(val.doubleValue + 0.5), 0, 100);
        }
    }

    if (wantGpu && gpuCounter_) {
        DWORD bufSize = 0;
        DWORD itemCount = 0;
        PDH_STATUS st = PdhGetFormattedCounterArrayW(gpuCounter_, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
        if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bufSize > 0) {
            std::vector<BYTE> buf(bufSize);
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
            if (PdhGetFormattedCounterArrayW(gpuCounter_, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) == ERROR_SUCCESS) {
                double sum = 0.0;
                bool hasData = false;
                for (DWORD i = 0; i < itemCount; ++i) {
                    if (HasCounterData(items[i].FmtValue.CStatus) && items[i].FmtValue.doubleValue >= 0.0) {
                        sum += items[i].FmtValue.doubleValue;
                        hasData = true;
                    }
                }
                if (hasData) out.gpuPercent = static_cast<int>(std::min(100.0, sum) + 0.5);
            }
        }
    }
}

void SystemSensorsMonitor::ClosePdh() {
    if (pdhQuery_) PdhCloseQuery(pdhQuery_);
    pdhQuery_ = nullptr;
    diskCounter_ = nullptr;
    gpuCounter_ = nullptr;
    pdhInitialized_ = false;
}

void SystemSensorsMonitor::InitializeVram() {
    const DedicatedGpu adapter = FindDedicatedGpu();
    if (adapter.capacityBytes == 0) return;

    // Adapter segments cover every process. Read WDDM directly rather than
    // loading the PDH GPU provider into the otherwise lightweight idle path.
    D3DKMT_QUERYSTATISTICS query{};
    query.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    query.AdapterLuid = adapter.luid;
    if (D3DKMTQueryStatistics(&query) != 0) return;
    const ULONG segmentCount = query.QueryResult.AdapterInformation.NbSegments;
    if (segmentCount == 0 || segmentCount > 256) return;
    std::vector<ULONG> dedicatedSegments;
    for (ULONG i = 0; i < segmentCount; ++i) {
        query = {};
        query.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
        query.AdapterLuid = adapter.luid;
        query.QuerySegment.SegmentId = i;
        if (D3DKMTQueryStatistics(&query) != 0) return;
        if (!query.QueryResult.SegmentInformation.Aperture) dedicatedSegments.push_back(i);
    }
    if (dedicatedSegments.empty()) return;
    vramAdapterLuid_ = adapter.luid;
    vramSegments_ = std::move(dedicatedSegments);
    vramCapacityBytes_ = adapter.capacityBytes;
    last_.gpuName = adapter.name;
}

void SystemSensorsMonitor::SampleVram(SystemSensorsSnapshot& out, uint64_t intervalMs) {
    if (vramSegments_.empty()) return;
    const uint64_t now = GetTickCount64();
    if (lastVramSampleMs_ != 0 && now - lastVramSampleMs_ < intervalMs) return;
    lastVramSampleMs_ = now;

    out.vramPercent = -1;
    out.vramUsedGb = 0.0;
    out.vramTotalGb = 0.0;
    uint64_t committedBytes = 0;
    for (const ULONG segment : vramSegments_) {
        D3DKMT_QUERYSTATISTICS query{};
        query.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
        query.AdapterLuid = vramAdapterLuid_;
        query.QuerySegment.SegmentId = segment;
        if (D3DKMTQueryStatistics(&query) != 0) return;
        committedBytes += query.QueryResult.SegmentInformation.BytesCommitted;
    }
    const double usedBytes = static_cast<double>(committedBytes);
    const double capacityBytes = static_cast<double>(vramCapacityBytes_);
    out.vramUsedGb = usedBytes / kGiB;
    out.vramTotalGb = capacityBytes / kGiB;
    out.vramPercent = static_cast<int>(std::min(100.0, usedBytes * 100.0 / capacityBytes) + 0.5);
}

int SystemSensorsMonitor::SampleGpuTemp() {
    const int wddmTemp = QueryWddmGpuTempC();
    if (wddmTemp > 0) {
        return wddmTemp;
    }

    if (!nvmlChecked_) {
        nvmlChecked_ = true;
        nvmlModule_ = LoadLibraryW(L"nvml.dll");
        if (nvmlModule_) {
            auto fnInit = reinterpret_cast<FnNvmlInitV2>(GetProcAddress(nvmlModule_, "nvmlInit_v2"));
            if (!fnInit || fnInit() != 0) {
                FreeLibrary(nvmlModule_);
                nvmlModule_ = nullptr;
            }
        }
    }

    if (nvmlModule_) {
        auto fnCount = reinterpret_cast<FnNvmlDeviceGetCountV2>(GetProcAddress(nvmlModule_, "nvmlDeviceGetCount_v2"));
        auto fnHandle = reinterpret_cast<FnNvmlDeviceGetHandleByIndexV2>(GetProcAddress(nvmlModule_, "nvmlDeviceGetHandleByIndex_v2"));
        auto fnTemp = reinterpret_cast<FnNvmlDeviceGetTemperature>(GetProcAddress(nvmlModule_, "nvmlDeviceGetTemperature"));
        if (fnCount && fnHandle && fnTemp) {
            unsigned int count = 0;
            if (fnCount(&count) == 0 && count > 0) {
                void* dev = nullptr;
                unsigned int temp = 0;
                if (fnHandle(0, &dev) == 0 && fnTemp(dev, 0, &temp) == 0) {
                    if (temp >= 5 && temp <= 125) {
                        return static_cast<int>(temp);
                    }
                }
            }
        }
    }

    return -1;
}

void SystemSensorsMonitor::SampleTopProcesses(SystemSensorsSnapshot& out) {
    out.topCpu.clear();
    out.topRam.clear();

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    const uint64_t nowMs = GetTickCount64();
    const uint64_t elapsedMs = (prevProcTickMs_ > 0 && nowMs > prevProcTickMs_) ? (nowMs - prevProcTickMs_) : 0;
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    const double numCores = std::max(1.0, static_cast<double>(sysInfo.dwNumberOfProcessors));

    std::map<DWORD, uint64_t> nextProcCpu;
    struct Agg {
        std::wstring displayName;
        double cpuPct = 0.0;
        double ramMb = 0.0;
    };
    std::unordered_map<std::wstring, Agg> byName;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            const DWORD pid = pe.th32ProcessID;
            if (pid <= 4) continue;

            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!proc) continue;

            std::wstring rawName = pe.szExeFile;
            if (rawName.size() > 4) {
                std::wstring tail = rawName.substr(rawName.size() - 4);
                for (auto& ch : tail) ch = static_cast<wchar_t>(std::towlower(ch));
                if (tail == L".exe") rawName.resize(rawName.size() - 4);
            }
            std::wstring key = rawName;
            for (auto& ch : key) ch = static_cast<wchar_t>(std::towlower(ch));

            auto& agg = byName[key];
            if (agg.displayName.empty()) agg.displayName = rawName;

            PROCESS_MEMORY_COUNTERS pmc{};
            pmc.cb = sizeof(pmc);
            if (GetProcessMemoryInfo(proc, &pmc, sizeof(pmc))) {
                agg.ramMb += static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
            }

            FILETIME createT{}, exitT{}, kernelT{}, userT{};
            if (GetProcessTimes(proc, &createT, &exitT, &kernelT, &userT)) {
                const uint64_t total100ns = FileTimeToU64(kernelT) + FileTimeToU64(userT);
                nextProcCpu[pid] = total100ns;
                if (elapsedMs >= 100) {
                    const auto it = prevProcCpu100ns_.find(pid);
                    if (it != prevProcCpu100ns_.end() && total100ns >= it->second) {
                        const double delta100ns = static_cast<double>(total100ns - it->second);
                        const double elapsed100ns = static_cast<double>(elapsedMs) * 10000.0;
                        agg.cpuPct += (delta100ns / (elapsed100ns * numCores)) * 100.0;
                    }
                }
            }
            CloseHandle(proc);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    prevProcCpu100ns_ = std::move(nextProcCpu);
    prevProcTickMs_ = nowMs;

    std::vector<TopProcessInfo> list;
    list.reserve(byName.size());
    for (const auto& [k, agg] : byName) {
        if (agg.displayName.empty()) continue;
        list.push_back({agg.displayName, std::clamp(static_cast<int>(agg.cpuPct + 0.5), 0, 100), agg.ramMb});
    }

    auto ramList = list;
    std::sort(ramList.begin(), ramList.end(), [](const TopProcessInfo& a, const TopProcessInfo& b) {
        return a.ramMb > b.ramMb;
    });
    for (size_t i = 0; i < ramList.size() && i < 3; ++i) {
        if (ramList[i].ramMb >= 1.0) out.topRam.push_back(ramList[i]);
    }

    std::sort(list.begin(), list.end(), [](const TopProcessInfo& a, const TopProcessInfo& b) {
        if (a.cpuPercent != b.cpuPercent) return a.cpuPercent > b.cpuPercent;
        return a.ramMb > b.ramMb;
    });
    for (size_t i = 0; i < list.size() && i < 3; ++i) {
        if (list[i].cpuPercent > 0 || elapsedMs < 100) out.topCpu.push_back(list[i]);
    }
}

SystemSensorsSnapshot SystemSensorsMonitor::Sample(const SensorSampleMask& mask, uint64_t vramIntervalMs) {
    if (!initialized_) Initialize();
    SystemSensorsSnapshot snap = last_;

    if (mask.cpu) {
        snap.cpuPercent = SampleCpu();
    } else {
        if (cpuPdhInitialized_) CloseCpuPdh();
        hasPrevCpu_ = false;
        snap.cpuPercent = -1;
    }

    if (mask.ram) {
        SampleRam(snap);
    }

    if (mask.network) {
        SampleNetwork(snap);
    } else {
        hasPrevNet_ = false;
    }

    SamplePdh(snap, mask.gpu, mask.disk);

    if (mask.vram) {
        if (!vramInitialized_) {
            vramInitialized_ = true;
            InitializeVram();
            snap.gpuName = last_.gpuName;
        }
        SampleVram(snap, vramIntervalMs);
    }

    if (mask.gpuTemp) {
        snap.gpuTempC = SampleGpuTemp();
    } else {
        snap.gpuTempC = -1;
    }

    if (mask.topProcesses) {
        SampleTopProcesses(snap);
    } else if (!prevProcCpu100ns_.empty()) {
        prevProcCpu100ns_.clear();
        prevProcTickMs_ = 0;
        snap.topCpu.clear();
        snap.topRam.clear();
    }

    snap.hasData = mask.Any();
    last_ = snap;
    return snap;
}

SystemSensorsSnapshot SystemSensorsMonitor::SampleFast() {
    SensorSampleMask mask{};
    mask.cpu = true;
    mask.ram = true;
    mask.vram = true;
    return Sample(mask, kIdleVramIntervalMs);
}

SystemSensorsSnapshot SystemSensorsMonitor::SampleFull(bool includeTopProcesses) {
    SensorSampleMask mask{};
    mask.cpu = true;
    mask.ram = true;
    mask.vram = true;
    mask.gpu = true;
    mask.gpuTemp = true;
    mask.disk = true;
    mask.network = true;
    mask.topProcesses = includeTopProcesses;
    return Sample(mask, kOpenVramIntervalMs);
}

} // namespace tamado
