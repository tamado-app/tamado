#include "battery/LogitechHidppAdapter.h"

#include <windows.h>
#include <hidsdi.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "battery/BatteryRegistry.h"
#include "battery/HidppProtocol.h"

namespace tamado {

namespace {

constexpr size_t kMaxBleSessions = 16;  // well within MAXIMUM_WAIT_OBJECTS (64)
constexpr DWORD kUsbTimeoutMs = 180;
// BLE peripheral slave latency on the first packet (e.g. MX Keys Mini / MX Master 3S) is commonly
// 400-700 ms before dropping to 15-45 ms on subsequent packets.
constexpr DWORD kBleTimeoutMs = 1000;
constexpr ULONGLONG kIdleWaitSliceMs = 20ULL * 1000;
constexpr ULONGLONG kHandleReopenBackoffMs = 15ULL * 1000;

struct HidEndpoint {
    std::wstring path;
    std::wstring containerId;
    std::wstring productName;
    USHORT outputLen = 0;
    USHORT inputLen = 0;
};

struct HidGroup {
    std::wstring groupKey;
    std::wstring containerId;
    std::wstring productName;
    HidEndpoint longEp;
    HidEndpoint shortEp;
    bool hasLong = false;
    bool hasShort = false;
};

enum class FeatureLookupStatus : uint8_t {
    Found = 0,
    NotSupported,
    TransportError,
};

struct ResolvedBatteryFeature {
    hidpp::HidppBatteryFeature feature = hidpp::HidppBatteryFeature::None;
    uint8_t featureIdx = 0;
    uint8_t featureSetIdx = 0;
    uint8_t wirelessStatusIdx = 0;
};

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE h = INVALID_HANDLE_VALUE) : h_(h) {}
    ~ScopedHandle() { Reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept : h_(other.h_) { other.h_ = INVALID_HANDLE_VALUE; }
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            Reset();
            h_ = other.h_;
            other.h_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    bool Valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    HANDLE Get() const { return h_; }
    void Reset(HANDLE h = INVALID_HANDLE_VALUE) {
        if (Valid()) {
            CloseHandle(h_);
        }
        h_ = h;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

uint64_t GetUserIdleMs() {
    LASTINPUTINFO lii{sizeof(lii)};
    if (!GetLastInputInfo(&lii)) return 0;
    return static_cast<uint64_t>(static_cast<DWORD>(GetTickCount() - lii.dwTime));
}

bool WriteReportSync(HANDLE h, const uint8_t* data, size_t dataLen, USHORT outReportLen, DWORD timeoutMs) {
    if (!h || h == INVALID_HANDLE_VALUE || outReportLen == 0) return false;
    std::vector<uint8_t> buf(outReportLen, 0);
    const size_t copyLen = std::min<size_t>(dataLen, buf.size());
    std::copy_n(data, copyLen, buf.data());

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    ScopedHandle evGuard(ov.hEvent);

    DWORD written = 0;
    if (!WriteFile(h, buf.data(), static_cast<DWORD>(buf.size()), &written, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &written, TRUE);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &written, FALSE)) {
            return false;
        }
    }
    return true;
}

bool ReadReportSync(HANDLE h, std::vector<uint8_t>& outBuf, USHORT inReportLen, DWORD timeoutMs) {
    if (!h || h == INVALID_HANDLE_VALUE || inReportLen == 0) return false;
    outBuf.assign(inReportLen, 0);

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    ScopedHandle evGuard(ov.hEvent);

    DWORD readBytes = 0;
    if (!ReadFile(h, outBuf.data(), static_cast<DWORD>(outBuf.size()), &readBytes, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &readBytes, TRUE);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &readBytes, FALSE)) {
            return false;
        }
    }
    outBuf.resize(readBytes);
    return readBytes >= 7;
}

bool TransactHidpp20(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint8_t featIdx,
    uint8_t fnId,
    const uint8_t* params,
    size_t paramLen,
    std::vector<uint8_t>& outResp,
    uint8_t& outErrCode,
    DWORD timeoutMs = kUsbTimeoutMs,
    bool allowZeroOnDirectBle = false) {
    outErrCode = 0;
    // Flush buffered input frames before sending so stale wake-up replies or other apps'
    // traffic cannot poison this request/response pair.
    HidD_FlushQueue(h);

    const auto req = hidpp::BuildHidpp20Request(devIdx, featIdx, fnId, hidpp::kSoftwareId, params, paramLen);
    if (!WriteReportSync(h, req.data(), req.size(), ep.outputLen, timeoutMs)) {
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD rem = static_cast<DWORD>(deadline - now);

        std::vector<uint8_t> pkt;
        if (!ReadReportSync(h, pkt, ep.inputLen, rem)) {
            return false;
        }
        if (hidpp::IsMatchingHidpp20Response(
                pkt.data(), pkt.size(), devIdx, featIdx, fnId, hidpp::kSoftwareId, allowZeroOnDirectBle)) {
            outResp = std::move(pkt);
            return true;
        }
        uint8_t err = 0;
        if (hidpp::IsHidpp20ErrorForRequest(
                pkt.data(), pkt.size(), devIdx, featIdx, fnId, hidpp::kSoftwareId, err, allowZeroOnDirectBle)) {
            outErrCode = err;
            return false;
        }
        // On non-BLE receivers, a HID++ 1.0 device answers a HID++ 2.0 ping with a short 0x10 0x8F error.
        if (!allowZeroOnDirectBle && pkt.size() >= 7 &&
            pkt[0] == hidpp::kReportShort && pkt[1] == devIdx && pkt[2] == 0x8F) {
            outErrCode = pkt[5];
            return false;
        }
    }
}

