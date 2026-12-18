#include "app/MemoryStats.h"

#include <windows.h>
#include <psapi.h>

namespace tamado {

ProcessMemorySnapshot QueryProcessMemory() {
    ProcessMemorySnapshot snap;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
            sizeof(pmc))) {
        constexpr double kMiB = 1024.0 * 1024.0;
        snap.workingSetMb = static_cast<double>(pmc.WorkingSetSize) / kMiB;
        snap.privateBytesMb = static_cast<double>(pmc.PrivateUsage) / kMiB;
        snap.peakWorkingSetMb = static_cast<double>(pmc.PeakWorkingSetSize) / kMiB;
    }
    return snap;
}

} // namespace tamado
