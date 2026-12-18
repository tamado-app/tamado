#pragma once

#include <atomic>
#include <string>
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

HttpResponse HttpGetJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::atomic<bool>& stop,
    int timeoutMs = 10000);

} // namespace tamado
