#pragma once

namespace tamado {

inline constexpr wchar_t kAppName[] = L"Tamado";
inline constexpr wchar_t kAppDescription[] = L"Tamado — Windows 11 Taskbar Capsule";
inline constexpr wchar_t kAppVersion[] = L"1.3.1";
inline constexpr char kAppVersionUtf8[] = "1.3.1";

inline constexpr wchar_t kGitHubRepo[] = L"tamado-app/tamado";
inline constexpr char kGitHubRepoUtf8[] = "tamado-app/tamado";
inline constexpr wchar_t kGitHubUrl[] = L"https://github.com/tamado-app/tamado";
inline constexpr wchar_t kPrivacyUrl[] = L"https://github.com/tamado-app/tamado/blob/main/PRIVACY.md";
inline constexpr wchar_t kSupportUrl[] = L"https://github.com/tamado-app/tamado#support";
inline constexpr wchar_t kReleasesPageUrl[] = L"https://github.com/tamado-app/tamado/releases";
inline constexpr wchar_t kReleasesApiUrl[] = L"https://api.github.com/repos/tamado-app/tamado/releases/latest";
inline constexpr wchar_t kDefaultHwCollectorUrl[] = L"https://tamado-hw-collector.tamado-app.workers.dev";
inline constexpr wchar_t kCoreTempUrl[] = L"https://www.alcpu.com/CoreTemp/";
inline constexpr wchar_t kLibreHardwareMonitorUrl[] = L"https://github.com/LibreHardwareMonitor/LibreHardwareMonitor/releases";

inline constexpr wchar_t kPortableMarkerFile[] = L"tamado.portable";
inline constexpr wchar_t kPortableMarkerAltFile[] = L"portable.flag";

inline constexpr wchar_t kSingleInstanceMutex[] = L"Local\\Tamado_SingleInstance_v1";
inline constexpr wchar_t kControllerWindowClass[] = L"Tamado_ControllerWindow";

inline constexpr wchar_t kUninstallRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Tamado";
inline constexpr wchar_t kPolicyRegKey[] = L"Software\\Policies\\Tamado";

} // namespace tamado