bool TransactHidpp10(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint8_t reg,
    std::vector<uint8_t>& outResp,
    DWORD timeoutMs = 150) {
    HidD_FlushQueue(h);
    const auto req = hidpp::BuildHidpp10ReadRegister(devIdx, reg);
    if (!WriteReportSync(h, req.data(), req.size(), ep.outputLen, timeoutMs)) {
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD rem = static_cast<DWORD>(deadline - now);

        std::vector<uint8_t> pkt;
        if (!ReadReportSync(h, pkt, ep.inputLen, rem)) {
            return false;
        }
        if (hidpp::IsMatchingHidpp10Response(pkt.data(), pkt.size(), devIdx, reg)) {
            outResp = std::move(pkt);
            return true;
        }
        uint8_t err = 0;
        if (hidpp::IsHidppErrorForDevice(pkt.data(), pkt.size(), devIdx, err)) {
            return false;
        }
    }
}

FeatureLookupStatus FindFeatureIndexRaw(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint16_t featureId,
    uint8_t& outIdx,
    DWORD timeoutMs,
    bool allowZeroOnDirectBle) {
    outIdx = 0;
    uint8_t params[2] = {
        static_cast<uint8_t>((featureId >> 8) & 0xFF),
        static_cast<uint8_t>(featureId & 0xFF)
    };
    std::vector<uint8_t> resp;
    uint8_t err = 0;
    if (!TransactHidpp20(h, ep, devIdx, 0x00, 0x00, params, 2, resp, err, timeoutMs, allowZeroOnDirectBle)) {
        return FeatureLookupStatus::TransportError;
    }
    if (resp.size() < 5 || resp[4] == 0) {
        return FeatureLookupStatus::NotSupported;
    }
    outIdx = resp[4];
    return FeatureLookupStatus::Found;
}

// Resolves a feature index through IRoot (0x0000) and, when FEATURE_SET (0x0001) is available,
// reverse-verifies the index via getFeatureID(index) (guards against stale lookup replies, Solaar #3393).
FeatureLookupStatus FindVerifiedFeatureIndex(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint16_t featureId,
    uint8_t featureSetIdx,
    uint8_t& outIdx,
    DWORD timeoutMs,
    bool allowZeroOnDirectBle) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        uint8_t idx = 0;
        const FeatureLookupStatus st =
            FindFeatureIndexRaw(h, ep, devIdx, featureId, idx, timeoutMs, allowZeroOnDirectBle);
        if (st != FeatureLookupStatus::Found) {
            outIdx = 0;
            return st;
        }
        if (featureSetIdx == 0 || featureId == hidpp::kFeatFeatureSet) {
            outIdx = idx;
            return FeatureLookupStatus::Found;
        }
        std::vector<uint8_t> verifyResp;
        uint8_t err = 0;
        if (!TransactHidpp20(h, ep, devIdx, featureSetIdx, 0x01, &idx, 1, verifyResp, err, timeoutMs, allowZeroOnDirectBle)) {
            outIdx = 0;
            return FeatureLookupStatus::TransportError;
        }
        uint16_t confirmedId = 0;
        if (hidpp::ParseFeatureSetId0001(verifyResp.data(), verifyResp.size(), confirmedId) &&
            confirmedId == featureId) {
            outIdx = idx;
            return FeatureLookupStatus::Found;
        }
        // Mismatch: stale/cross-talked lookup reply — retry once after queue flush.
    }
    outIdx = 0;
    return FeatureLookupStatus::TransportError;
}

std::wstring QueryDeviceName20(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint8_t featureSetIdx,
    DWORD timeoutMs,
    bool allowZeroOnDirectBle) {
    uint8_t nameFeatIdx = 0;
    if (FindVerifiedFeatureIndex(h, ep, devIdx, hidpp::kFeatDeviceName, featureSetIdx, nameFeatIdx,
                                 timeoutMs, allowZeroOnDirectBle) != FeatureLookupStatus::Found) {
        return {};
    }

    std::vector<uint8_t> lenResp;
    uint8_t err = 0;
    if (!TransactHidpp20(h, ep, devIdx, nameFeatIdx, 0x00, nullptr, 0, lenResp, err, timeoutMs, allowZeroOnDirectBle) ||
        lenResp.size() < 5) {
        return {};
    }
    const size_t totalLen = std::min<size_t>(lenResp[4], 64);
    if (totalLen == 0) return {};

    std::string utf8;
    utf8.reserve(totalLen);
    for (size_t offset = 0; offset < totalLen;) {
        uint8_t p = static_cast<uint8_t>(offset);
        std::vector<uint8_t> chunkResp;
        if (!TransactHidpp20(h, ep, devIdx, nameFeatIdx, 0x01, &p, 1, chunkResp, err, timeoutMs, allowZeroOnDirectBle) ||
            chunkResp.size() < 5) {
            break;
        }
        const size_t avail = std::min<size_t>(chunkResp.size() - 4, totalLen - offset);
        for (size_t i = 0; i < avail; ++i) {
            const char ch = static_cast<char>(chunkResp[4 + i]);
            if (ch == '\0') break;
            utf8.push_back(ch);
        }
        if (avail == 0) break;
        offset += avail;
    }

    if (utf8.empty()) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), wlen);
    return wide;
}

