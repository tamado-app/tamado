#include "sensors/CpuTempMonitor.h"

#include "app/AppInfo.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <vector>

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <pdhmsg.h>
#include <winhttp.h>

namespace tamado {

namespace {

constexpr size_t kMaxMahmBytes = 8 * 1024 * 1024;
constexpr size_t kMaxHwInfoBytes = 16 * 1024 * 1024;
constexpr size_t kMaxAida64Bytes = 4 * 1024 * 1024;
constexpr size_t kMaxLhmJsonBytes = 2 * 1024 * 1024;
constexpr uint16_t kLhmHttpPort = 8085;

bool HasCounterData(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

// Fast (~0.1 ms), non-blocking check whether any local process is listening on TCP port 8085
// on loopback or wildcard. Prevents WinHTTP from spending ~1-2 s on TCP RST retries when
// LibreHardwareMonitor is not running.
bool IsLocalTcpPortListening(uint16_t port) {
    const uint16_t netPort = htons(port);

    auto checkV4 = [&]() -> bool {
        ULONG size = 0;
        if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_BASIC_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER ||
            size == 0) {
            return false;
        }
        std::vector<BYTE> buf(size);
        if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_BASIC_LISTENER, 0) != NO_ERROR) {
            return false;
        }
        const auto* table = reinterpret_cast<const MIB_TCPTABLE*>(buf.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            if (static_cast<uint16_t>(row.dwLocalPort & 0xFFFFu) != netPort) continue;
            // 0.0.0.0 (INADDR_ANY) or 127.0.0.1 (loopback in network byte order = 0x0100007F).
            if (row.dwLocalAddr == 0 || row.dwLocalAddr == htonl(INADDR_LOOPBACK)) {
                return true;
            }
        }
        return false;
    };

    if (checkV4()) return true;

    ULONG size6 = 0;
    if (GetExtendedTcpTable(nullptr, &size6, FALSE, AF_INET6, TCP_TABLE_BASIC_LISTENER, 0) == ERROR_INSUFFICIENT_BUFFER &&
        size6 > 0) {
        std::vector<BYTE> buf(size6);
        if (GetExtendedTcpTable(buf.data(), &size6, FALSE, AF_INET6, TCP_TABLE_BASIC_LISTENER, 0) == NO_ERROR) {
            const auto* table = reinterpret_cast<const MIB_TCP6TABLE*>(buf.data());
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const auto& row = table->table[i];
                if (static_cast<uint16_t>(row.dwLocalPort & 0xFFFFu) != netPort) continue;
                const auto& addr = row.LocalAddr.u.Byte;
                const bool isAny = std::all_of(addr, addr + 16, [](UCHAR b) { return b == 0; });
                const bool isLoop = std::all_of(addr, addr + 15, [](UCHAR b) { return b == 0; }) && addr[15] == 1;
                if (isAny || isLoop) return true;
            }
        }
    }
    return false;
}

bool FetchLocalLhmJson(std::string& outBody, bool& outHttpResponded) {
    outBody.clear();
    outHttpResponded = false;

    const std::wstring ua = std::wstring(L"Tamado/") + kAppVersion;
    HINTERNET hSession = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 150, 200, 250, 400);

    HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", kLhmHttpPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/data.json", nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        outHttpResponded = true;
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(hRequest,
                                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX,
                                &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
            statusCode == 200) {
            outBody.reserve(32768);
            bool overflow = false;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
                if (outBody.size() + avail > kMaxLhmJsonBytes) {
                    overflow = true;
                    break;
                }
                const size_t prev = outBody.size();
                outBody.resize(prev + avail);
                DWORD read = 0;
                if (!WinHttpReadData(hRequest, outBody.data() + prev, avail, &read)) {
                    outBody.resize(prev);
                    overflow = true;
                    break;
                }
                outBody.resize(prev + read);
                if (read == 0) break;
            }
            ok = !overflow && !outBody.empty();
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

} // namespace

CpuTempMonitor::~CpuTempMonitor() {
    Shutdown();
}

void CpuTempMonitor::CloseAcpiPdh() {
    if (acpiPdhQuery_) PdhCloseQuery(acpiPdhQuery_);
    acpiPdhQuery_ = nullptr;
    acpiCounter_ = nullptr;
    acpiPdhInitialized_ = false;
    acpiHighPrecision_ = true;
    acpiPdhBuf_.clear();
    acpiPdhBuf_.shrink_to_fit();
    acpiZones_.clear();
    acpiZones_.shrink_to_fit();
}

void CpuTempMonitor::ReleaseHandles() {
    CloseAcpiPdh();
}

