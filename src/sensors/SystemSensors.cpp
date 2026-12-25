#include "sensors/SystemSensors.h"

#include "app/SystemPaths.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <pdhmsg.h>
#include <winioctl.h>
#include <winternl.h>
#include <cfgmgr32.h>
#include <d3dkmthk.h>

namespace tamado {

namespace {

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
constexpr double kMiB = 1024.0 * 1024.0;
constexpr uint64_t kIdleVramIntervalMs = 1500;
constexpr uint64_t kOpenVramIntervalMs = 1500;
constexpr uint64_t kGpuInventoryTtlMs = 60 * 1000;
constexpr int kMaxPhysicalDrives = 32;
constexpr size_t kInitialProcBufferBytes = 512 * 1024;

// GUID_DISPLAY_DEVICE_ARRIVAL (ntddvdeo.h) and DEVPKEY_Device_InstanceId (devpkey.h), defined
// locally so this translation unit does not need INITGUID.
constexpr GUID kGuidDisplayDeviceArrival = {0x1CA05180, 0xA699, 0x450A, {0x9A, 0x0C, 0xDE, 0x4F, 0xBE, 0x3D, 0xDD, 0x89}};
constexpr DEVPROPKEY kDevPKeyDeviceInstanceId = {{0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}}, 256};

bool HasCounterData(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

uint64_t FileTimeToU64(const FILETIME& ft) {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

uint64_t LuidKey(const LUID& luid) {
    return PackLuid(luid.LowPart, luid.HighPart);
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

// Real render GPUs only: no Microsoft Basic Render, no indirect (USB / Miracast) displays.
bool IsHardwareRenderAdapter(const D3DKMT_ADAPTERTYPE& type) {
    return !type.SoftwareDevice && type.RenderSupported && !type.IndirectDisplayDevice;
}

// NVML fallback (только если nvml.dll уже установлен на ПК)
using FnNvmlInitV2 = int(*)();
using FnNvmlShutdown = int(*)();
using FnNvmlDeviceGetCountV2 = int(*)(unsigned int*);
using FnNvmlDeviceGetHandleByIndexV2 = int(*)(unsigned int, void**);
using FnNvmlDeviceGetTemperature = int(*)(void*, int, unsigned int*);

struct DedicatedGpu {
    LUID luid{};
    uint64_t capacityBytes = 0;
    std::wstring name;
};

DedicatedGpu FindDedicatedGpu() {
    DedicatedGpu selected{};
    VisitGraphicsAdapters([&](const D3DKMT_ADAPTERINFO& adapter) {
        D3DKMT_ADAPTERTYPE type{};
        if (!ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERTYPE, type) || !IsHardwareRenderAdapter(type)) return;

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

// Maps hybrid dGPU LUIDs to their PnP device nodes through the display device interfaces.
// Reading PnP properties never powers a device up, unlike driver queries.
template <typename Node>
void ResolveHybridDevNodes(std::vector<Node>& nodes) {
    GUID guid = kGuidDisplayDeviceArrival;
    ULONG len = 0;
    if (CM_Get_Device_Interface_List_SizeW(&len, &guid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len <= 1) {
        return;
    }
    std::vector<wchar_t> list(len);
    if (CM_Get_Device_Interface_ListW(&guid, nullptr, list.data(), len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
        return;
    }
    for (const wchar_t* path = list.data(); *path; path += wcslen(path) + 1) {
        D3DKMT_OPENADAPTERFROMDEVICENAME open{};
        open.pDeviceName = path;
        if (D3DKMTOpenAdapterFromDeviceName(&open) != 0) continue;
        const uint64_t luid = LuidKey(open.AdapterLuid);
        const D3DKMT_CLOSEADAPTER close{open.hAdapter};
        D3DKMTCloseAdapter(&close);

        auto it = std::find_if(nodes.begin(), nodes.end(), [&](const Node& n) { return n.luid == luid; });
        if (it == nodes.end() || it->devInst != 0) continue;

        wchar_t instanceId[MAX_DEVICE_ID_LEN]{};
        DEVPROPTYPE propType = 0;
        ULONG size = sizeof(instanceId);
        if (CM_Get_Device_Interface_PropertyW(path, &kDevPKeyDeviceInstanceId, &propType,
                                              reinterpret_cast<PBYTE>(instanceId), &size, 0) != CR_SUCCESS) {
            continue;
        }
        DEVINST devInst = 0;
        if (CM_Locate_DevNodeW(&devInst, instanceId, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) {
            it->devInst = devInst;
        }
    }
}

// SYSTEM_PROCESS_INFORMATION with the fields winternl.h hides (layout stable since Windows 7).
struct NativeProcessInformation {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
};

using FnNtQuerySystemInformation = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSystemProcessInformation = 5;
constexpr LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004L);

FnNtQuerySystemInformation ResolveNtQuerySystemInformation() {
    static const auto fn = reinterpret_cast<FnNtQuerySystemInformation>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    return fn;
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
    CloseDisks();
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
        if (auto fnShutdown = reinterpret_cast<FnNvmlShutdown>(GetProcAddress(nvmlModule_, "nvmlShutdown"))) fnShutdown();
        FreeLibrary(nvmlModule_);
        nvmlModule_ = nullptr;
    }
    nvmlChecked_ = false;
    nvmlLoads_ = 0;  // the cap is about a laptop card falling asleep again and again, not about Win + L
    hybridTempPolicy_.Reset();
    hybridTempC_ = -1;
    hybridBusyPrevMs_ = 0;
    d3dkmtTempMisses_ = 0;
    vendorTemp_.ForgetFailures();  // a working vendor library stays loaded (see GpuVendorTemp)
    cpuTemp_.Shutdown();
    gpuInventory_ = {};
    hasPrevCpu_ = false;
    hasPrevNet_ = false;
    prevNet_.clear();
    ReleaseTopProcesses();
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

    netRows_.clear();
    netRows_.reserve(table->NumEntries);
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        NetInterfaceSample s{};
        s.luid = row.InterfaceLuid.Value;
        s.type = row.Type;
        s.operUp = row.OperStatus == IfOperStatusUp;
        s.hardware = row.InterfaceAndOperStatusFlags.HardwareInterface != 0;
        s.filter = row.InterfaceAndOperStatusFlags.FilterInterface != 0;
        s.endPoint = row.InterfaceAndOperStatusFlags.EndPointInterface != 0;
        s.connected = row.MediaConnectState == MediaConnectStateConnected || row.TransmitLinkSpeed > 0;
        s.inOctets = row.InOctets;
        s.outOctets = row.OutOctets;
        netRows_.push_back(s);
    }
    FreeMibTable(table);

    const std::vector<size_t> selected = SelectUnderlayInterfaces(netRows_);
    const uint64_t nowMs = GetTickCount64();
    if (!hasPrevNet_) {
        prevNet_.clear();
        AccumulateNetworkDelta(netRows_, selected, prevNet_);
        prevNetTickMs_ = nowMs;
        hasPrevNet_ = true;
        out.netDownBytesPerSec = 0.0;
        out.netUpBytesPerSec = 0.0;
        out.warmingUp = true;
        return;
    }

    const uint64_t elapsedMs = nowMs > prevNetTickMs_ ? (nowMs - prevNetTickMs_) : 0;
    if (elapsedMs >= 100) {
        const double sec = static_cast<double>(elapsedMs) / 1000.0;
        const NetDelta delta = AccumulateNetworkDelta(netRows_, selected, prevNet_);
        out.netDownBytesPerSec = static_cast<double>(delta.rxBytes) / sec;
        out.netUpBytesPerSec = static_cast<double>(delta.txBytes) / sec;
        prevNetTickMs_ = nowMs;
    }
}

void SystemSensorsMonitor::OpenDisks() {
    CloseDisks();
    disksOpened_ = true;
    // Access 0 is enough for IOCTL_DISK_PERFORMANCE (FILE_ANY_ACCESS) and needs no elevation.
    // Only DISK_PERFORMANCE is read here: never IOCTL_STORAGE_QUERY_PROPERTY, which can crash
    // NVMe drives behind the Intel VMD driver (iaStorVD.sys).
    for (int i = 0; i < kMaxPhysicalDrives; ++i) {
        wchar_t path[40]{};
        swprintf_s(path, L"\\\\.\\PhysicalDrive%d", i);
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        DISK_PERFORMANCE perf{};
        DWORD ret = 0;
        if (!DeviceIoControl(h, IOCTL_DISK_PERFORMANCE, nullptr, 0, &perf, sizeof(perf), &ret, nullptr)) {
            CloseHandle(h);
            continue;
        }
        DiskCounter d{};
        d.handle = h;
        d.hasPrev = true;
        d.prevIdle = static_cast<uint64_t>(perf.IdleTime.QuadPart);
        d.prevQuery = static_cast<uint64_t>(perf.QueryTime.QuadPart);
        d.prevIoCount = perf.ReadCount + perf.WriteCount;
        disks_.push_back(d);
    }
}

void SystemSensorsMonitor::CloseDisks() {
    for (auto& d : disks_) {
        if (d.handle != INVALID_HANDLE_VALUE) CloseHandle(d.handle);
    }
    disks_.clear();
    disksOpened_ = false;
}

void SystemSensorsMonitor::SampleDisk(SystemSensorsSnapshot& out, bool& needPdhFallback) {
    needPdhFallback = false;
    if (!disksOpened_) {
        OpenDisks();
        if (disks_.empty()) {
            needPdhFallback = true;  // no IOCTL access (VM / exotic driver): PDH until the popup closes
            return;
        }
        out.diskPercent = -1;  // baseline only; the next tick has a real interval
        out.warmingUp = true;
        return;
    }
    if (disks_.empty()) {
        needPdhFallback = true;
        return;
    }

    int busiest = -1;
    bool anyRead = false;
    for (auto& d : disks_) {
        DISK_PERFORMANCE perf{};
        DWORD ret = 0;
        if (!DeviceIoControl(d.handle, IOCTL_DISK_PERFORMANCE, nullptr, 0, &perf, sizeof(perf), &ret, nullptr)) continue;
        anyRead = true;
        const uint64_t idle = static_cast<uint64_t>(perf.IdleTime.QuadPart);
        const uint64_t query = static_cast<uint64_t>(perf.QueryTime.QuadPart);
        const uint32_t io = perf.ReadCount + perf.WriteCount;
        if (d.hasPrev) {
            const int pct = ComputeDiskActivePercent(d.prevIdle, idle, d.prevQuery, query,
                                                     static_cast<uint32_t>(io - d.prevIoCount), perf.QueueDepth);
            busiest = std::max(busiest, pct);
        }
        d.prevIdle = idle;
        d.prevQuery = query;
        d.prevIoCount = io;
        d.hasPrev = true;
    }
    if (!anyRead) {
        needPdhFallback = true;
        return;
    }
    if (busiest >= 0) out.diskPercent = busiest;
}

void SystemSensorsMonitor::SamplePdh(SystemSensorsSnapshot& out, bool wantGpu, bool wantDiskFallback) {
    if (!wantGpu) out.gpuPercent = -1;
    if (!wantGpu && !wantDiskFallback) {
        if (pdhInitialized_) ClosePdh();
        return;
    }
    if (!pdhInitialized_) {
        pdhInitialized_ = true;
        if (PdhOpenQueryW(nullptr, 0, &pdhQuery_) != ERROR_SUCCESS) return;
    }
    if (!pdhQuery_) return;
    if (wantDiskFallback && !diskIdleCounter_) {
        if (PdhAddEnglishCounterW(pdhQuery_, L"\\PhysicalDisk(_Total)\\% Idle Time", 0, &diskIdleCounter_) != ERROR_SUCCESS) {
            diskIdleCounter_ = nullptr;
        }
    }
    if (wantGpu && !gpuCounter_) {
        if (PdhAddEnglishCounterW(pdhQuery_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter_) != ERROR_SUCCESS) {
            gpuCounter_ = nullptr;
        }
    }
    if (!diskIdleCounter_ && !gpuCounter_) return;
    if (PdhCollectQueryData(pdhQuery_) != ERROR_SUCCESS) return;

    if (wantDiskFallback && diskIdleCounter_) {
        PDH_FMT_COUNTERVALUE val{};
        if (PdhGetFormattedCounterValue(diskIdleCounter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &val) == ERROR_SUCCESS &&
            HasCounterData(val.CStatus)) {
            out.diskPercent = std::clamp(static_cast<int>(std::lround(100.0 - val.doubleValue)), 0, 100);
        }
    }

    if (wantGpu && gpuCounter_) {
        EnsureGpuInventory();
        DWORD bufSize = 0;
        DWORD itemCount = 0;
        const PDH_STATUS st = PdhGetFormattedCounterArrayW(gpuCounter_, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
        if (st == ERROR_SUCCESS && itemCount == 0) {
            out.gpuPercent = 0;  // no GPU engine instances at all: the GPU is idle
        } else if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bufSize > 0) {
            // Instances can appear between the two calls: leave some headroom.
            const size_t want = static_cast<size_t>(bufSize) + 4096;
            if (gpuCounterBuf_.size() < want) gpuCounterBuf_.resize(want);
            DWORD size = static_cast<DWORD>(gpuCounterBuf_.size());
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(gpuCounterBuf_.data());
            if (PdhGetFormattedCounterArrayW(gpuCounter_, PDH_FMT_DOUBLE, &size, &itemCount, items) == ERROR_SUCCESS) {
                gpuSamples_.clear();
                bool anyValid = false;
                for (DWORD i = 0; i < itemCount; ++i) {
                    if (!HasCounterData(items[i].FmtValue.CStatus)) continue;
                    anyValid = true;
                    const double value = items[i].FmtValue.doubleValue;
                    if (!(value > 0.0) || !items[i].szName) continue;
                    GpuEngineInstance inst{};
                    if (!ParseGpuEngineInstanceName(items[i].szName, inst)) continue;
                    gpuSamples_.push_back({inst.luid, inst.phys, inst.eng, value});
                }
                if (anyValid) {
                    out.gpuPercent = ComputeGpuUtilizationPercent(gpuSamples_, gpuInventory_.hardwareLuids,
                                                                  gpuInventory_.preferredLuid);
                }
            }
        }
    }
}

void SystemSensorsMonitor::ClosePdh() {
    if (pdhQuery_) PdhCloseQuery(pdhQuery_);
    pdhQuery_ = nullptr;
    diskIdleCounter_ = nullptr;
    gpuCounter_ = nullptr;
    pdhInitialized_ = false;
    gpuCounterBuf_.clear();
    gpuCounterBuf_.shrink_to_fit();
    gpuSamples_.clear();
    gpuSamples_.shrink_to_fit();
}

void SystemSensorsMonitor::EnsureGpuInventory() {
    const uint64_t now = GetTickCount64();
    if (gpuInventory_.refreshedMs != 0 && now - gpuInventory_.refreshedMs < kGpuInventoryTtlMs) return;

    GpuInventory inv{};
    inv.refreshedMs = now;
    uint64_t bestDedicated = 0;
    std::vector<uint32_t> vendorIds;
    VisitGraphicsAdapters([&](const D3DKMT_ADAPTERINFO& adapter) {
        D3DKMT_ADAPTERTYPE type{};
        if (!ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERTYPE, type) || !IsHardwareRenderAdapter(type)) return;
        const uint64_t luid = LuidKey(adapter.AdapterLuid);
        if (std::find(inv.hardwareLuids.begin(), inv.hardwareLuids.end(), luid) != inv.hardwareLuids.end()) return;
        inv.hardwareLuids.push_back(luid);
        if (type.HybridDiscrete) inv.hybridDiscrete.push_back({luid, 0});

        D3DKMT_QUERY_DEVICE_IDS ids{};  // PhysicalAdapterIndex 0
        if (ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_PHYSICALADAPTERDEVICEIDS, ids)) {
            vendorIds.push_back(ids.DeviceIds.VendorID);
        }

        D3DKMT_SEGMENTSIZEINFO size{};
        if (ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_GETSEGMENTSIZE, size) &&
            size.DedicatedVideoMemorySize > bestDedicated) {
            bestDedicated = size.DedicatedVideoMemorySize;
            inv.preferredLuid = luid;
        }
    });
    if (!inv.hybridDiscrete.empty()) ResolveHybridDevNodes(inv.hybridDiscrete);
    inv.vendors = DetectGpuVendors(vendorIds);
    gpuInventory_ = std::move(inv);
}

bool SystemSensorsMonitor::IsHybridGpuAwake(uint64_t luid) const {
    const auto& nodes = gpuInventory_.hybridDiscrete;
    const auto it = std::find_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.luid == luid; });
    if (it == nodes.end()) return true;   // not a switchable laptop dGPU: always safe to query
    if (it->devInst == 0) return false;   // power state unknown: do not risk waking it from D3cold

    CM_POWER_DATA power{};
    power.PD_Size = sizeof(power);
    ULONG size = sizeof(power);
    ULONG regType = 0;
    if (CM_Get_DevNode_Registry_PropertyW(it->devInst, CM_DRP_DEVICE_POWER_DATA, &regType, &power, &size, 0) != CR_SUCCESS) {
        return false;
    }
    return power.PD_MostRecentPowerState == PowerDeviceD0;
}

bool SystemSensorsMonitor::AnyHybridGpuAsleep() const {
    for (const auto& n : gpuInventory_.hybridDiscrete) {
        if (!IsHybridGpuAwake(n.luid)) return true;
    }
    return false;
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

void SystemSensorsMonitor::ReleaseGpuDriverLibraries() {
    if (nvmlModule_) {
        if (auto fnShutdown = reinterpret_cast<FnNvmlShutdown>(GetProcAddress(nvmlModule_, "nvmlShutdown"))) fnShutdown();
        FreeLibrary(nvmlModule_);
        nvmlModule_ = nullptr;
    }
    nvmlChecked_ = false;
    vendorTemp_.Release();
}

double SystemSensorsMonitor::HybridGpuBusyPercent(uint64_t nowMs) {
    // dxgkrnl's own scheduling statistics (what Task Manager reads): no request reaches the driver.
    uint64_t total = 0;
    bool any = false;
    for (const auto& n : gpuInventory_.hybridDiscrete) {
        if (!IsHybridGpuAwake(n.luid)) continue;
        LUID luid{};
        luid.LowPart = static_cast<DWORD>(n.luid & 0xFFFFFFFFu);
        luid.HighPart = static_cast<LONG>(n.luid >> 32);
        D3DKMT_QUERYSTATISTICS query{};
        query.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        query.AdapterLuid = luid;
        if (D3DKMTQueryStatistics(&query) != 0) continue;
        const ULONG nodes = std::min<ULONG>(query.QueryResult.AdapterInformation.NodeCount, 64);
        for (ULONG i = 0; i < nodes; ++i) {
            query = {};
            query.Type = D3DKMT_QUERYSTATISTICS_NODE;
            query.AdapterLuid = luid;
            query.QueryNode.NodeId = i;
            if (D3DKMTQueryStatistics(&query) != 0) continue;
            total += static_cast<uint64_t>(query.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart);
            any = true;
        }
    }
    double busy = -1.0;
    if (any && hybridBusyPrevMs_ != 0 && nowMs > hybridBusyPrevMs_ && total >= hybridBusyPrev100ns_) {
        busy = static_cast<double>(total - hybridBusyPrev100ns_) / (static_cast<double>(nowMs - hybridBusyPrevMs_) * 10000.0) * 100.0;
    }
    hybridBusyPrev100ns_ = total;
    hybridBusyPrevMs_ = any ? nowMs : 0;
    return busy;
}

int SystemSensorsMonitor::SampleGpuTemp() {
    EnsureGpuInventory();

    const uint64_t nowMs = GetTickCount64();
    const bool hasHybrid = !gpuInventory_.hybridDiscrete.empty();
    bool askHybrid = true;
    if (hasHybrid) {
        if (AnyHybridGpuAsleep()) {
            hybridTempPolicy_.Reset();
            hybridTempC_ = -1;
            hybridBusyPrevMs_ = 0;
        } else {
            askHybrid = hybridTempPolicy_.ShouldQuery(nowMs, HybridGpuBusyPercent(nowMs));
            if (askHybrid || !hybridTempPolicy_.KeepLast(nowMs)) hybridTempC_ = -1;
        }
    }

    // D3cold Guard: a sleeping laptop dGPU is never queried (a driver query would wake it up,
    // costing ~8 W and stutters); its temperature is simply unknown while it sleeps.
    int bestTemp = -1;
    VisitGraphicsAdapters([&](const D3DKMT_ADAPTERINFO& adapter) {
        const uint64_t luid = LuidKey(adapter.AdapterLuid);
        const auto& hw = gpuInventory_.hardwareLuids;
        if (std::find(hw.begin(), hw.end(), luid) == hw.end() || !IsHybridGpuAwake(luid)) return;
        const auto& hybrids = gpuInventory_.hybridDiscrete;
        const bool hybrid = std::any_of(hybrids.begin(), hybrids.end(), [&](const auto& n) { return n.luid == luid; });
        if (hybrid && !askHybrid) return;
        D3DKMT_ADAPTER_PERFDATA perf{};
        if (ReadAdapterInfo(adapter.hAdapter, KMTQAITYPE_ADAPTERPERFDATA, perf) && perf.Temperature > 0) {
            const int tempC = static_cast<int>((perf.Temperature + 5) / 10);  // deci-Celsius
            if (!IsPlausibleGpuTempC(tempC)) return;
            bestTemp = std::max(bestTemp, tempC);
            if (hybrid) hybridTempC_ = std::max(hybridTempC_, tempC);
        }
    });
    if (hasHybrid && !askHybrid) {
        if (!hybridTempPolicy_.KeepLast(nowMs)) ReleaseGpuDriverLibraries();  // an open NVML session keeps the card up
        // Between two requests the last value stays; an idle card shows none and is left alone.
        return std::max(bestTemp, hybridTempC_);
    }
    if (bestTemp > 0) {
        d3dkmtTempMisses_ = 0;
        return bestTemp;
    }

    if (AnyHybridGpuAsleep()) {
        // NVML / ADLX / Level Zero talk to the driver and would power the dGPU up; drop them until it is awake.
        ReleaseGpuDriverLibraries();
        return -1;
    }

    // Require 3 consecutive D3DKMT misses before loading vendor driver DLLs (ADLX / Level Zero / NVML
    // add 10-18 MB of working set and should never be loaded because of a single cold-start 0 C reading).
    constexpr int kD3dkmtMissesBeforeFallback = 3;
    if (++d3dkmtTempMisses_ < kD3dkmtMissesBeforeFallback) {
        return -1;
    }

    if (!nvmlChecked_ && nvmlLoads_ < 3) {
        nvmlChecked_ = true;
        ++nvmlLoads_;
        nvmlModule_ = LoadSystemDll(L"nvml.dll");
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
                    if (IsPlausibleGpuTempC(static_cast<int>(temp))) {
                        if (hasHybrid) hybridTempC_ = static_cast<int>(temp);
                        return static_cast<int>(temp);
                    }
                }
            }
        }
    }

    // Last resort: AMD ADLX / Intel Level Zero, only for a vendor whose adapter is present.
    const int vendorTemp = vendorTemp_.Read(gpuInventory_.vendors.amd, gpuInventory_.vendors.intel, GetTickCount64());
    if (!IsPlausibleGpuTempC(vendorTemp)) return -1;
    if (hasHybrid) hybridTempC_ = vendorTemp;
    return vendorTemp;
}