// Resolves the battery feature in strict cascade order 0x1004 -> 0x1000 -> 0x1001 -> 0x1F20,
// advancing to the next feature ONLY when the previous one is confirmed absent (NotSupported),
// never on a transport timeout/error (avoids waking or hammering a sleeping device).
FeatureLookupStatus ResolveBatteryFeatureCascade(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    DWORD timeoutMs,
    bool allowZeroOnDirectBle,
    ResolvedBatteryFeature& out) {
    out = {};
    uint8_t fsIdx = 0;
    const FeatureLookupStatus fsStatus =
        FindFeatureIndexRaw(h, ep, devIdx, hidpp::kFeatFeatureSet, fsIdx, timeoutMs, allowZeroOnDirectBle);
    if (fsStatus == FeatureLookupStatus::TransportError) {
        return FeatureLookupStatus::TransportError;
    }
    if (fsStatus == FeatureLookupStatus::Found) {
        out.featureSetIdx = fsIdx;
    }

    struct Candidate {
        uint16_t featureId;
        hidpp::HidppBatteryFeature kind;
    };
    static constexpr Candidate kCascade[] = {
        {hidpp::kFeatUnifiedBattery, hidpp::HidppBatteryFeature::Unified1004},
        {hidpp::kFeatBatteryLevelStatus, hidpp::HidppBatteryFeature::LevelStatus1000},
        {hidpp::kFeatBatteryVoltage, hidpp::HidppBatteryFeature::Voltage1001},
        {hidpp::kFeatAdcMeasurement, hidpp::HidppBatteryFeature::Adc1F20},
    };

    for (const auto& cand : kCascade) {
        uint8_t idx = 0;
        const FeatureLookupStatus st = FindVerifiedFeatureIndex(
            h, ep, devIdx, cand.featureId, out.featureSetIdx, idx, timeoutMs, allowZeroOnDirectBle);
        if (st == FeatureLookupStatus::Found) {
            out.feature = cand.kind;
            out.featureIdx = idx;
            break;
        }
        if (st == FeatureLookupStatus::TransportError) {
            return FeatureLookupStatus::TransportError;
        }
    }

    if (out.feature == hidpp::HidppBatteryFeature::None) {
        return FeatureLookupStatus::NotSupported;
    }

    // Optional wake-up notification feature (0x1D4B WirelessDeviceStatus).
    if (allowZeroOnDirectBle) {
        uint8_t wsIdx = 0;
        if (FindVerifiedFeatureIndex(h, ep, devIdx, hidpp::kFeatWirelessDeviceStatus, out.featureSetIdx, wsIdx,
                                     timeoutMs, allowZeroOnDirectBle) == FeatureLookupStatus::Found) {
            out.wirelessStatusIdx = wsIdx;
        }
    }

    return FeatureLookupStatus::Found;
}

bool QueryBatteryWithResolvedFeature(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    hidpp::HidppBatteryFeature feature,
    uint8_t featIdx,
    hidpp::HidppBatteryInfo& out,
    hidpp::UnifiedBatteryCaps& caps,
    DWORD timeoutMs,
    bool allowZeroOnDirectBle) {
    if (feature == hidpp::HidppBatteryFeature::None || featIdx == 0) return false;
    std::vector<uint8_t> resp;
    uint8_t err = 0;

    switch (feature) {
    case hidpp::HidppBatteryFeature::Unified1004:
        // 0x1004 fn 0 = get_capabilities, asked once: without the SoC flag a SoC of 0 is not 0 %.
        if (!caps.valid &&
            TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, timeoutMs, allowZeroOnDirectBle)) {
            hidpp::ParseUnifiedBatteryCapabilities1004(resp.data(), resp.size(), caps);
        }
        // 0x1004 fn 1 = get_status
        return TransactHidpp20(h, ep, devIdx, featIdx, 0x01, nullptr, 0, resp, err, timeoutMs, allowZeroOnDirectBle) &&
               hidpp::ParseUnifiedBattery1004(resp.data(), resp.size(), out, caps);

    case hidpp::HidppBatteryFeature::LevelStatus1000:
        return TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, timeoutMs, allowZeroOnDirectBle) &&
               hidpp::ParseBatteryLevelStatus1000(resp.data(), resp.size(), out);

    case hidpp::HidppBatteryFeature::Voltage1001:
        return TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, timeoutMs, allowZeroOnDirectBle) &&
               hidpp::ParseBatteryVoltage1001(resp.data(), resp.size(), out);

    case hidpp::HidppBatteryFeature::Adc1F20:
        return TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, timeoutMs, allowZeroOnDirectBle) &&
               hidpp::ParseAdcMeasurement1F20(resp.data(), resp.size(), out);

    case hidpp::HidppBatteryFeature::None:
    default:
        return false;
    }
}

bool QueryHidpp20Battery(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    hidpp::HidppBatteryInfo& out,
    hidpp::UnifiedBatteryCaps& caps,
    uint8_t& outFeatureSetIdx,
    DWORD timeoutMs = kUsbTimeoutMs,
    bool allowZeroOnDirectBle = false) {
    ResolvedBatteryFeature resolved;
    if (ResolveBatteryFeatureCascade(h, ep, devIdx, timeoutMs, allowZeroOnDirectBle, resolved) !=
        FeatureLookupStatus::Found) {
        return false;
    }
    outFeatureSetIdx = resolved.featureSetIdx;
    return QueryBatteryWithResolvedFeature(
        h, ep, devIdx, resolved.feature, resolved.featureIdx, out, caps, timeoutMs, allowZeroOnDirectBle);
}