void CpuTempMonitor::Shutdown() {
    CloseAcpiPdh();
    acpiFilter_.Reset();
    activeExternal_ = CpuTempSource::None;
    lastExternalProbeMs_ = 0;
    lhmBackoffUntilMs_ = 0;
}

int CpuTempMonitor::ReadCoreTemp() {
    // Open -> Copy -> Close strictly: never keep the mapping handle open, otherwise the
    // Windows Object Manager keeps the section alive with stale numbers after Core Temp exits.
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"CoreTempMappingObjectEx");
    if (!hMap) {
        hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"CoreTempMappingObject");
    }
    if (!hMap) return -1;

    const void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(hMap);
        return -1;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    std::vector<std::byte> copy;
    if (VirtualQuery(view, &mbi, sizeof(mbi)) != 0 && mbi.RegionSize >= sizeof(CoreTempSharedDataV1)) {
        const size_t n = std::min<size_t>(mbi.RegionSize, sizeof(CoreTempSharedDataV2));
        copy.resize(n);
        std::memcpy(copy.data(), view, n);
    }

    UnmapViewOfFile(view);
    CloseHandle(hMap);
    return copy.empty() ? -1 : ParseCoreTempSharedMem(copy);
}

int CpuTempMonitor::ReadLibreHardwareMonitor(uint64_t nowMs) {
    if (lhmBackoffUntilMs_ != 0 && nowMs < lhmBackoffUntilMs_) return -1;
    if (!IsLocalTcpPortListening(kLhmHttpPort)) return -1;

    std::string body;
    bool responded = false;
    if (!FetchLocalLhmJson(body, responded)) {
        if (responded) {
            // Something else is listening on port 8085 (non-200 or oversized body): back off.
            lhmBackoffUntilMs_ = nowMs + kLhmNonLhmBackoffMs;
        }
        return -1;
    }

    const int tempC = ParseLibreHardwareMonitorJson(body);
    if (tempC <= 0) {
        lhmBackoffUntilMs_ = nowMs + kLhmNonLhmBackoffMs;
        return -1;
    }
    lhmBackoffUntilMs_ = 0;
    return tempC;
}

int CpuTempMonitor::ReadMsiAfterburner() {
    // Open -> Copy -> Close strictly so Windows removes the section when Afterburner exits.
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"MAHMSharedMemory");
    if (!hMap) {
        hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\MAHMSharedMemory");
    }
    if (!hMap) return -1;

    const void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(hMap);
        return -1;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    std::vector<std::byte> copy;
    if (VirtualQuery(view, &mbi, sizeof(mbi)) != 0 && mbi.RegionSize >= sizeof(MahmHeaderV1)) {
        const size_t copyLen = std::min<size_t>(mbi.RegionSize, kMaxMahmBytes);
        copy.resize(copyLen);
        std::memcpy(copy.data(), view, copyLen);
    }

    UnmapViewOfFile(view);
    CloseHandle(hMap);
    if (copy.empty()) return -1;

    const int64_t nowUnix = static_cast<int64_t>(std::time(nullptr));
    return ParseMsiAfterburnerSharedMem(copy, nowUnix);
}

int CpuTempMonitor::ReadHWiNFO() {
    // Strictly FILE_MAP_READ (0x04), never PAGE_READONLY (0x02 == FILE_MAP_WRITE).
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\HWiNFO_SENS_SM2");
    if (!hMap) return -1;

    const void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(hMap);
        return -1;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    std::vector<std::byte> copy;
    if (VirtualQuery(view, &mbi, sizeof(mbi)) != 0 && mbi.RegionSize >= sizeof(HwInfoHeaderV2)) {
        const size_t copyLen = std::min<size_t>(mbi.RegionSize, kMaxHwInfoBytes);
        HANDLE hMutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\HWiNFO_SM2_MUTEX");
        if (hMutex) {
            const DWORD waitRes = WaitForSingleObject(hMutex, 50);
            if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED) {
                copy.resize(copyLen);
                std::memcpy(copy.data(), view, copyLen);
                ReleaseMutex(hMutex);
            }
            CloseHandle(hMutex);
        }
        if (copy.empty()) {
            // Lock-free fallback when mutex access is denied: retry until lastUpdateUnix matches.
            for (int attempt = 0; attempt < 2; ++attempt) {
                HwInfoHeaderV2 before{};
                std::memcpy(&before, view, sizeof(before));
                if (before.signature != kHwInfoSignatureLe) break;
                copy.resize(copyLen);
                std::memcpy(copy.data(), view, copyLen);
                HwInfoHeaderV2 after{};
                std::memcpy(&after, view, sizeof(after));
                if (before.lastUpdateUnix == after.lastUpdateUnix) break;
                copy.clear();
            }
        }
    }

    UnmapViewOfFile(view);
    CloseHandle(hMap);
    if (copy.empty()) return -1;

    const int64_t nowUnix = static_cast<int64_t>(std::time(nullptr));
    return ParseHWiNFOSharedMem(copy, nowUnix);
}

