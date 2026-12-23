#pragma once

// Pure, Win32-free math for system sensors (unit-tested in tests/V11Stage1Tests.cpp).
// The Win32 glue that feeds these functions lives in SystemSensors.cpp.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace tamado {

// ---------------------------------------------------------------------------
// GPU utilization (Task Manager formula)
// ---------------------------------------------------------------------------

// Packs a WDDM LUID into one 64-bit key. HighPart is a signed LONG in the SDK:
// cast it to uint32_t first so negative values never sign-extend into the low half.
constexpr uint64_t PackLuid(uint32_t lowPart, int32_t highPart) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(highPart)) << 32) | lowPart;
}

// One instance of the "\GPU Engine(*)\Utilization Percentage" counter, e.g.
// "pid_1234_luid_0x00000000_0x0000D1F2_phys_0_eng_3_engtype_3D".
struct GpuEngineInstance {
    uint32_t pid = 0;
    uint64_t luid = 0;
    uint32_t phys = 0;
    uint32_t eng = 0;
    std::wstring_view engType;  // points into the parsed name, no allocation
};

// Zero-allocation parser; hex digits are accepted in any case. Returns false on any mismatch.
bool ParseGpuEngineInstanceName(std::wstring_view name, GpuEngineInstance& out);

struct GpuEngineSample {
    uint64_t luid = 0;
    uint32_t phys = 0;
    uint32_t eng = 0;
    double utilization = 0.0;  // percent of one engine, as reported for one process
};

// Task Manager aggregation: sum the per-process values inside one engine (luid, phys, eng),
// then take the busiest engine of an adapter. Never sums different engines or adapters.
//  - hardwareLuids: adapters that may be reported (software / indirect adapters already removed);
//    when empty, every adapter seen in samples is allowed.
//  - preferredLuid: when non-zero and allowed, the result is that adapter's value (0 when it has
//    no instances, i.e. idle); otherwise the busiest allowed adapter.
// Returns a percentage clamped to 0..100; an empty sample list is treated as an idle 0%.
int ComputeGpuUtilizationPercent(std::span<const GpuEngineSample> samples,
                                 std::span<const uint64_t> hardwareLuids,
                                 uint64_t preferredLuid);

// Plausible GPU sensor temperature in degrees Celsius (drops 0 and garbage values).
constexpr bool IsPlausibleGpuTempC(int tempC) {
    return tempC >= 1 && tempC <= 119;
}

// ---------------------------------------------------------------------------
// Fallback GPU temperature from the vendor libraries (AMD ADLX / Intel Level Zero)
// ---------------------------------------------------------------------------

constexpr uint32_t kPciVendorAmd = 0x1002;
constexpr uint32_t kPciVendorIntel = 0x8086;

// Which vendor library may be loaded: only for a hardware adapter of that vendor actually present
// (a stale driver DLL left by an old card is never touched).
struct GpuVendorPresence {
    bool amd = false;
    bool intel = false;
};
GpuVendorPresence DetectGpuVendors(std::span<const uint32_t> pciVendorIds);

// ADLXInitialize gets the interface version Tamado was written against, but never more than the
// driver's own ADLX (an older driver would reject a newer request). 0 = driver version unknown.
constexpr uint64_t ChooseAdlxRequestVersion(uint64_t driverFullVersion, uint64_t headerFullVersion) {
    if (driverFullVersion == 0) return headerFullVersion;
    return driverFullVersion < headerFullVersion ? driverFullVersion : headerFullVersion;
}

// Rounds a vendor reading (double, degrees Celsius) to whole degrees; -1 when implausible.
int VendorTempToCelsius(double tempC);

// ---------------------------------------------------------------------------
// Disk active time (IOCTL_DISK_PERFORMANCE)
// ---------------------------------------------------------------------------

// IdleTime and QueryTime from DISK_PERFORMANCE are in 100 ns units.
// Returns clamp(100 - dIdle / dQuery * 100, 0, 100), or -1 when the interval is unusable.
// Guard: a disk with no completed I/O in the interval and an empty queue is idle (0%) even if
// the driver did not advance IdleTime during a long idle stretch.
int ComputeDiskActivePercent(uint64_t prevIdle100ns, uint64_t curIdle100ns,
                             uint64_t prevQuery100ns, uint64_t curQuery100ns,
                             uint64_t ioCountDelta, uint32_t queueDepth);

// ---------------------------------------------------------------------------
// Network throughput (Underlay-First interface filter)
// ---------------------------------------------------------------------------

