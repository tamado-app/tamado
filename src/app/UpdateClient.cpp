#include "app/UpdateClient.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <sstream>
#include <vector>
#include <windows.h>
#include <winhttp.h>

#include "ai/AiQuotaLogic.h"
#include "ai/HttpClient.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/InstallLogic.h"
#include "app/SystemPaths.h"

namespace tamado {

namespace {

constexpr uint64_t kMaxDownloadBytes = 64ULL * 1024ULL * 1024ULL;

struct ScopedWinHttp {
    HINTERNET h = nullptr;
    ~ScopedWinHttp() {
        if (h) WinHttpCloseHandle(h);
    }
};

std::wstring GetUpdateTempDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, buf);
    if (len == 0 || len >= MAX_PATH) return {};
    std::wstring dir = std::wstring(buf) + L"TamadoUpdate";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring SanitizeFileName(const std::wstring& name) {
    std::wstring clean;
    clean.reserve(name.size());
    for (wchar_t c : name) {
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
            (c >= L'0' && c <= L'9') || c == L'.' || c == L'-' || c == L'_') {
            clean.push_back(c);
        }
    }
    return clean;
}

// The script creates the flag with its first line. A policy that forbids scripts (AppLocker, execution
// policy) shows up here, while Tamado still runs, and not after it has closed itself.
bool WaitForScriptStart(HANDLE process, const std::wstring& flag, const std::atomic<bool>& stop) {
    for (int i = 0; i < 150 && !stop.load(); ++i) {
        if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        if (WaitForSingleObject(process, 100) == WAIT_OBJECT_0) {
            return GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES;
        }
    }
    return false;
}

} // namespace

UpdateState CheckForUpdatesOnline(bool portableMode, const std::atomic<bool>& stop) {
    UpdateState st;
    st.checkedAtUnix = static_cast<int64_t>(std::time(nullptr));

    const HttpResponse resp = HttpGetJson(
        kReleasesApiUrl,
        {
            {L"Accept", L"application/vnd.github+json"},
            {L"X-GitHub-Api-Version", L"2022-11-28"}
        },
        stop,
        12000);

    if (stop.load()) {
        st.status = UpdateStatus::Idle;
        return st;
    }

    if (resp.statusCode == 404) {
        st.status = UpdateStatus::UpToDate;
        st.message = std::wstring(L"Релизы ещё не опубликованы (установлена v") + kAppVersion + L")";
        return st;
    }

    if (!resp.ok) {
        st.status = UpdateStatus::Error;
        st.message = resp.errorMessage.empty()
            ? (L"Не удалось проверить обновления (HTTP " + std::to_wstring(resp.statusCode) + L")")
            : resp.errorMessage;
        return st;
    }

    ReleaseInfo info;
    if (!ParseGitHubReleaseJson(resp.body, portableMode, info)) {
        st.status = UpdateStatus::Error;
        st.message = L"Не удалось разобрать ответ GitHub Releases";
        return st;
    }

    st.release = info;
    if (IsVersionNewer(info.version, kAppVersionUtf8)) {
        st.status = UpdateStatus::Available;
        st.message = L"Доступна новая версия v" + Utf8ToWide(info.version);
    } else {
        st.status = UpdateStatus::UpToDate;
        st.message = std::wstring(L"У вас актуальная версия (v") + kAppVersion + L")";
    }
    return st;
}

