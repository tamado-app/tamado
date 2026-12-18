#include "ai/HttpClient.h"

#include <algorithm>
#include <cstdlib>
#include <windows.h>
#include <winhttp.h>

#include "ai/AiQuotaLogic.h"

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

HttpResponse HttpGetJson(
    const std::wstring& url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::atomic<bool>& stop,
    int timeoutMs) {
    HttpResponse resp;
    if (stop.load()) {
        resp.errorMessage = L"Остановлено";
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
        resp.errorMessage = L"Некорректный URL";
        return resp;
    }

    if (IsBlockedAiHost(hostBuf)) {
        resp.errorMessage = L"Домен заблокирован политикой безопасности";
        return resp;
    }

    ScopedInternet session{WinHttpOpen(
        L"Tamado/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0)};
    if (!session.h) {
        resp.errorMessage = L"Ошибка WinHttpOpen";
        return resp;
    }

    WinHttpSetTimeouts(session.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    ScopedInternet conn{WinHttpConnect(session.h, hostBuf, uc.nPort, 0)};
    if (!conn.h) {
        resp.errorMessage = L"Не удалось подключиться";
        return resp;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    ScopedInternet req{WinHttpOpenRequest(
        conn.h,
        L"GET",
        pathBuf,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        flags)};
    if (!req.h) {
        resp.errorMessage = L"Ошибка создания запроса";
        return resp;
    }

    for (const auto& [name, val] : headers) {
        std::wstring line = name + L": " + val;
        WinHttpAddRequestHeaders(
            req.h,
            line.c_str(),
            static_cast<DWORD>(line.size()),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        resp.errorMessage = L"Ошибка отправки запроса";
        return resp;
    }

    if (!WinHttpReceiveResponse(req.h, nullptr)) {
        resp.errorMessage = L"Нет ответа от сервера";
        return resp;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(
        req.h,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &statusCode,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX);
    resp.statusCode = static_cast<int>(statusCode);

    wchar_t retryBuf[64]{};
    DWORD retrySize = sizeof(retryBuf);
    if (WinHttpQueryHeaders(
            req.h,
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
        if (!WinHttpQueryDataAvailable(req.h, &avail) || avail == 0) {
            break;
        }
        const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, kMaxResponseBytes - body.size()));
        if (toRead == 0) break;

        std::string chunk(toRead, '\0');
        DWORD readBytes = 0;
        if (!WinHttpReadData(req.h, chunk.data(), toRead, &readBytes) || readBytes == 0) {
            break;
        }
        body.append(chunk.data(), readBytes);
        if (body.size() >= kMaxResponseBytes) break;
    }

    resp.body = std::move(body);
    resp.ok = (resp.statusCode >= 200 && resp.statusCode < 300);
    return resp;
}

} // namespace tamado