bool QueryHidpp10Battery(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, hidpp::HidppBatteryInfo& out) {
    std::vector<uint8_t> resp;
    if (TransactHidpp10(h, ep, devIdx, 0x0D, resp, 150) &&
        hidpp::ParseHidpp10BatteryMileage0D(resp.data(), resp.size(), out)) {
        return true;
    }
    if (TransactHidpp10(h, ep, devIdx, 0x07, resp, 150) &&
        hidpp::ParseHidpp10BatteryStatus07(resp.data(), resp.size(), out)) {
        return true;
    }
    return false;
}

ScopedHandle OpenHidEndpoint(const std::wstring& path) {
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        HidD_SetNumInputBuffers(h, 64);
    }
    return ScopedHandle(h);
}

bool PingHidpp20(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, uint8_t& outErr,
                 bool allowZeroOnDirectBle = false, DWORD timeoutMs = 150) {
    // IRoot (0x0000) fn 1 = GetProtocolVersion
    const uint8_t pingData[3] = {0, 0, 0xAA};
    std::vector<uint8_t> resp;
    return TransactHidpp20(h, ep, devIdx, 0x00, 0x01, pingData, 3, resp, outErr, timeoutMs, allowZeroOnDirectBle);
}

BatteryReading MakeBleReading(const std::wstring& key,
                              const std::wstring& containerId,
                              const std::wstring& name,
                              const hidpp::HidppBatteryInfo& info,
                              int64_t nowSec) {
    BatteryReading r;
    r.id = !containerId.empty() ? containerId : (L"logitech-ble:" + key);
    r.containerId = containerId;
    r.name = name.empty() ? L"Logitech" : name;
    r.category = InferDeviceCategory(r.name);
    r.source = BatterySource::LogitechBle;
    r.accuracy = info.accuracy;
    r.percent = info.percent;
    r.isCharging = info.isCharging;
    r.isConnected = true;
    r.updatedAtUnixSec = nowSec;
    r.hasBatteryReport = true;
    return r;
}

bool IsBleHidppCollection(const wireless::HidCollectionInfo& c) {
    if (c.vid != hidpp::kLogitechVendorId) return false;
    if (c.usagePage != hidpp::kHidppBleUsagePage) return false;
    if (!c.bluetooth) return false;
    if (c.pid >= 0xC70Au && c.pid <= 0xC71Fu) return false;
    return c.inLen >= 20 && c.outLen >= 20;
}

struct BleSession {
    std::wstring key;
    HidEndpoint ep;
    uint16_t usage = 0;

    ScopedHandle handle;
    ScopedHandle readEvent;
    OVERLAPPED readOv{};
    std::vector<uint8_t> readBuf;
    bool readPending = false;

    bool featureResolved = false;
    bool featureUnsupported = false;
    uint8_t featureSetIdx = 0;
    hidpp::HidppBatteryFeature batteryFeat = hidpp::HidppBatteryFeature::None;
    uint8_t batteryFeatIdx = 0;
    uint8_t wirelessStatusIdx = 0;
    hidpp::UnifiedBatteryCaps unifiedCaps{};
    std::wstring hidppName;

    bool sleeping = false;
    ULONGLONG nextActivePollTick = 0;
    ULONGLONG nextHandleOpenTick = 0;

    bool hasReading = false;
    BatteryReading lastReading;

    void CancelPendingRead() {
        if (readPending && handle.Valid()) {
            CancelIoEx(handle.Get(), &readOv);
            DWORD ignored = 0;
            GetOverlappedResult(handle.Get(), &readOv, &ignored, TRUE);
            readPending = false;
        }
    }

    void CloseHandleCleanly() {
        CancelPendingRead();
        handle.Reset();
    }

    ~BleSession() {
        CloseHandleCleanly();
    }
};

} // namespace

LogitechHidppAdapter::~LogitechHidppAdapter() {
    Shutdown();
}

void LogitechHidppAdapter::SetLiveUpdateCallback(LiveUpdateCallback cb) {
    std::lock_guard<std::mutex> lk(bleMutex_);
    liveCallback_ = std::move(cb);
}

void LogitechHidppAdapter::PauseBleListeners() {
    StopBleWorker();
}

void LogitechHidppAdapter::Shutdown() {
    StopBleWorker();
    std::lock_guard<std::mutex> lk(bleMutex_);
    desiredBleTargets_.clear();
    bleSnapshots_.clear();
    if (bleWakeEvent_) {
        CloseHandle(bleWakeEvent_);
        bleWakeEvent_ = nullptr;
    }
    if (bleStopEvent_) {
        CloseHandle(bleStopEvent_);
        bleStopEvent_ = nullptr;
    }
}

void LogitechHidppAdapter::StopBleWorker() {
    bleStop_.store(true);
    {
        std::lock_guard<std::mutex> lk(bleMutex_);
        if (bleStopEvent_) SetEvent(bleStopEvent_);
        if (bleWakeEvent_) SetEvent(bleWakeEvent_);
    }
    if (bleWorker_.joinable()) {
        bleWorker_.join();
    }
    bleStop_.store(false);
    std::lock_guard<std::mutex> lk(bleMutex_);
    if (bleStopEvent_) ResetEvent(bleStopEvent_);
}

