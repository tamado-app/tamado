#pragma once

#include <string>
#include <windows.h>

namespace tamado {

struct PolicyConfigProbeResult {
    bool success = false;
    bool isElevated = false;
    int deviceCount = 0;
    std::wstring defaultDeviceName;
    HRESULT hrCoCreate = E_FAIL;
    HRESULT hrSetDefault = E_FAIL;
    bool verifiedSwitch = false;
    std::wstring message;
};

PolicyConfigProbeResult RunPolicyConfigProbe(bool switchAndRestore);

} // namespace tamado