int CpuTempMonitor::ReadAida64() {
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"AIDA64_SensorValues");
    if (!hMap) return -1;

    const void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(hMap);
        return -1;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    std::string xml;
    if (VirtualQuery(view, &mbi, sizeof(mbi)) != 0 && mbi.RegionSize > 0) {
        const size_t maxLen = std::min<size_t>(mbi.RegionSize, kMaxAida64Bytes);
        const char* chars = reinterpret_cast<const char*>(view);
        const size_t len = strnlen(chars, maxLen);
        xml.assign(chars, len);
    }

    UnmapViewOfFile(view);
    CloseHandle(hMap);
    return xml.empty() ? -1 : ParseAida64Xml(xml);
}

int CpuTempMonitor::ReadExternalSource(CpuTempSource src, uint64_t nowMs) {
    switch (src) {
    case CpuTempSource::CoreTemp:             return ReadCoreTemp();
    case CpuTempSource::LibreHardwareMonitor: return ReadLibreHardwareMonitor(nowMs);
    case CpuTempSource::MsiAfterburner:       return ReadMsiAfterburner();
    case CpuTempSource::HWiNFO:               return ReadHWiNFO();
    case CpuTempSource::Aida64:               return ReadAida64();
    default:                                  return -1;
    }
}

bool CpuTempMonitor::EnsureAcpiPdh() {
    if (acpiPdhInitialized_) return acpiPdhQuery_ != nullptr && acpiCounter_ != nullptr;
    acpiPdhInitialized_ = true;

    if (PdhOpenQueryW(nullptr, 0, &acpiPdhQuery_) != ERROR_SUCCESS) {
        acpiPdhQuery_ = nullptr;
        return false;
    }

    // Use PdhAddEnglishCounterW so non-English Windows 11 locales resolve Thermal Zone counters.
    if (PdhAddEnglishCounterW(acpiPdhQuery_,
                              L"\\Thermal Zone Information(*)\\High Precision Temperature",
                              0, &acpiCounter_) == ERROR_SUCCESS) {
        acpiHighPrecision_ = true;
        return true;
    }

    if (PdhAddEnglishCounterW(acpiPdhQuery_,
                              L"\\Thermal Zone Information(*)\\Temperature",
                              0, &acpiCounter_) == ERROR_SUCCESS) {
        acpiHighPrecision_ = false;
        return true;
    }

    PdhCloseQuery(acpiPdhQuery_);
    acpiPdhQuery_ = nullptr;
    acpiCounter_ = nullptr;
    return false;
}

bool CpuTempMonitor::ReadAcpiZones(std::vector<AcpiZoneSample>& out) {
    out.clear();
    if (!EnsureAcpiPdh()) return false;
    if (PdhCollectQueryData(acpiPdhQuery_) != ERROR_SUCCESS) return false;

    DWORD bufSize = 0;
    DWORD itemCount = 0;
    const PDH_STATUS st = PdhGetFormattedCounterArrayW(acpiCounter_, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufSize == 0) {
        // If High Precision Temperature returned 0 items, try falling back once to integer Temperature.
        if (acpiHighPrecision_ && st == ERROR_SUCCESS && itemCount == 0) {
            PdhRemoveCounter(acpiCounter_);
            acpiCounter_ = nullptr;
            if (PdhAddEnglishCounterW(acpiPdhQuery_,
                                      L"\\Thermal Zone Information(*)\\Temperature",
                                      0, &acpiCounter_) == ERROR_SUCCESS) {
                acpiHighPrecision_ = false;
                if (PdhCollectQueryData(acpiPdhQuery_) == ERROR_SUCCESS) {
                    bufSize = 0;
                    itemCount = 0;
                    if (PdhGetFormattedCounterArrayW(acpiCounter_, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr) !=
                            static_cast<PDH_STATUS>(PDH_MORE_DATA) ||
                        bufSize == 0) {
                        return false;
                    }
                } else {
                    return false;
                }
            } else {
                return false;
            }
        } else {
            return false;
        }
    }

    const size_t want = static_cast<size_t>(bufSize) + 1024;
    if (acpiPdhBuf_.size() < want) acpiPdhBuf_.resize(want);
    DWORD size = static_cast<DWORD>(acpiPdhBuf_.size());
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(acpiPdhBuf_.data());
    if (PdhGetFormattedCounterArrayW(acpiCounter_, PDH_FMT_DOUBLE, &size, &itemCount, items) != ERROR_SUCCESS) {
        return false;
    }

    out.reserve(itemCount);
    for (DWORD i = 0; i < itemCount; ++i) {
        if (!HasCounterData(items[i].FmtValue.CStatus) || !items[i].szName) continue;
        const double raw = items[i].FmtValue.doubleValue;
        if (!std::isfinite(raw) || raw <= 0.0) continue;
        const double tempC = acpiHighPrecision_ ? (raw / 10.0 - 273.15) : (raw - 273.15);
        out.push_back({items[i].szName, tempC, acpiHighPrecision_});
    }
    return !out.empty();
}