void LogitechHidppAdapter::ReconcileBleTargets(
    const std::vector<BleTarget>& targets,
    bool activeAllowed,
    bool forceRefresh) {
    if (targets.empty()) {
        StopBleWorker();
        std::lock_guard<std::mutex> lk(bleMutex_);
        desiredBleTargets_.clear();
        bleSnapshots_.clear();
        return;
    }

    bool needStart = false;
    {
        std::lock_guard<std::mutex> lk(bleMutex_);
        if (!bleWakeEvent_) bleWakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!bleStopEvent_) bleStopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (bleStopEvent_) ResetEvent(bleStopEvent_);

        if (desiredBleTargets_ != targets) {
            desiredBleTargets_ = targets;
            bleTargetsDirty_ = true;
            // Prune cached snapshots of unplugged/disconnected BLE devices immediately.
            std::unordered_set<std::wstring> present;
            for (const auto& t : targets) present.insert(t.key);
            for (auto it = bleSnapshots_.begin(); it != bleSnapshots_.end();) {
                if (present.find(it->first) == present.end()) it = bleSnapshots_.erase(it);
                else ++it;
            }
        }
        bleActiveAllowed_ = activeAllowed;
        if (forceRefresh) bleForcePending_ = true;
        if (!bleWorker_.joinable()) {
            bleStop_.store(false);
            bleTargetsDirty_ = true;
            needStart = true;
        }
        if (bleWakeEvent_) SetEvent(bleWakeEvent_);
    }
    if (needStart) {
        bleWorker_ = std::thread(&LogitechHidppAdapter::BleWorkerLoop, this);
    }
}