bool DownloadFileWithProgress(
    const std::wstring& url,
    const std::wstring& destPath,
    const std::atomic<bool>& stop,
    const std::function<void(int)>& onProgress,
    std::wstring& outError) {
    outError.clear();
    if (!IsTrustedUpdateUrl(url)) {
        outError = L"Недопустимый адрес загрузки обновления";
        return false;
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
        outError = L"Некорректный URL загрузки";
        return false;
    }

    ScopedWinHttp session{WinHttpOpen(
        HttpUserAgent(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0)};
    if (!session.h) {
        outError = L"Ошибка инициализации WinHTTP";
        return false;
    }
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);

    ScopedWinHttp conn{WinHttpConnect(session.h, hostBuf, uc.nPort, 0)};
    if (!conn.h) {
        outError = L"Не удалось подключиться к серверу загрузки";
        return false;
    }

    const CancellableRequest request(
        WinHttpOpenRequest(conn.h, L"GET", pathBuf, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                           WINHTTP_FLAG_SECURE),
        stop);
    const HINTERNET req = static_cast<HINTERNET>(request.Get());
    if (!req) {
        outError = L"Ошибка создания запроса загрузки";
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        outError = L"Ошибка при скачивании файла обновления";
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (statusCode < 200 || statusCode >= 300) {
        outError = L"Сервер вернул код " + std::to_wstring(statusCode);
        return false;
    }

    // Verify final redirected URL is still trusted HTTPS on GitHub hosts.
    wchar_t finalUrlBuf[2048]{};
    DWORD finalUrlSize = sizeof(finalUrlBuf);
    if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, finalUrlBuf, &finalUrlSize)) {
        if (!IsTrustedUpdateUrl(finalUrlBuf)) {
            outError = L"Перенаправление на недоверенный адрес заблокировано";
            return false;
        }
    }

    uint64_t totalLength = 0;
    wchar_t lenBuf[64]{};
    DWORD lenSize = sizeof(lenBuf);
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, lenBuf, &lenSize, WINHTTP_NO_HEADER_INDEX)) {
        totalLength = _wcstoui64(lenBuf, nullptr, 10);
        if (totalLength > kMaxDownloadBytes) {
            outError = L"Файл обновления превышает допустимый размер";
            return false;
        }
    }

    const std::wstring tempPath = destPath + L".part";
    HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        outError = L"Не удалось создать временный файл обновления";
        return false;
    }

    uint64_t downloaded = 0;
    int lastPct = -1;
    std::vector<uint8_t> buf(65536);
    bool ok = true;
    while (!stop.load()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) {
            ok = false;
            outError = L"Обрыв соединения при скачивании";
            break;
        }
        if (avail == 0) break;

        DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(avail, buf.size()));
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), toRead, &got)) {
            ok = false;
            outError = L"Ошибка чтения данных обновления";
            break;
        }
        if (got == 0) break;
        if (downloaded + got > kMaxDownloadBytes) {
            ok = false;
            outError = L"Превышен лимит размера обновления";
            break;
        }

        DWORD written = 0;
        if (!WriteFile(file, buf.data(), got, &written, nullptr) || written != got) {
            ok = false;
            outError = L"Ошибка записи файла на диск";
            break;
        }
        downloaded += got;
        if (totalLength > 0 && onProgress) {
            const int pct = static_cast<int>(std::clamp<uint64_t>((downloaded * 100ULL) / totalLength, 0ULL, 100ULL));
            if (pct != lastPct) {
                lastPct = pct;
                onProgress(pct);
            }
        }
    }

    CloseHandle(file);
    if (stop.load()) {
        DeleteFileW(tempPath.c_str());
        outError = L"Загрузка отменена";
        return false;
    }
    if (!ok || downloaded == 0) {
        DeleteFileW(tempPath.c_str());
        if (outError.empty()) outError = L"Пустой файл обновления";
        return false;
    }
    if (!MoveFileExW(tempPath.c_str(), destPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath.c_str());
        outError = L"Не удалось сохранить файл обновления";
        return false;
    }
    if (onProgress) onProgress(100);
    return true;
}

