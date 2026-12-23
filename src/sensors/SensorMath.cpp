#include "sensors/SensorMath.h"

#include <algorithm>
#include <cmath>

namespace tamado {

namespace {

bool ConsumeLiteral(std::wstring_view& s, std::wstring_view lit) {
    if (s.size() < lit.size() || s.substr(0, lit.size()) != lit) return false;
    s.remove_prefix(lit.size());
    return true;
}

bool ConsumeDecimal(std::wstring_view& s, uint32_t& out) {
    uint64_t value = 0;
    size_t n = 0;
    while (n < s.size() && s[n] >= L'0' && s[n] <= L'9') {
        value = value * 10 + static_cast<uint64_t>(s[n] - L'0');
        if (value > 0xFFFFFFFFull) return false;
        ++n;
    }
    if (n == 0) return false;
    out = static_cast<uint32_t>(value);
    s.remove_prefix(n);
    return true;
}

int HexDigit(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
    if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
    return -1;
}

bool ConsumeHex32(std::wstring_view& s, uint32_t& out) {
    if (!(ConsumeLiteral(s, L"0x") || ConsumeLiteral(s, L"0X"))) return false;
    uint64_t value = 0;
    size_t n = 0;
    while (n < s.size()) {
        const int d = HexDigit(s[n]);
        if (d < 0) break;
        value = (value << 4) | static_cast<uint64_t>(d);
        if (value > 0xFFFFFFFFull) return false;
        ++n;
    }
    if (n == 0) return false;
    out = static_cast<uint32_t>(value);
    s.remove_prefix(n);
    return true;
}

} // namespace

bool ParseGpuEngineInstanceName(std::wstring_view name, GpuEngineInstance& out) {
    std::wstring_view s = name;
    GpuEngineInstance r{};
    uint32_t hi = 0;
    uint32_t lo = 0;
    if (!ConsumeLiteral(s, L"pid_") || !ConsumeDecimal(s, r.pid)) return false;
    if (!ConsumeLiteral(s, L"_luid_") || !ConsumeHex32(s, hi)) return false;
    if (!ConsumeLiteral(s, L"_") || !ConsumeHex32(s, lo)) return false;
    if (!ConsumeLiteral(s, L"_phys_") || !ConsumeDecimal(s, r.phys)) return false;
    if (!ConsumeLiteral(s, L"_eng_") || !ConsumeDecimal(s, r.eng)) return false;
    if (!ConsumeLiteral(s, L"_engtype_")) return false;
    r.engType = s;
    r.luid = (static_cast<uint64_t>(hi) << 32) | lo;
    out = r;
    return true;
}

GpuVendorPresence DetectGpuVendors(std::span<const uint32_t> pciVendorIds) {
    GpuVendorPresence p;
    for (const uint32_t id : pciVendorIds) {
        if (id == kPciVendorAmd) p.amd = true;
        if (id == kPciVendorIntel) p.intel = true;
    }
    return p;
}

int VendorTempToCelsius(double tempC) {
    if (!std::isfinite(tempC)) return -1;
    const double rounded = std::floor(tempC + 0.5);
    if (rounded < 1.0 || rounded > 119.0) return -1;
    return static_cast<int>(rounded);
}

int ComputeGpuUtilizationPercent(std::span<const GpuEngineSample> samples,
                                 std::span<const uint64_t> hardwareLuids,
                                 uint64_t preferredLuid) {
    const auto allowed = [&](uint64_t luid) {
        return hardwareLuids.empty() ||
               std::find(hardwareLuids.begin(), hardwareLuids.end(), luid) != hardwareLuids.end();
    };

    // Small fixed working set: a PC has a handful of adapters with ~10-40 engines each.
    struct EngineSum {
        uint64_t luid;
        uint32_t phys;
        uint32_t eng;
        double sum;
    };
    std::vector<EngineSum> engines;
    engines.reserve(64);
    for (const auto& s : samples) {
        if (!allowed(s.luid) || !(s.utilization > 0.0)) continue;
        auto it = std::find_if(engines.begin(), engines.end(), [&](const EngineSum& e) {
            return e.luid == s.luid && e.phys == s.phys && e.eng == s.eng;
        });
        if (it == engines.end()) {
            engines.push_back({s.luid, s.phys, s.eng, s.utilization});
        } else {
            it->sum += s.utilization;
        }
    }

    const bool usePreferred = preferredLuid != 0 && allowed(preferredLuid);
    double best = 0.0;
    for (const auto& e : engines) {
        if (usePreferred && e.luid != preferredLuid) continue;
        best = std::max(best, e.sum);
    }
    return std::clamp(static_cast<int>(std::lround(best)), 0, 100);
}

int ComputeDiskActivePercent(uint64_t prevIdle100ns, uint64_t curIdle100ns,
                             uint64_t prevQuery100ns, uint64_t curQuery100ns,
                             uint64_t ioCountDelta, uint32_t queueDepth) {
    if (curQuery100ns <= prevQuery100ns || curIdle100ns < prevIdle100ns) return -1;
    if (ioCountDelta == 0 && queueDepth == 0) return 0;
    const double dQuery = static_cast<double>(curQuery100ns - prevQuery100ns);
    const double dIdle = static_cast<double>(curIdle100ns - prevIdle100ns);
    const double active = 100.0 - (dIdle / dQuery) * 100.0;
    return std::clamp(static_cast<int>(std::lround(active)), 0, 100);
}

std::vector<size_t> SelectUnderlayInterfaces(std::span<const NetInterfaceSample> rows) {
    const auto baseOk = [](const NetInterfaceSample& r) {
        return r.operUp && !r.filter && !r.endPoint &&
               r.type != kIfTypeSoftwareLoopback && r.type != kIfTypeTunnel;
    };

    std::vector<size_t> picked;
    // Echelon 1: real physical links (Ethernet / Wi-Fi / mobile, Hyper-V External Switch NIC).
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (baseOk(r) && r.hardware && r.type != kIfTypePropVirtual && r.connected) picked.push_back(i);
    }
    if (!picked.empty()) return picked;

