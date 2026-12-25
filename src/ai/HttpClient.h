#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace tamado {

struct HttpResponse {
    bool ok = false;
    int statusCode = 0;
    int retryAfterSec = 0;
    std::string body;
    std::wstring errorMessage;
};

// Owns a WinHTTP request handle. A synchronous WinHTTP call can block for many seconds; closing the handle
// from another thread ends it at once, so a stop request never waits for the network timeout.
class CancellableRequest {
public:
    CancellableRequest(void* request, const std::atomic<bool>& stop);
    ~CancellableRequest();
    CancellableRequest(const CancellableRequest&) = delete;
    CancellableRequest& operator=(const CancellableRequest&) = delete;
    void* Get() const { return request_; }

private:
    void CloseOnce();

    void* const request_;
    std::atomic<void*> owned_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool finished_ = false;
    std::thread watcher_;
};

// L"Tamado/<version>" for the User-Agent header.
const wchar_t* HttpUserAgent();

// A request that carries a key ("Authorization") never follows redirects; for the others the final
// address is checked against the blocked domains again.
HttpResponse HttpGetJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::atomic<bool>& stop,
    int timeoutMs = 10000);

// JSON POST helper (never follows redirects, enforces blocked-domain list, cancellable via stop).
HttpResponse HttpPostJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& jsonBodyUtf8,
    const std::atomic<bool>& stop,
    int timeoutMs = 10000);

} // namespace tamado