bool DownloadVerifyAndApplyUpdate(
    const ReleaseInfo& info,
    bool portableMode,
    DWORD currentPid,
    const std::wstring& currentExePath,
    const std::atomic<bool>& stop,
    const std::function<void(int, const std::wstring&)>& onProgress,
    std::wstring& outError) {
    outError.clear();
    if (info.assetDownloadUrl.empty() || info.assetName.empty()) {
        outError = L"В релизе не найден подходящий файл для вашей версии";
        return false;
    }
    if (info.checksumsUrl.empty() || !IsTrustedUpdateUrl(info.checksumsUrl)) {
        outError = L"В релизе отсутствует файл контрольных сумм SHA256SUMS.txt";
        return false;
    }

    if (onProgress) onProgress(5, L"Загрузка контрольных сумм SHA-256…");
    const HttpResponse sumsResp = HttpGetJson(info.checksumsUrl, {}, stop, 15000);
    if (!sumsResp.ok || sumsResp.body.empty()) {
        outError = L"Не удалось загрузить SHA256SUMS.txt";
        return false;
    }

    std::string expectedSha;
    if (!FindSha256InSumsFile(sumsResp.body, WideToUtf8(info.assetName), expectedSha)) {
        outError = L"Файл обновления не найден в SHA256SUMS.txt";
        return false;
    }

    const std::wstring tempDir = GetUpdateTempDir();
    const std::wstring safeName = SanitizeFileName(info.assetName);
    if (tempDir.empty() || safeName.empty()) {
        outError = L"Не удалось подготовить временную папку";
        return false;
    }
    const std::wstring destFile = tempDir + L"\\" + safeName;

    if (onProgress) onProgress(10, L"Скачивание обновления…");
    if (!DownloadFileWithProgress(
            info.assetDownloadUrl,
            destFile,
            stop,
            [&](int pct) {
                if (onProgress) {
                    const int mapped = 10 + (pct * 75) / 100;
                    onProgress(mapped, L"Скачивание обновления (" + std::to_wstring(pct) + L"%)…");
                }
            },
            outError)) {
        return false;
    }

    if (onProgress) onProgress(90, L"Проверка контрольной суммы SHA-256…");
    std::string actualSha;
    if (!ComputeFileSha256Hex(destFile, actualSha) || actualSha != expectedSha) {
        DeleteFileW(destFile.c_str());
        outError = L"Ошибка проверки SHA-256: обновление отменено";
        return false;
    }

    if (onProgress) onProgress(96, L"Подготовка перезапуска…");

    if (info.assetIsInstaller && !portableMode) {
        // v1.1+: the updated copy names its own folder, so the installer never creates a second one.
        std::wstring cmdLine = QuoteArg(destFile) + L" --silent --wait-pid " + std::to_wstring(currentPid) + L" --relaunch";
        if (const std::wstring dir = DirOf(currentExePath); !dir.empty()) cmdLine += L" --install-dir " + QuoteArg(dir);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(destFile.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                            0, nullptr, tempDir.c_str(), &si, &pi)) {
            outError = L"Не удалось запустить установщик обновления";
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }

    // Portable (or zip fallback) update: extract Tamado.exe in hidden PowerShell helper,
    // wait for current process to exit, replace executable atomically, preserve data/, relaunch.
    const std::wstring scriptPath = tempDir + L"\\apply_portable_update.ps1";
    PortableUpdateScript script;
    script.pid = currentPid;
    script.zipPath = destFile;
    script.targetExe = currentExePath;
    script.workDir = tempDir;
    script.startedFlag = tempDir + L"\\update-started.flag";
    script.logPath = UpdateLogPath(GetAppDataDir());
    const std::wstring ps = BuildPortableUpdateScript(script);
    DeleteFileW(script.startedFlag.c_str());

    {
        const std::string utf8Script = "\xEF\xBB\xBF" + WideToUtf8(ps);
        std::ofstream ofs(scriptPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            outError = L"Не удалось создать сценарий обновления";
            return false;
        }
        ofs.write(utf8Script.data(), static_cast<std::streamsize>(utf8Script.size()));
    }

    const std::wstring psExe = SystemToolPath(L"WindowsPowerShell\\v1.0\\powershell.exe");
    std::wstring cmdLine = QuoteArg(psExe) +
        L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
        scriptPath + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(psExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, tempDir.c_str(), &si, &pi)) {
        outError = L"Не удалось запустить обновление портативной версии";
        return false;
    }
    CloseHandle(pi.hThread);
    const bool started = WaitForScriptStart(pi.hProcess, script.startedFlag, stop);
    if (!started) TerminateProcess(pi.hProcess, 1);  // a late start must not touch a running Tamado
    CloseHandle(pi.hProcess);
    if (!started) {
        outError = L"Windows не разрешила запустить обновление портативной версии";
        return false;
    }
    return true;
}

} // namespace tamado