CpuTempReading CpuTempMonitor::Sample(bool enableExternal, bool enableAcpi, int cpuPercent) {
    const uint64_t nowMs = GetTickCount64();

    // Level 1: Optional read-only bridges to running third-party hardware monitors.
    if (enableExternal) {
        if (activeExternal_ != CpuTempSource::None) {
            const int tempC = ReadExternalSource(activeExternal_, nowMs);
            if (tempC > 0) {
                if (acpiPdhInitialized_) CloseAcpiPdh();
                return {tempC, activeExternal_, false};
            }
            // Active external monitor exited or timed out (e.g. HWiNFO 12 h limit): re-discover right away.
            activeExternal_ = CpuTempSource::None;
            lastExternalProbeMs_ = 0;
        }

        if (lastExternalProbeMs_ == 0 || (nowMs - lastExternalProbeMs_) >= kExternalDiscoveryBackoffMs) {
            lastExternalProbeMs_ = nowMs;
            static constexpr CpuTempSource kOrder[] = {
                CpuTempSource::CoreTemp,
                CpuTempSource::LibreHardwareMonitor,
                CpuTempSource::MsiAfterburner,
                CpuTempSource::HWiNFO,
                CpuTempSource::Aida64
            };
            for (CpuTempSource src : kOrder) {
                const int tempC = ReadExternalSource(src, nowMs);
                if (tempC > 0) {
                    activeExternal_ = src;
                    if (acpiPdhInitialized_) CloseAcpiPdh();
                    return {tempC, src, false};
                }
            }
        }
    } else {
        activeExternal_ = CpuTempSource::None;
    }

    // Level 2: Cautious ACPI Thermal Zone fallback via 4-stage liveness filter.
    if (enableAcpi) {
        if (ReadAcpiZones(acpiZones_)) {
            const AcpiFilterResult res = acpiFilter_.Update(nowMs, cpuPercent, acpiZones_);
            if (res.tempC > 0) {
                return {res.tempC, CpuTempSource::AcpiThermalZone, true};
            }
        }
    } else if (acpiPdhInitialized_) {
        CloseAcpiPdh();
    }

    // Level 3: Honestly hide CPU temperature when no verified source is available.
    return {};
}

CpuTempProbeDiagnostics CpuTempMonitor::ProbeOnce(bool enableExternal, bool enableAcpi, int cpuPercent) {
    CpuTempProbeDiagnostics diag{};
    const uint64_t nowMs = GetTickCount64();

    if (enableExternal) {
        diag.coreTempC = ReadCoreTemp();
        diag.lhmTempC = ReadLibreHardwareMonitor(nowMs);
        diag.afterburnerTempC = ReadMsiAfterburner();
        diag.hwInfoTempC = ReadHWiNFO();
        diag.aida64TempC = ReadAida64();

        if (diag.coreTempC > 0) diag.reading = {diag.coreTempC, CpuTempSource::CoreTemp, false};
        else if (diag.lhmTempC > 0) diag.reading = {diag.lhmTempC, CpuTempSource::LibreHardwareMonitor, false};
        else if (diag.afterburnerTempC > 0) diag.reading = {diag.afterburnerTempC, CpuTempSource::MsiAfterburner, false};
        else if (diag.hwInfoTempC > 0) diag.reading = {diag.hwInfoTempC, CpuTempSource::HWiNFO, false};
        else if (diag.aida64TempC > 0) diag.reading = {diag.aida64TempC, CpuTempSource::Aida64, false};
    }

    if (enableAcpi) {
        ReadAcpiZones(diag.rawAcpiZones);
        if (!diag.reading.IsValid() && !diag.rawAcpiZones.empty()) {
            const AcpiFilterResult res = acpiFilter_.Update(nowMs, cpuPercent, diag.rawAcpiZones);
            if (res.tempC > 0) {
                diag.reading = {res.tempC, CpuTempSource::AcpiThermalZone, true};
            }
        }
    }
    return diag;
}

} // namespace tamado
