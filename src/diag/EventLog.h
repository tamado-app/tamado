#pragma once

// Lightweight in-memory ring buffer of key application events (~30 KB max, zero disk I/O).
// Exported as sanitized `events.log` inside the diagnostics zip when the user clicks
// "Collect diagnostics". Safe to call from any thread.

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "diag/DiagSanitize.h"

namespace tamado::diag {

class EventLog {
public:
    static constexpr size_t kDefaultCapacity = 256;
    static constexpr size_t kMaxCategoryChars = 24;
    static constexpr size_t kMaxMessageChars = 240;

    explicit EventLog(size_t capacity = kDefaultCapacity);

    void Record(std::wstring_view category, std::wstring_view message);
    std::vector<std::wstring> SnapshotLines() const;
    std::wstring FormatSanitized(const DiagPrivacyContext& ctx) const;

    size_t Capacity() const { return capacity_; }
    size_t Size() const;
    uint64_t TotalRecorded() const;
    void Clear();

private:
    struct Entry {
        uint64_t seq = 0;
        std::wstring line;
    };

    size_t capacity_ = kDefaultCapacity;
    mutable std::mutex mutex_;
    std::vector<Entry> ring_;
    size_t writePos_ = 0;
    size_t count_ = 0;
    uint64_t total_ = 0;
};

EventLog& GlobalEventLog();
void LogEvent(std::wstring_view category, std::wstring_view message);

} // namespace tamado::diag
