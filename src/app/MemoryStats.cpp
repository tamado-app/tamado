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
    PROCESS_MEMORY_COUNTERS_EX2 ex2{};
    ex2.cb = sizeof(ex2);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&ex2), sizeof(ex2))) {
        snap.privateWorkingSetMb = static_cast<double>(ex2.PrivateWorkingSetSize) / (1024.0 * 1024.0);
    }
    return snap;
}

} // namespace tamado
