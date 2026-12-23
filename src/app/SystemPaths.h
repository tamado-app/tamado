#pragma once

// Windows programs and DLLs are taken from System32 by full path. CreateProcessW without a path,
// LoadLibraryW and SearchPathW all look into the application folder first, so a file planted next to a
// portable copy in Downloads would run instead of the system one. Header-only: the installer uses it too.

#include <windows.h>

#include <string>

namespace tamado {

inline std::wstring SystemDirectory() {
    wchar_t buf[MAX_PATH]{};
    const UINT len = GetSystemDirectoryW(buf, MAX_PATH);
    return (len > 0 && len < MAX_PATH) ? std::wstring(buf, len) : std::wstring(L"C:\\Windows\\System32");
}

// `relative`: "cmd.exe", "WindowsPowerShell\\v1.0\\powershell.exe".
inline std::wstring SystemToolPath(const wchar_t* relative) {
    return SystemDirectory() + L"\\" + relative;
}

inline HMODULE LoadSystemDll(const wchar_t* name) {
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

// Looks a program up in the absolute folders of `pathEnv` only (never in the application folder or the
// current directory). Windows PATH often ends with ';' or contains ';;' / '.', and SearchPathW treats
// empty segments as the current directory.
inline std::wstring FindOnPathIn(const std::wstring& pathEnv, const wchar_t* fileName) {
    if (!fileName || !*fileName) return {};
    size_t pos = 0;
    while (pos <= pathEnv.size()) {
        const size_t sep = pathEnv.find(L';', pos);
        const size_t end = (sep == std::wstring::npos) ? pathEnv.size() : sep;
        std::wstring dir = pathEnv.substr(pos, end - pos);
        pos = (sep == std::wstring::npos) ? pathEnv.size() + 1 : sep + 1;

        while (!dir.empty() && (dir.front() == L' ' || dir.front() == L'\t')) dir.erase(dir.begin());
        while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'\t')) dir.pop_back();
        if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"') {
            dir = dir.substr(1, dir.size() - 2);
        }

        const bool isDriveRooted = dir.size() >= 3 &&
            ((dir[0] >= L'A' && dir[0] <= L'Z') || (dir[0] >= L'a' && dir[0] <= L'z')) &&
            dir[1] == L':' && (dir[2] == L'\\' || dir[2] == L'/');
        const bool isUnc = dir.size() >= 2 && dir[0] == L'\\' && dir[1] == L'\\';
        if (!isDriveRooted && !isUnc) continue;

        while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
        const std::wstring candidate =
            (dir.back() == L'\\' || dir.back() == L'/') ? (dir + fileName) : (dir + L"\\" + fileName);
        const DWORD attrs = GetFileAttributesW(candidate.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            return candidate;
        }
    }
    return {};
}

// Looks a program up in the PATH folders only (not in the application folder or the current directory).
inline std::wstring FindOnPath(const wchar_t* fileName) {
    const DWORD need = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (need == 0) return {};
    std::wstring path(need, L'\0');
    const DWORD got = GetEnvironmentVariableW(L"PATH", path.data(), need);
    if (got == 0 || got >= need) return {};
    path.resize(got);
    return FindOnPathIn(path, fileName);
}

} // namespace tamado
