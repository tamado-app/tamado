#pragma once

// Win32 side of the wireless HID core: one enumeration pass over all HID collections and
// overlapped I/O with hard absolute deadlines (GetTickCount64). Nothing here decides what to send:
// the families in WirelessHidAdapter.cpp only send the requests built by WirelessProtocols.

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "battery/wireless/HidCollection.h"

namespace tamado::wireless {

// One SetupDiGetClassDevs pass. Every collection is opened with dwDesiredAccess = 0 only (attributes,
// capabilities, report IDs, battery usages, product string): no report is sent or read here.
//
// The product string is a real descriptor request to a USB device. The poll passes `wantProduct` so only
// devices Tamado can read are asked, and a cache so each is asked once until it is unplugged; the
// diagnostics report passes neither and lists every name.
struct HidEnumOptions {
    const std::atomic<bool>* stop = nullptr;
    std::function<bool(const HidCollectionInfo&)> wantProduct;
    std::map<std::wstring, std::wstring>* productCache = nullptr;  // by collection path
};
std::vector<HidCollectionInfo> EnumerateHidCollections(const HidEnumOptions& options = {});

class HidHandle {
public:
    HidHandle() = default;
    explicit HidHandle(HANDLE h) : h_(h) {}
    ~HidHandle() { Reset(); }
    HidHandle(const HidHandle&) = delete;
    HidHandle& operator=(const HidHandle&) = delete;
    HidHandle(HidHandle&& o) noexcept : h_(o.h_) { o.h_ = INVALID_HANDLE_VALUE; }
    HidHandle& operator=(HidHandle&& o) noexcept {
        if (this != &o) {
            Reset();
            h_ = o.h_;
            o.h_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    bool Valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    HANDLE Get() const { return h_; }
    void Reset();

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

enum class HidAccess { None, Read, ReadWrite };
HidHandle OpenHidCollection(const std::wstring& path, HidAccess access, bool overlapped);

// One feature request; a healthy receiver answers within a few milliseconds.
inline constexpr DWORD kFeatureTimeoutMs = 500;

enum class IoStatus { Ok, Timeout, Stopped, Error };

// One overlapped operation at a time, each bounded by an absolute deadline. A pending operation is
// always cancelled and completed before returning, so the caller's buffer is never written later.
class OverlappedIo {
public:
    explicit OverlappedIo(HANDLE stopEvent = nullptr);
    ~OverlappedIo();
    OverlappedIo(const OverlappedIo&) = delete;
    OverlappedIo& operator=(const OverlappedIo&) = delete;

    IoStatus Read(HANDLE h, uint8_t* buf, DWORD len, ULONGLONG deadline, DWORD& bytes);
    IoStatus Write(HANDLE h, const uint8_t* buf, DWORD len, ULONGLONG deadline);
    // IOCTL_HID_GET_FEATURE / IOCTL_HID_GET_INPUT_REPORT; buf[0] must hold the report ID.
    IoStatus GetReport(HANDLE h, DWORD ioctl, uint8_t* buf, DWORD len, ULONGLONG deadline, DWORD& bytes);
    // The same IOCTLs HidD_SetFeature / HidD_GetFeature send (identical bytes on the wire), but with a
    // deadline: the HidD_* calls wait for as long as the driver of a silent receiver likes.
    bool SetFeature(HANDLE h, const uint8_t* buf, DWORD len);
    bool GetFeature(HANDLE h, uint8_t* buf, DWORD len);

private:
    IoStatus Finish(HANDLE h, BOOL started, ULONGLONG deadline, DWORD& bytes);

    OVERLAPPED ov_{};
    HANDLE event_ = nullptr;
    HANDLE stopEvent_ = nullptr;
};

// Frame callback verdicts for DrainReports.
inline constexpr int kFrameSkip = 0;    // not useful, keep reading
inline constexpr int kFrameUseful = 1;  // useful (e.g. a passive status): drain the rest of the queue, no long wait
inline constexpr int kFrameFinal = 2;   // the awaited answer: stop now

// Reads every report already buffered by hidclass (a few milliseconds each). While no useful frame
// was seen and waitUntil is in the future, keeps waiting for one until that absolute deadline.
// Returns false when the device is gone.
bool DrainReports(HANDLE h, OverlappedIo& io, uint16_t inLen, ULONGLONG waitUntil, int maxFrames,
                  const std::function<int(const uint8_t*, size_t)>& onFrame);

// Sleep that wakes up on the stop event; false when stopped.
bool SleepOrStop(HANDLE stopEvent, DWORD ms);

} // namespace tamado::wireless