int SystemSensorsMonitor::ProbeVendorGpuTemp(std::wstring& source) {
    EnsureGpuInventory();
    source.clear();
    if (AnyHybridGpuAsleep()) return -1;
    const int t = vendorTemp_.Read(gpuInventory_.vendors.amd, gpuInventory_.vendors.intel, GetTickCount64());
    source = vendorTemp_.LastSource();
    return IsPlausibleGpuTempC(t) ? t : -1;
}

CpuTempProbeDiagnostics SystemSensorsMonitor::ProbeCpuTemp(bool enableExternal, bool enableAcpi) {
    return cpuTemp_.ProbeOnce(enableExternal, enableAcpi, last_.cpuPercent);
}

void SystemSensorsMonitor::SampleTopProcesses(SystemSensorsSnapshot& out) {
    out.topCpu.clear();
    out.topRam.clear();

    const auto query = ResolveNtQuerySystemInformation();
    if (!query) return;

    // One system call for every process instead of a Toolhelp snapshot plus OpenProcess per PID.
    if (procBuffer_.size() < kInitialProcBufferBytes) procBuffer_.resize(kInitialProcBufferBytes);
    LONG status = kStatusInfoLengthMismatch;
    for (int attempt = 0; attempt < 4 && status == kStatusInfoLengthMismatch; ++attempt) {
        ULONG needed = 0;
        status = query(kSystemProcessInformation, procBuffer_.data(), static_cast<ULONG>(procBuffer_.size()), &needed);
        if (status == kStatusInfoLengthMismatch) {
            procBuffer_.resize(std::max<size_t>(static_cast<size_t>(needed) + 64 * 1024, procBuffer_.size() * 3 / 2));
        }
    }
    if (status < 0) return;

    procSamples_.clear();
    size_t offset = 0;
    while (offset + sizeof(NativeProcessInformation) <= procBuffer_.size()) {
        const auto* e = reinterpret_cast<const NativeProcessInformation*>(procBuffer_.data() + offset);
        ProcessSample s{};
        s.pid = static_cast<uint32_t>(reinterpret_cast<ULONG_PTR>(e->UniqueProcessId));
        s.createTime = static_cast<uint64_t>(e->CreateTime.QuadPart);
        s.cycleTime = e->CycleTime;
        s.privateWorkingSet = static_cast<uint64_t>(e->WorkingSetPrivateSize.QuadPart);
        if (e->ImageName.Buffer && e->ImageName.Length > 0) {
            s.imageName = std::wstring_view(e->ImageName.Buffer, e->ImageName.Length / sizeof(wchar_t));
        }
        procSamples_.push_back(s);
        if (e->NextEntryOffset == 0) break;
        offset += e->NextEntryOffset;
    }

    const TopProcessesResult ranked = RankTopProcesses(procSamples_, prevProcCycles_, GetCurrentProcessId());
    if (!ranked.hasCpuBaseline) out.warmingUp = true;
    // Names are copied only for the few winners.
    for (const auto& r : ranked.topCpu) {
        out.topCpu.push_back({std::wstring(r.name), static_cast<int>(std::lround(r.cpuPercent)),
                              static_cast<double>(r.privateWorkingSet) / kMiB});
    }
    for (const auto& r : ranked.topRam) {
        const double mb = static_cast<double>(r.privateWorkingSet) / kMiB;
        if (mb >= 1.0) out.topRam.push_back({std::wstring(r.name), 0, mb});
    }
}

