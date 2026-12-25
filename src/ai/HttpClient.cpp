#include "ai/HttpClient.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <windows.h>
#include <winhttp.h>

#include "ai/AiQuotaLogic.h"
#include "app/AppInfo.h"
#include "app/I18n.h"

namespace tamado {

namespace {

constexpr size_t kMaxResponseBytes = 512 * 1024;

struct ScopedInternet {
    HINTERNET h = nullptr;
    ~ScopedInternet() {
        if (h) WinHttpCloseHandle(h);
    }
};

} // namespace

CancellableRequest::CancellableRequest(void* request, const std::atomic<bool>& stop) : request_(request), owned_(request) {
    if (!request) return;
    watcher_ = std::thread([this, &stop]() {
        std::unique_lock lock(mutex_);
        while (!cv_.wait_for(lock, std::chrono::milliseconds(100), [this]() { return finished_; })) {
            if (stop.load()) {
                CloseOnce();
                return;
            }
        }
    });
}

CancellableRequest::~CancellableRequest() {
    if (watcher_.joinable()) {
        {
            std::lock_guard lock(mutex_);
            finished_ = true;
        }
        cv_.notify_all();
        watcher_.join();
    }
    CloseOnce();
}

void CancellableRequest::CloseOnce() {
    if (void* h = owned_.exchange(nullptr)) WinHttpCloseHandle(static_cast<HINTERNET>(h));
}

const wchar_t* HttpUserAgent() {
    static const std::wstring agent = std::wstring(L"Tamado/") + kAppVersion;
    return agent.c_str();
}

HttpResponse HttpGetJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::atomic<bool>& stop,
    int timeoutMs) {
    HttpResponse resp;
    if (stop.load()) {
        resp.errorMessage = Tr("ai.http.stopped");
        return resp;
    }

    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        resp.errorMessage = Tr("ai.http.invalid_url");
        return resp;
    }

    if (IsBlockedAiHost(hostBuf)) {
        resp.errorMessage = Tr("ai.http.blocked_domain");
        return resp;
    }

    ScopedInternet session{WinHttpOpen(
        HttpUserAgent(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0)};
    if (!session.h) {
        resp.errorMessage = Tr("ai.http.open_error");
        return resp;
    }

    WinHttpSetTimeouts(session.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    ScopedInternet conn{WinHttpConnect(session.h, hostBuf, uc.nPort, 0)};
    if (!conn.h) {
        resp.errorMessage = Tr("ai.http.connect_error");
        return resp;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const CancellableRequest request(
        WinHttpOpenRequest(conn.h, L"GET", pathBuf, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags),
        stop);
    const HINTERNET req = static_cast<HINTERNET>(request.Get());
    if (!req) {
        resp.errorMessage = Tr("ai.http.request_error");
        return resp;
    }

    // WinHTTP follows redirects by itself and would hand the key to whatever host the answer names.
    const bool carriesKey = std::any_of(headers.begin(), headers.end(), [](const auto& h) {
        return _wcsicmp(h.first.c_str(), L"Authorization") == 0;
    });
    DWORD redirectPolicy = carriesKey ? WINHTTP_OPTION_REDIRECT_POLICY_NEVER
                                      : WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    for (const auto& [name, val] : headers) {
        std::wstring line = name + L": " + val;
        WinHttpAddRequestHeaders(
            req,
            line.c_str(),
            static_cast<DWORD>(line.size()),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        resp.errorMessage = Tr("ai.http.send_error");
        return resp;
    }

    if (!WinHttpReceiveResponse(req, nullptr)) {
        resp.errorMessage = stop.load() ? Tr("ai.http.stopped") : Tr("ai.http.no_response");
        return resp;
    }

    if (!carriesKey) {
        wchar_t finalUrl[2048]{};
        DWORD finalSize = sizeof(finalUrl);
        if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, finalUrl, &finalSize)) {
            URL_COMPONENTSW fc{};
            fc.dwStructSize = sizeof(fc);
            wchar_t finalHost[256]{};
            fc.lpszHostName = finalHost;
            fc.dwHostNameLength = static_cast<DWORD>(std::size(finalHost));
            if (!WinHttpCrackUrl(finalUrl, 0, 0, &fc) || IsBlockedAiHost(finalHost)) {
                resp.errorMessage = Tr("ai.http.blocked_redirect");
                return resp;
            }
        }
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(
        req,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &statusCode,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX);
    resp.statusCode = static_cast<int>(statusCode);

    wchar_t retryBuf[64]{};
    DWORD retrySize = sizeof(retryBuf);
    if (WinHttpQueryHeaders(
            req,
            WINHTTP_QUERY_RETRY_AFTER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            retryBuf,
            &retrySize,
            WINHTTP_NO_HEADER_INDEX)) {
        const int sec = _wtoi(retryBuf);
        if (sec > 0) {
            resp.retryAfterSec = std::clamp(sec, 1, 3600);
        }
    }

    std::string body;
    while (!stop.load()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) {
            break;
        }
        const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, kMaxResponseBytes - body.size()));
        if (toRead == 0) break;

        std::string chunk(toRead, '\0');
        DWORD readBytes = 0;
        if (!WinHttpReadData(req, chunk.data(), toRead, &readBytes) || readBytes == 0) {
            break;
        }
        body.append(chunk.data(), readBytes);
        if (body.size() >= kMaxResponseBytes) break;
    }

    resp.body = std::move(body);
    resp.ok = (resp.statusCode >= 200 && resp.statusCode < 300);
    if (stop.load()) {  // the handle was closed under us: the body may be cut short
        resp.ok = false;
        resp.errorMessage = Tr("ai.http.stopped");
    }
    return resp;
}