    // Echelon 2 (virtual machines, exotic drivers): active non-virtual, then virtual adapters.
    for (size_t i = 0; i < rows.size(); ++i) {
        if (baseOk(rows[i]) && rows[i].type != kIfTypePropVirtual) picked.push_back(i);
    }
    if (!picked.empty()) return picked;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (baseOk(rows[i]) && rows[i].type == kIfTypePropVirtual) picked.push_back(i);
    }
    return picked;
}

NetDelta AccumulateNetworkDelta(std::span<const NetInterfaceSample> rows,
                                std::span<const size_t> selected,
                                std::vector<NetCounterState>& prev) {
    NetDelta delta{};
    std::vector<NetCounterState> next;
    next.reserve(selected.size());
    for (const size_t idx : selected) {
        if (idx >= rows.size()) continue;
        const auto& r = rows[idx];
        const auto it = std::find_if(prev.begin(), prev.end(), [&](const NetCounterState& p) { return p.luid == r.luid; });
        if (it != prev.end()) {
            if (r.inOctets >= it->inOctets) delta.rxBytes += r.inOctets - it->inOctets;
            if (r.outOctets >= it->outOctets) delta.txBytes += r.outOctets - it->outOctets;
        }
        next.push_back({r.luid, r.inOctets, r.outOctets});
    }
    prev = std::move(next);
    return delta;
}

namespace {

wchar_t FoldAscii(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

bool EqualsNoCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (FoldAscii(a[i]) != FoldAscii(b[i])) return false;
    }
    return true;
}

std::wstring_view StripExe(std::wstring_view name) {
    if (name.size() > 4 && EqualsNoCase(name.substr(name.size() - 4), L".exe")) {
        name.remove_suffix(4);
    }
    return name;
}

uint64_t HashNoCase(std::wstring_view s) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (const wchar_t c : s) {
        h ^= static_cast<uint64_t>(FoldAscii(c));
        h *= 1099511628211ull;
    }
    return h;
}

bool IsKernelPseudoProcess(uint32_t pid, std::wstring_view name) {
    if (pid <= 4) return true;  // System Idle Process (0) and System (4)
    return EqualsNoCase(name, L"Registry") || EqualsNoCase(name, L"Memory Compression") ||
           EqualsNoCase(name, L"Secure System");
}

} // namespace

