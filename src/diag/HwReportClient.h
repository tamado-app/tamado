#pragma once

// System collector + WinHTTP submission client for anonymous hardware compatibility reports.
// Strictly read-only hardware discovery (dwDesiredAccess = 0, zero packets sent to devices)
// and zero network requests unless explicitly triggered by the user or opt-in auto-unknown setting.

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/HidCollection.h"
#include "diag/HwReport.h"

namespace tamado::diag {

enum class HwReportSendStatus {
    Sent,
    AlreadySent,
    NotConfigured,
    DisabledByPolicy,
    InvalidPayload,
    InvalidUrl,
    RateLimited,
    ChallengeFailed,
    PowCancelled,
    NetworkError,
};

struct HwReportSendResult {
    HwReportSendStatus status = HwReportSendStatus::NetworkError;
    int httpStatus = 0;
    int retryAfterSec = 0;
    std::string sigHash;
    std::wstring message;
};

struct HwReportBatchResult {
    int totalRequested = 0;
    int sentCount = 0;
    int alreadySentCount = 0;
    int failedCount = 0;
    std::vector<std::string> completedSigHashes;
    HwReportSendStatus lastErrorStatus = HwReportSendStatus::Sent;
    std::wstring message;
};

// Pure filter for Windows virtual drivers (HID VHF Driver 045e:0111, vJoy, ViGEm, RDP, UPS, system batteries).
bool IsVirtualOrSystemHidCandidate(const wireless::HidCollectionInfo& c);

// Pure builder (unit-tested in V13HwReportTests) from already-enumerated HID collections.
std::vector<HwReportCandidate> BuildHwReportCandidatesFromData(
    const std::string& osBranch,
    const std::string& osArch,
    const std::string& gpuPciVendor,
    const std::string& gpuPciDevice,
    const std::vector<wireless::HidCollectionInfo>& hidCols,
    const std::vector<BatteryDeviceView>& knownDevices,
    const HwReportCache& cache);

// Performs one read-only HID + DXGI + OS branch pass (zero writes to devices, zero network calls).
std::vector<HwReportCandidate> CollectLiveHwReportCandidates(
    const std::vector<BatteryDeviceView>& knownDevices,
    const std::wstring& dataDir,
    const std::atomic<bool>& stop);

// Submits a single validated report via GET /v1/challenge -> SHA-256 PoW -> POST /v1/report.
// Records sig_hash into hw_report_cache.json and writes hw_report_last_sent.json only on HTTP 200.
HwReportSendResult SendHwReport(
    const HwReportPayload& payload,
    const std::wstring& collectorBaseUrl,
    const std::wstring& dataDir,
    bool automatic,
    const std::atomic<bool>& stop);

// Submits selected devices strictly one by one as separate independent 1-device anonymized requests.
HwReportBatchResult SendHwReportBatch(
    const std::vector<HwReportPayload>& payloads,
    const std::wstring& collectorBaseUrl,
    const std::wstring& dataDir,
    const std::atomic<bool>& stop,
    const std::function<void(int current, int total)>& onProgress = {});

} // namespace tamado::diag