// IANA ifType values used by the filter (ipifcons.h).
inline constexpr uint32_t kIfTypeSoftwareLoopback = 24;
inline constexpr uint32_t kIfTypePropVirtual = 53;
inline constexpr uint32_t kIfTypeTunnel = 131;

struct NetInterfaceSample {
    uint64_t luid = 0;
    uint32_t type = 0;
    bool operUp = false;
    bool hardware = false;   // InterfaceAndOperStatusFlags.HardwareInterface
    bool filter = false;     // InterfaceAndOperStatusFlags.FilterInterface
    bool endPoint = false;   // InterfaceAndOperStatusFlags.EndPointInterface
    bool connected = false;  // MediaConnectStateConnected or TransmitLinkSpeed > 0
    uint64_t inOctets = 0;
    uint64_t outOctets = 0;
};

// Underlay-First: count only physical links when there are any (VPN tunnels such as
// Wintun / WireGuard / OpenVPN / sing-box ride on top of them and would double the traffic);
// otherwise (virtual machines) fall back to active non-virtual, then virtual interfaces.
// Returns indices into rows.
std::vector<size_t> SelectUnderlayInterfaces(std::span<const NetInterfaceSample> rows);

struct NetCounterState {
    uint64_t luid = 0;
    uint64_t inOctets = 0;
    uint64_t outOctets = 0;
};

struct NetDelta {
    uint64_t rxBytes = 0;
    uint64_t txBytes = 0;
};

// Sums per-interface byte deltas keyed by the stable InterfaceLuid. A counter that went
// backwards (reset / reconnect) or an interface without a previous value contributes 0.
// prev is replaced with the selected interfaces' current counters.
NetDelta AccumulateNetworkDelta(std::span<const NetInterfaceSample> rows,
                                std::span<const size_t> selected,
                                std::vector<NetCounterState>& prev);

// ---------------------------------------------------------------------------
// Top processes (NtQuerySystemInformation(SystemProcessInformation))
// ---------------------------------------------------------------------------

struct ProcessSample {
    uint32_t pid = 0;
    uint64_t createTime = 0;        // distinguishes a reused PID
    uint64_t cycleTime = 0;         // CycleTime; PID 0 carries the idle cycles of all CPUs
    uint64_t privateWorkingSet = 0; // WorkingSetPrivateSize, the Task Manager "Memory" column
    std::wstring_view imageName;    // points into the caller's buffer
};

struct ProcessCycleState {
    uint32_t pid = 0;
    uint64_t createTime = 0;
    uint64_t cycleTime = 0;
};

struct RankedProcess {
    std::wstring_view name;  // image name without ".exe", still pointing into the caller's buffer
    double cpuPercent = 0.0; // share of all CPU cycles of the PC, 0..100
    uint64_t privateWorkingSet = 0;
};

struct TopProcessesResult {
    std::vector<RankedProcess> topCpu;  // empty until a previous tick exists
    std::vector<RankedProcess> topRam;
    bool hasCpuBaseline = false;
};

// Ranks processes grouped by image name (case-insensitive, like several chrome.exe).
// samples must contain every process, PID 0 included, so idle cycles join the denominator.
// The kernel pseudo-processes (Idle, System, Registry, Memory Compression, Secure System) are
// never ranked; selfPid is left out of the CPU list so the monitor never reports itself.
// prev is replaced with this tick's cycle counters (sorted by pid).
TopProcessesResult RankTopProcesses(std::span<const ProcessSample> samples,
                                    std::vector<ProcessCycleState>& prev,
                                    uint32_t selfPid,
                                    size_t topN = 3);

// When to ask the driver of a switchable laptop dGPU for its temperature. Every such request may restart the
// driver's idle timer and keep the card out of D3cold, so an awake card is asked at most every 12 s, and not
// at all once it has done nothing for 45 s. "Busy" comes from the Windows scheduler, not from the driver.
class HybridGpuTempPolicy {
public:
    static constexpr uint64_t kQueryIntervalMs = 12000;
    static constexpr uint64_t kIdleStopMs = 45000;
    static constexpr double kBusyPercent = 1.0;

    // `busyPercent` < 0: unknown (counted as busy, the interval still applies).
    bool ShouldQuery(uint64_t nowMs, double busyPercent);
    // True while the last reading may still be shown.
    bool KeepLast(uint64_t nowMs) const { return lastBusyMs_ != 0 && nowMs - lastBusyMs_ < kIdleStopMs; }
    void Reset() { *this = {}; }  // the card fell asleep or the PC was paused

private:
    uint64_t lastQueryMs_ = 0;
    uint64_t lastBusyMs_ = 0;
};

} // namespace tamado