TopProcessesResult RankTopProcesses(std::span<const ProcessSample> samples,
                                    std::vector<ProcessCycleState>& prev,
                                    uint32_t selfPid,
                                    size_t topN) {
    TopProcessesResult result;
    result.hasCpuBaseline = !prev.empty();

    const auto prevCycles = [&](const ProcessSample& s, uint64_t& out) {
        const auto it = std::lower_bound(prev.begin(), prev.end(), s.pid,
                                         [](const ProcessCycleState& p, uint32_t pid) { return p.pid < pid; });
        if (it == prev.end() || it->pid != s.pid || it->createTime != s.createTime || s.cycleTime < it->cycleTime) {
            return false;
        }
        out = it->cycleTime;
        return true;
    };

    struct Group {
        uint64_t hash;
        std::wstring_view name;
        uint64_t cpuCycles;   // excludes selfPid
        uint64_t privateBytes;
        bool cpuEligible;
    };
    std::vector<Group> groups;
    groups.reserve(samples.size());

    uint64_t totalCycles = 0;
    for (const auto& s : samples) {
        uint64_t before = 0;
        const uint64_t delta = prevCycles(s, before) ? (s.cycleTime - before) : 0;
        totalCycles += delta;
        const std::wstring_view name = StripExe(s.imageName);
        if (name.empty() || IsKernelPseudoProcess(s.pid, name)) continue;
        const bool self = s.pid == selfPid;
        groups.push_back({HashNoCase(name), name, self ? 0 : delta, s.privateWorkingSet, !self});
    }

    // Stable: a merged group keeps the spelling of the first process the kernel listed.
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.hash < b.hash; });
    size_t w = 0;
    for (size_t r = 0; r < groups.size(); ++r) {
        if (w > 0 && groups[w - 1].hash == groups[r].hash) {
            groups[w - 1].cpuCycles += groups[r].cpuCycles;
            groups[w - 1].privateBytes += groups[r].privateBytes;
            groups[w - 1].cpuEligible = groups[w - 1].cpuEligible || groups[r].cpuEligible;
        } else {
            groups[w++] = groups[r];
        }
    }
    groups.resize(w);

    const size_t n = std::min(topN, groups.size());
    std::partial_sort(groups.begin(), groups.begin() + static_cast<std::ptrdiff_t>(n), groups.end(),
                      [](const Group& a, const Group& b) { return a.privateBytes > b.privateBytes; });
    for (size_t i = 0; i < n; ++i) {
        result.topRam.push_back({groups[i].name, 0.0, groups[i].privateBytes});
    }

    if (result.hasCpuBaseline && totalCycles > 0) {
        std::partial_sort(groups.begin(), groups.begin() + static_cast<std::ptrdiff_t>(n), groups.end(),
                          [](const Group& a, const Group& b) {
                              if (a.cpuEligible != b.cpuEligible) return a.cpuEligible;
                              if (a.cpuCycles != b.cpuCycles) return a.cpuCycles > b.cpuCycles;
                              return a.privateBytes > b.privateBytes;
                          });
        for (size_t i = 0; i < n; ++i) {
            if (!groups[i].cpuEligible || groups[i].cpuCycles == 0) break;
            const double pct = static_cast<double>(groups[i].cpuCycles) * 100.0 / static_cast<double>(totalCycles);
            result.topCpu.push_back({groups[i].name, std::clamp(pct, 0.0, 100.0), groups[i].privateBytes});
        }
    }

    prev.clear();
    prev.reserve(samples.size());
    for (const auto& s : samples) prev.push_back({s.pid, s.createTime, s.cycleTime});
    std::sort(prev.begin(), prev.end(), [](const ProcessCycleState& a, const ProcessCycleState& b) { return a.pid < b.pid; });
    return result;
}

bool HybridGpuTempPolicy::ShouldQuery(uint64_t nowMs, double busyPercent) {
    const bool first = lastBusyMs_ == 0;  // just woke up: something is using it
    if (first || busyPercent < 0.0 || busyPercent >= kBusyPercent) lastBusyMs_ = nowMs;
    if (nowMs - lastBusyMs_ >= kIdleStopMs) return false;
    if (lastQueryMs_ != 0 && nowMs - lastQueryMs_ < kQueryIntervalMs) return false;
    lastQueryMs_ = nowMs;
    return true;
}

} // namespace tamado