void SystemSensorsMonitor::ReleaseTopProcesses() {
    procBuffer_.clear();
    procBuffer_.shrink_to_fit();
    procSamples_.clear();
    procSamples_.shrink_to_fit();
    prevProcCycles_.clear();
    prevProcCycles_.shrink_to_fit();
}

SystemSensorsSnapshot SystemSensorsMonitor::Sample(const SensorSampleMask& mask, uint64_t vramIntervalMs) {
    if (!initialized_) Initialize();
    SystemSensorsSnapshot snap = last_;
    snap.warmingUp = false;

    if (mask.cpu) {
        snap.cpuPercent = SampleCpu();
    } else {
        if (cpuPdhInitialized_) CloseCpuPdh();
        if (!mask.cpuTemp) hasPrevCpu_ = false;
        snap.cpuPercent = -1;
    }

    if (mask.cpuTemp && (mask.cpuTempExternal || mask.cpuTempAcpi)) {
        const int cpuForAcpi = snap.cpuPercent >= 0 ? snap.cpuPercent : (mask.cpuTempAcpi ? SampleCpuFallback() : -1);
        const CpuTempReading cpuT = cpuTemp_.Sample(mask.cpuTempExternal, mask.cpuTempAcpi, cpuForAcpi);
        snap.cpuTempC = cpuT.tempC;
        snap.cpuTempSource = cpuT.source;
        snap.cpuTempIsAcpi = cpuT.isAcpiPlatform;
    } else {
        cpuTemp_.ReleaseHandles();
        snap.cpuTempC = -1;
        snap.cpuTempSource = CpuTempSource::None;
        snap.cpuTempIsAcpi = false;
    }

    if (mask.ram) {
        SampleRam(snap);
    }

    if (mask.network) {
        SampleNetwork(snap);
    } else if (hasPrevNet_) {
        hasPrevNet_ = false;
        prevNet_.clear();
        prevNet_.shrink_to_fit();
        netRows_.clear();
        netRows_.shrink_to_fit();
    }

    bool diskFallback = false;
    if (mask.disk) {
        SampleDisk(snap, diskFallback);
    } else {
        if (disksOpened_) CloseDisks();
        snap.diskPercent = -1;
    }
    SamplePdh(snap, mask.gpu, mask.disk && diskFallback);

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
    } else if (!prevProcCycles_.empty() || !procBuffer_.empty()) {
        ReleaseTopProcesses();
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
    mask.cpuTemp = true;
    mask.cpuTempExternal = true;
    mask.cpuTempAcpi = true;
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