void LogitechHidppAdapter::BleWorkerLoop() {
    std::vector<std::unique_ptr<BleSession>> sessions;

    auto publishReading = [this](const BleSession& s) {
        LiveUpdateCallback cb;
        BatteryReading copy = s.lastReading;
        {
            std::lock_guard<std::mutex> lk(bleMutex_);
            bleSnapshots_[s.key] = copy;
            cb = liveCallback_;
        }
        if (cb && !bleStop_.load()) {
            cb(copy);
        }
    };

    auto handlePassivePacket = [&](BleSession& s, const uint8_t* data, size_t len) {
        if (!data || len < 7) return;
        const auto frame = hidpp::ParsePassiveHidpp20Frame(
            data, len, 0xFF, true, s.batteryFeat, s.batteryFeatIdx, s.unifiedCaps, s.wirelessStatusIdx);
        const ULONGLONG nowTick = GetTickCount64();
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));

        if (frame.valid) {
            const std::wstring name = !s.hidppName.empty() ? s.hidppName : s.ep.productName;
            s.lastReading = MakeBleReading(s.key, s.ep.containerId, name, frame.battery, nowSec);
            s.hasReading = true;
            s.sleeping = false;
            s.nextActivePollTick = hidpp::BlePollPolicy::NextPollAfterSuccess(nowTick);
            publishReading(s);
            return;
        }

        const bool anyDevicePacket =
            (data[0] == hidpp::kReportLong || data[0] == hidpp::kReportShort) &&
            (data[1] == 0xFF || data[1] == 0x00) && data[2] != 0xFF && data[2] != 0x8F;
        if (frame.isWakeEvent || (s.sleeping && anyDevicePacket)) {
            s.sleeping = false;
            if (!s.hasReading || (nowSec - s.lastReading.updatedAtUnixSec) >= 60) {
                s.nextActivePollTick = 0;  // eligible for an active check on user activity
            }
        }
    };

    auto armPassiveRead = [&](BleSession& s) -> bool {
        if (s.readPending || !s.handle.Valid() || !s.readEvent.Valid() || s.ep.inputLen < 7) {
            return s.readPending;
        }
        for (int burst = 0; burst < 16 && !bleStop_.load(); ++burst) {
            s.readBuf.assign(s.ep.inputLen, 0);
            s.readOv = {};
            s.readOv.hEvent = s.readEvent.Get();
            ResetEvent(s.readEvent.Get());

            DWORD got = 0;
            const BOOL ok = ReadFile(
                s.handle.Get(), s.readBuf.data(), static_cast<DWORD>(s.readBuf.size()), &got, &s.readOv);
            if (ok) {
                if (got >= 7) {
                    handlePassivePacket(s, s.readBuf.data(), got);
                }
                continue;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                s.readPending = true;
                return true;
            }
            // Device handle went away (e.g. Bluetooth disconnect or sleep transition).
            s.CloseHandleCleanly();
            s.nextHandleOpenTick = GetTickCount64() + kHandleReopenBackoffMs;
            return false;
        }
        return s.readPending;
    };

    auto ensureHandleOpen = [&](BleSession& s, ULONGLONG nowTick) -> bool {
        if (s.handle.Valid()) return true;
        if (nowTick < s.nextHandleOpenTick) return false;
        s.handle = OpenHidEndpoint(s.ep.path);
        if (!s.handle.Valid()) {
            s.nextHandleOpenTick = nowTick + kHandleReopenBackoffMs;
            return false;
        }
        return true;
    };

    auto runActiveProbe = [&](BleSession& s, ULONGLONG nowTick) {
        if (s.featureUnsupported) {
            s.nextActivePollTick = hidpp::BlePollPolicy::NextPollAfterTimeout(nowTick);
            return;
        }
        if (!ensureHandleOpen(s, nowTick)) {
            s.nextActivePollTick = hidpp::BlePollPolicy::NextPollAfterTimeout(nowTick);
            return;
        }
        s.CancelPendingRead();

        bool ok = false;
        hidpp::HidppBatteryInfo info;

        if (!s.featureResolved) {
            uint8_t pingErr = 0;
            if (PingHidpp20(s.handle.Get(), s.ep, 0xFF, pingErr, true, kBleTimeoutMs)) {
                ResolvedBatteryFeature resolved;
                const FeatureLookupStatus st = ResolveBatteryFeatureCascade(
                    s.handle.Get(), s.ep, 0xFF, kBleTimeoutMs, true, resolved);
                if (st == FeatureLookupStatus::Found) {
                    s.featureResolved = true;
                    s.featureSetIdx = resolved.featureSetIdx;
                    s.batteryFeat = resolved.feature;
                    s.batteryFeatIdx = resolved.featureIdx;
                    s.wirelessStatusIdx = resolved.wirelessStatusIdx;
                    if (s.hidppName.empty()) {
                        s.hidppName = QueryDeviceName20(
                            s.handle.Get(), s.ep, 0xFF, s.featureSetIdx, kBleTimeoutMs, true);
                    }
                } else if (st == FeatureLookupStatus::NotSupported) {
                    s.featureUnsupported = true;
                }
            }
        }

        if (s.featureResolved && !bleStop_.load()) {
            ok = QueryBatteryWithResolvedFeature(
                s.handle.Get(), s.ep, 0xFF, s.batteryFeat, s.batteryFeatIdx, info, s.unifiedCaps,
                kBleTimeoutMs, true);
        }

        const ULONGLONG doneTick = GetTickCount64();
        if (ok && info.valid) {
            const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
            const std::wstring name = !s.hidppName.empty() ? s.hidppName : s.ep.productName;
            s.lastReading = MakeBleReading(s.key, s.ep.containerId, name, info, nowSec);
            s.hasReading = true;
            s.sleeping = false;
            s.nextActivePollTick = hidpp::BlePollPolicy::NextPollAfterSuccess(doneTick);
            publishReading(s);
        } else {
            // Timeout or resource error: preserve last known level, do not wake a sleeping mouse
            // for at least 15 minutes (or until a passive broadcast/wake event arrives).
            s.sleeping = true;
            s.nextActivePollTick = hidpp::BlePollPolicy::NextPollAfterTimeout(doneTick);
        }
    };

    while (!bleStop_.load()) {
        bool activeAllowed = true;
        bool forceNow = false;
        bool dirty = false;
        std::vector<BleTarget> desired;
        HANDLE stopEv = nullptr;
        HANDLE wakeEv = nullptr;
        {
            std::lock_guard<std::mutex> lk(bleMutex_);
            activeAllowed = bleActiveAllowed_;
            forceNow = bleForcePending_;
            bleForcePending_ = false;
            dirty = bleTargetsDirty_;
            bleTargetsDirty_ = false;
            if (dirty) desired = desiredBleTargets_;
            stopEv = bleStopEvent_;
            wakeEv = bleWakeEvent_;
        }

        if (dirty) {
            std::map<std::wstring, BleTarget> wantByKey;
            for (const auto& t : desired) {
                if (wantByKey.size() >= kMaxBleSessions) break;
                wantByKey[t.key] = t;
            }
            // Drop removed or changed-path sessions (closing their handles immediately).
            for (auto it = sessions.begin(); it != sessions.end();) {
                const auto w = wantByKey.find((*it)->key);
                if (w == wantByKey.end() || w->second.path != (*it)->ep.path) {
                    it = sessions.erase(it);
                } else {
                    if ((*it)->ep.productName.empty() && !w->second.productName.empty()) {
                        (*it)->ep.productName = w->second.productName;
                    }
                    wantByKey.erase(w);
                    ++it;
                }
            }
            // Add new BLE sessions.
            for (const auto& [k, t] : wantByKey) {
                auto s = std::make_unique<BleSession>();
                s->key = t.key;
                s->usage = t.usage;
                s->ep.path = t.path;
                s->ep.containerId = t.containerId;
                s->ep.productName = t.productName;
                s->ep.inputLen = t.inLen;
                s->ep.outputLen = t.outLen;
                s->readEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                sessions.push_back(std::move(s));
            }
        }

        if (sessions.empty() || !stopEv || !wakeEv) {
            break;
        }

        const ULONGLONG nowTick = GetTickCount64();
        const uint64_t idleMs = GetUserIdleMs();
        ULONGLONG waitMs = INFINITE;

        for (auto& sPtr : sessions) {
            if (bleStop_.load()) break;
            auto& s = *sPtr;
            ensureHandleOpen(s, nowTick);

            if (hidpp::BlePollPolicy::CanSendActivePoll(activeAllowed, idleMs, nowTick, s.nextActivePollTick, forceNow)) {
                runActiveProbe(s, nowTick);
            }
            armPassiveRead(s);

            const ULONGLONG tNow = GetTickCount64();
            if (!s.handle.Valid() && s.nextHandleOpenTick > tNow) {
                waitMs = std::min<ULONGLONG>(waitMs, s.nextHandleOpenTick - tNow);
            }
            if (activeAllowed && !s.featureUnsupported) {
                if (s.nextActivePollTick <= tNow) {
                    // Deferred because the user is currently idle (>= 30 s): sleep calmly and
                    // re-check later without burning CPU or waking the mouse.
                    waitMs = std::min<ULONGLONG>(waitMs, kIdleWaitSliceMs);
                } else {
                    waitMs = std::min<ULONGLONG>(waitMs, s.nextActivePollTick - tNow);
                }
            }
        }

        if (bleStop_.load()) break;

        std::vector<HANDLE> waitHandles;
        std::vector<size_t> handleToSession;
        waitHandles.reserve(2 + sessions.size());
        handleToSession.reserve(sessions.size());
        waitHandles.push_back(stopEv);
        waitHandles.push_back(wakeEv);
        for (size_t i = 0; i < sessions.size(); ++i) {
            if (sessions[i]->readPending && sessions[i]->readEvent.Valid()) {
                waitHandles.push_back(sessions[i]->readEvent.Get());
                handleToSession.push_back(i);
            }
        }

        const DWORD timeout = (waitMs == INFINITE)
            ? INFINITE
            : static_cast<DWORD>(std::min<ULONGLONG>(waitMs, 60ULL * 60 * 1000));
        const DWORD w = WaitForMultipleObjects(
            static_cast<DWORD>(waitHandles.size()), waitHandles.data(), FALSE, timeout);

        if (w == WAIT_OBJECT_0 || bleStop_.load()) {
            break;  // stop requested
        }
        if (w >= WAIT_OBJECT_0 + 2 && w < WAIT_OBJECT_0 + waitHandles.size()) {
            const size_t sessIdx = handleToSession[static_cast<size_t>(w - (WAIT_OBJECT_0 + 2))];
            auto& s = *sessions[sessIdx];
            s.readPending = false;
            DWORD bytes = 0;
            if (s.handle.Valid() && GetOverlappedResult(s.handle.Get(), &s.readOv, &bytes, FALSE)) {
                if (bytes >= 7) {
                    handlePassivePacket(s, s.readBuf.data(), bytes);
                }
                armPassiveRead(s);
            } else {
                s.CloseHandleCleanly();
                s.nextHandleOpenTick = GetTickCount64() + kHandleReopenBackoffMs;
            }
        }
    }

    // Destructors of BleSession cancel pending I/O and close every HID handle cleanly.
    sessions.clear();
}