HttpResponse HttpPostJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& jsonBodyUtf8,
    const std::atomic<bool>& stop,
    int timeoutMs) {
    HttpResponse resp;
    if (stop.load()) {
        resp.errorMessage = Tr("ai.http.stopped");
        return resp;
    }

    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        resp.errorMessage = Tr("ai.http.invalid_url");
        return resp;
    }

    if (IsBlockedAiHost(hostBuf)) {
        resp.errorMessage = Tr("ai.http.blocked_domain");
        return resp;
    }

    ScopedInternet session{WinHttpOpen(
        HttpUserAgent(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0)};
    if (!session.h) {
        resp.errorMessage = Tr("ai.http.open_error");
        return resp;
    }

    WinHttpSetTimeouts(session.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    ScopedInternet conn{WinHttpConnect(session.h, hostBuf, uc.nPort, 0)};
    if (!conn.h) {
        resp.errorMessage = Tr("ai.http.connect_error");
        return resp;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const CancellableRequest request(
        WinHttpOpenRequest(conn.h, L"POST", pathBuf, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags),
        stop);
    const HINTERNET req = static_cast<HINTERNET>(request.Get());
    if (!req) {
        resp.errorMessage = Tr("ai.http.request_error");
        return resp;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool hasContentType = false;
    for (const auto& [name, val] : headers) {
        if (_wcsicmp(name.c_str(), L"Content-Type") == 0) hasContentType = true;
        std::wstring line = name + L": " + val;
        WinHttpAddRequestHeaders(
            req,
            line.c_str(),
            static_cast<DWORD>(line.size()),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!hasContentType) {
        constexpr wchar_t kCt[] = L"Content-Type: application/json; charset=utf-8";
        WinHttpAddRequestHeaders(req, kCt, static_cast<DWORD>(std::wcslen(kCt)),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    const DWORD bodyLen = static_cast<DWORD>(jsonBodyUtf8.size());
    void* bodyPtr = bodyLen > 0 ? const_cast<char*>(jsonBodyUtf8.data()) : WINHTTP_NO_REQUEST_DATA;
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, bodyPtr, bodyLen, bodyLen, 0)) {
        resp.errorMessage = Tr("ai.http.send_error");
        return resp;
    }

    if (!WinHttpReceiveResponse(req, nullptr)) {
        resp.errorMessage = stop.load() ? Tr("ai.http.stopped") : Tr("ai.http.no_response");
        return resp;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(
        req,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &statusCode,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX);
    resp.statusCode = static_cast<int>(statusCode);

    wchar_t retryBuf[64]{};
    DWORD retrySize = sizeof(retryBuf);
    if (WinHttpQueryHeaders(
            req,
            WINHTTP_QUERY_RETRY_AFTER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            retryBuf,
            &retrySize,
            WINHTTP_NO_HEADER_INDEX)) {
        const int sec = _wtoi(retryBuf);
        if (sec > 0) {
            resp.retryAfterSec = std::clamp(sec, 1, 3600);
        }
    }

    std::string body;
    while (!stop.load()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) {
            break;
        }
        const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, kMaxResponseBytes - body.size()));
        if (toRead == 0) break;

        std::string chunk(toRead, '\0');
        DWORD readBytes = 0;
        if (!WinHttpReadData(req, chunk.data(), toRead, &readBytes) || readBytes == 0) {
            break;
        }
        body.append(chunk.data(), readBytes);
        if (body.size() >= kMaxResponseBytes) break;
    }

    resp.body = std::move(body);
    resp.ok = (resp.statusCode >= 200 && resp.statusCode < 300);
    if (stop.load()) {
        resp.ok = false;
        resp.errorMessage = Tr("ai.http.stopped");
    }
    return resp;
}

} // namespace tamado
