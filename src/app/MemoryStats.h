#pragma once

namespace tamado {

struct ProcessMemorySnapshot {
    double workingSetMb = 0.0;
    double privateBytesMb = 0.0;
    double peakWorkingSetMb = 0.0;
    // Pages only this process uses: the "Memory" column of Task Manager and the number the budget means.
    // -1 when Windows does not report it (before Windows 11 22H2).
    double privateWorkingSetMb = -1.0;
};

ProcessMemorySnapshot QueryProcessMemory();

} // namespace tamado