std::vector<BatteryReading> LogitechHidppAdapter::Query(
    const std::atomic<bool>& stopFlag,
    const std::vector<const wireless::HidCollectionInfo*>& collections,
    bool activeAllowed,
    bool forceRefresh) {
    std::vector<BatteryReading> results;
    if (stopFlag.load()) return results;

    // 1. Partition incoming collections into USB/receiver HID++ (0xFF00) and BLE HID-over-GATT (0xFF43).
    std::map<std::wstring, HidGroup> usbGroups;
    std::map<std::wstring, BleTarget> bleByKey;

    for (const auto* c : collections) {
        if (!c || c->vid != hidpp::kLogitechVendorId) continue;

        if (IsBleHidppCollection(*c)) {
            const std::wstring key = !c->containerId.empty() ? c->containerId : c->path;
            auto it = bleByKey.find(key);
            const bool preferNew =
                (it == bleByKey.end()) ||
                (c->usage == hidpp::kHidppBleUsage && it->second.usage != hidpp::kHidppBleUsage);
            if (preferNew) {
                BleTarget t;
                t.key = key;
                t.path = c->path;
                t.containerId = c->containerId;
                t.productName = c->productName;
                t.usage = c->usage;
                t.inLen = c->inLen;
                t.outLen = c->outLen;
                bleByKey[key] = std::move(t);
            }
            continue;
        }

        if (c->usagePage != hidpp::kHidppUsagePage) continue;
        const std::wstring gKey = !c->containerId.empty() ? c->containerId : c->path;

        HidEndpoint ep;
        ep.path = c->path;
        ep.containerId = c->containerId;
        ep.productName = c->productName;
        ep.outputLen = c->outLen;
        ep.inputLen = c->inLen;

        auto& grp = usbGroups[gKey];
        grp.groupKey = gKey;
        if (grp.containerId.empty() && !c->containerId.empty()) grp.containerId = c->containerId;
        if (grp.productName.empty() && !c->productName.empty()) grp.productName = c->productName;

        if (c->outLen == 20 && c->inLen == 20) {
            if (!grp.hasLong) {
                grp.longEp = ep;
                grp.hasLong = true;
            }
        } else if (c->outLen == 7 && c->inLen == 7) {
            if (!grp.hasShort) {
                grp.shortEp = ep;
                grp.hasShort = true;
            }
        }
    }

    // 2. Reconcile passive BLE listeners (runs even when activeAllowed == false without waking devices).
    std::vector<BleTarget> bleTargets;
    bleTargets.reserve(bleByKey.size());
    for (auto& [k, t] : bleByKey) bleTargets.push_back(std::move(t));
    ReconcileBleTargets(bleTargets, activeAllowed, forceRefresh);

    {
        std::lock_guard<std::mutex> lk(bleMutex_);
        for (const auto& [k, reading] : bleSnapshots_) {
            results.push_back(reading);
        }
    }

    // 3. Poll USB / Unifying / Bolt / LIGHTSPEED (0xFF00) only when active polling is allowed.
    if (!activeAllowed || stopFlag.load()) {
        return results;
    }

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    for (const auto& [gKey, grp] : usbGroups) {
        if (stopFlag.load()) break;
        if (!grp.hasLong && !grp.hasShort) continue;

        ScopedHandle hLong = grp.hasLong ? OpenHidEndpoint(grp.longEp.path) : ScopedHandle{};
        ScopedHandle hShort = grp.hasShort ? OpenHidEndpoint(grp.shortEp.path) : ScopedHandle{};

        bool directHandled = false;
        if (hLong.Valid()) {
            uint8_t err = 0;
            if (PingHidpp20(hLong.Get(), grp.longEp, 0xFF, err)) {
                hidpp::HidppBatteryInfo info;
                uint8_t fsIdx = 0;
                auto& caps = unifiedCaps_[gKey + L":direct"];
                if (QueryHidpp20Battery(hLong.Get(), grp.longEp, 0xFF, info, caps, fsIdx) && info.valid) {
                    std::wstring name = QueryDeviceName20(hLong.Get(), grp.longEp, 0xFF, fsIdx, kUsbTimeoutMs, false);
                    if (name.empty()) name = grp.productName.empty() ? L"Logitech" : grp.productName;

                    BatteryReading r;
                    r.id = !grp.containerId.empty() ? grp.containerId : (L"logitech:" + gKey + L":direct");
                    r.containerId = grp.containerId;
                    r.name = name;
                    r.category = InferDeviceCategory(name);
                    r.source = BatterySource::LogitechHidpp;
                    r.accuracy = info.accuracy;
                    r.percent = info.percent;
                    r.isCharging = info.isCharging;
                    r.isConnected = true;
                    r.updatedAtUnixSec = nowSec;
                    r.hasBatteryReport = true;
                    results.push_back(std::move(r));
                    directHandled = true;
                }
            }
        }

        if (directHandled) continue;

        // Если это приёмник (Unifying / Bolt / Lightspeed), проверяем слоты 1..6
        for (uint8_t slot = 1; slot <= 6; ++slot) {
            if (stopFlag.load()) break;

            bool gotSlot = false;
            hidpp::HidppBatteryInfo info;
            std::wstring devName;

            if (hLong.Valid()) {
                uint8_t err = 0;
                if (PingHidpp20(hLong.Get(), grp.longEp, slot, err)) {
                    uint8_t fsIdx = 0;
                    auto& caps = unifiedCaps_[gKey + L":slot" + std::to_wstring(slot)];
                    if (QueryHidpp20Battery(hLong.Get(), grp.longEp, slot, info, caps, fsIdx) && info.valid) {
                        devName = QueryDeviceName20(hLong.Get(), grp.longEp, slot, fsIdx, kUsbTimeoutMs, false);
                        gotSlot = true;
                    }
                } else if (err == 0x09 && hShort.Valid()) {
                    // ERR_INVALID_SUBID / устройство может быть HID++ 1.0
                    if (QueryHidpp10Battery(hShort.Get(), grp.shortEp, slot, info) && info.valid) {
                        gotSlot = true;
                    }
                }
            } else if (hShort.Valid()) {
                if (QueryHidpp10Battery(hShort.Get(), grp.shortEp, slot, info) && info.valid) {
                    gotSlot = true;
                }
            }

            if (gotSlot && info.valid) {
                if (devName.empty()) {
                    devName = grp.productName.empty()
                                  ? (L"Logitech #" + std::to_wstring(slot))
                                  : grp.productName;
                }
                BatteryReading r;
                // Слоты ресивера не привязываем к ContainerId ресивера, чтобы 2 устройства на одном USB-донгле не слились
                r.id = L"logitech:" + gKey + L":slot" + std::to_wstring(slot);
                r.containerId.clear();
                r.name = devName;
                r.category = InferDeviceCategory(devName);
                r.source = BatterySource::LogitechHidpp;
                r.accuracy = info.accuracy;
                r.percent = info.percent;
                r.isCharging = info.isCharging;
                r.isConnected = true;
                r.updatedAtUnixSec = nowSec;
                r.hasBatteryReport = true;
                results.push_back(std::move(r));
            }
        }
    }

    return results;
}

