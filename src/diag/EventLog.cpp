#include "diag/EventLog.h"

#include <algorithm>
#include <cstdio>
#include <windows.h>

namespace tamado::diag {

namespace {

std::wstring CleanSingleLine(std::wstring_view src, size_t maxLen) {
    std::wstring out;
    out.reserve(std::min(src.size(), maxLen));
    for (wchar_t ch : src) {
        if (out.size() >= maxLen) break;
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            out.push_back(L' ');
        } else if (ch >= 0x20) {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring FormatLocalTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
               st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

} // namespace

EventLog::EventLog(size_t capacity)
    : capacity_(std::max<size_t>(1, capacity)), ring_(capacity_) {}

void EventLog::Record(std::wstring_view category, std::wstring_view message) {
    const std::wstring cat = CleanSingleLine(category, kMaxCategoryChars);
    const std::wstring msg = CleanSingleLine(message, kMaxMessageChars);
    const std::wstring ts = FormatLocalTimestamp();

    std::wstring line;
    line.reserve(ts.size() + cat.size() + msg.size() + 6);
    line += ts;
    line += L" [";
    line += cat.empty() ? L"app" : cat;
    line += L"] ";
    line += msg;

    std::lock_guard<std::mutex> lock(mutex_);
    ++total_;
    ring_[writePos_] = Entry{total_, std::move(line)};
    writePos_ = (writePos_ + 1) % capacity_;
    if (count_ < capacity_) ++count_;
}

std::vector<std::wstring> EventLog::SnapshotLines() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::wstring> out;
    out.reserve(count_);
    if (count_ == 0) return out;
    const size_t start = (count_ == capacity_) ? writePos_ : 0;
    for (size_t i = 0; i < count_; ++i) {
        const size_t idx = (start + i) % capacity_;
        out.push_back(ring_[idx].line);
    }
    return out;
}

std::wstring EventLog::FormatSanitized(const DiagPrivacyContext& ctx) const {
    const auto lines = SnapshotLines();
    std::wstring out;
    if (lines.empty()) {
        out = L"# Tamado events.log (empty)\n";
        return out;
    }
    const uint64_t total = TotalRecorded();
    out.reserve(lines.size() * 96 + 96);
    out += L"# Tamado events.log (last " + std::to_wstring(lines.size()) +
           L" of " + std::to_wstring(total) + L" events, sanitized)\n";
    for (const auto& line : lines) {
        out += SanitizeDiagText(line, ctx);
        out.push_back(L'\n');
    }
    return out;
}

size_t EventLog::Size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}

uint64_t EventLog::TotalRecorded() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_;
}

void EventLog::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : ring_) e = {};
    writePos_ = 0;
    count_ = 0;
    total_ = 0;
}

EventLog& GlobalEventLog() {
    static EventLog instance(EventLog::kDefaultCapacity);
    return instance;
}

void LogEvent(std::wstring_view category, std::wstring_view message) {
    GlobalEventLog().Record(category, message);
}

} // namespace tamado::diag