std::vector<BatteryReading> LogitechHidppAdapter::QueryOneShot(
    const std::atomic<bool>& stopFlag,
    const std::vector<const wireless::HidCollectionInfo*>& collections) {
    // 1. USB / receiver collections via the regular synchronous path (pass only 0xFF00 so no thread starts).
    std::vector<const wireless::HidCollectionInfo*> usbOnly;
    std::map<std::wstring, BleTarget> bleByKey;
    for (const auto* c : collections) {
        if (!c || c->vid != hidpp::kLogitechVendorId) continue;
        if (IsBleHidppCollection(*c)) {
            const std::wstring key = !c->containerId.empty() ? c->containerId : c->path;
            auto it = bleByKey.find(key);
            if (it == bleByKey.end() ||
                (c->usage == hidpp::kHidppBleUsage && it->second.usage != hidpp::kHidppBleUsage)) {
                BleTarget t;
                t.key = key;
                t.path = c->path;
                t.containerId = c->containerId;
                t.productName = c->productName;
                t.usage = c->usage;
                t.inLen = c->inLen;
                t.outLen = c->outLen;
                bleByKey[key] = std::move(t);
            }
        } else {
            usbOnly.push_back(c);
        }
    }

    std::vector<BatteryReading> results = Query(stopFlag, usbOnly, true, true);

    // 2. Synchronous one-shot query of BLE HID-over-GATT collections (for --probe-batteries / diagnostics).
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    for (const auto& [key, t] : bleByKey) {
        if (stopFlag.load()) break;
        ScopedHandle h = OpenHidEndpoint(t.path);
        if (!h.Valid()) continue;

        HidEndpoint ep;
        ep.path = t.path;
        ep.containerId = t.containerId;
        ep.productName = t.productName;
        ep.inputLen = t.inLen;
        ep.outputLen = t.outLen;

        uint8_t err = 0;
        if (!PingHidpp20(h.Get(), ep, 0xFF, err, true, kBleTimeoutMs)) continue;

        hidpp::HidppBatteryInfo info;
        uint8_t fsIdx = 0;
        auto& caps = unifiedCaps_[key + L":ble"];
        if (QueryHidpp20Battery(h.Get(), ep, 0xFF, info, caps, fsIdx, kBleTimeoutMs, true) && info.valid) {
            std::wstring name = QueryDeviceName20(h.Get(), ep, 0xFF, fsIdx, kBleTimeoutMs, true);
            if (name.empty()) name = t.productName;
            results.push_back(MakeBleReading(key, t.containerId, name, info, nowSec));
        }
    }

    return results;
}

} // namespace tamado
