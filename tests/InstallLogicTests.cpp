// Installer, updater and uninstall logic (audit К2, К5, С7, С10, И2). The scripts run for real, in a
// temporary folder, with harmless stand-ins for Tamado.exe.
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>

#include "app/InstallLogic.h"
#include "app/SystemPaths.h"
#include "diag/DiagSanitize.h"

namespace {

using namespace tamado;
namespace fs = std::filesystem;

std::atomic<int> g_failures{0};

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

std::string ReadAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void WriteAll(const fs::path& p, const std::string& data) {
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(data.data(), static_cast<std::streamsize>(data.size()));
}

fs::path MakeTempDir(const wchar_t* name) {
    const fs::path dir = fs::temp_directory_path() / (std::wstring(L"tamado-") + name + L"-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

PROCESS_INFORMATION Start(const std::wstring& exe, std::wstring cmd) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, SystemDirectory().c_str(), &si, &pi)) return {};
    CloseHandle(pi.hThread);
    return pi;
}

bool WaitAndClose(PROCESS_INFORMATION& pi, DWORD ms) {
    const bool done = pi.hProcess && WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0;
    if (pi.hProcess) CloseHandle(pi.hProcess);
    pi = {};
    return done;
}

void TestInstallDir() {
    InstallDirCandidates c;
    c.defaultDir = L"C:\\Users\\x\\AppData\\Local\\Tamado";
    Expect(ChooseInstallDir(c) == c.defaultDir, "Clean PC: the default folder");
    c.registeredDir = L"D:\\Apps\\Tamado\\";
    Expect(ChooseInstallDir(c) == c.defaultDir, "A registered folder without Tamado.exe is ignored");
    c.registeredHasExe = true;
    Expect(ChooseInstallDir(c) == L"D:\\Apps\\Tamado", "Registered folder of the previous install");
    c.runningExe = L"E:\\Tools\\tamado.EXE";
    Expect(ChooseInstallDir(c) == L"E:\\Tools", "v1.0 update: the folder of the running copy wins");
    c.runningExe = L"E:\\Tools\\other.exe";
    Expect(ChooseInstallDir(c) == L"D:\\Apps\\Tamado", "A reused PID of another program is ignored");
    c.explicitDir = L"F:\\X\\";
    Expect(ChooseInstallDir(c) == L"F:\\X", "--install-dir wins over everything");

    Expect(DecideAutoStart(true, false, true, true) == AutoStartChange::Write, "Silent: an existing entry follows the exe");
    Expect(DecideAutoStart(true, false, false, true) == AutoStartChange::None, "Silent: autostart stays off");
    Expect(DecideAutoStart(false, false, true, true) == AutoStartChange::Remove, "Unchecked box removes the old entry");
    Expect(DecideAutoStart(false, true, false, true) == AutoStartChange::Write, "Checked box writes the entry");
    Expect(DecideAutoStart(false, false, true, false) == AutoStartChange::None && DecideAutoStart(true, true, true, false) == AutoStartChange::None,
           "Smoke test never touches the registry");

    Expect(QuoteArg(L"D:\\") == L"\"D:\\\\\"" && QuoteArg(L"C:\\a b") == L"\"C:\\a b\"", "Quoting keeps a root folder intact");
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW((L"x.exe --install-dir " + QuoteArg(L"D:\\") + L" --silent").c_str(), &argc);
    Expect(argv && argc == 4 && std::wstring(argv[2]) == L"D:\\", "Quoted root folder survives CommandLineToArgvW");
    if (argv) LocalFree(argv);
    Expect(DirOf(L"D:\\Tamado.exe") == L"D:\\" && SamePath(L"c:\\apps\\Tamado\\", L"C:\\Apps\\tamado"), "Path helpers");
}

// A copy of ping.exe called Tamado.exe plays the hung process: it keeps running for a long time.
void TestProcessAndReplace() {
    const fs::path dir = MakeTempDir(L"replace");
    const fs::path exe = dir / L"Tamado.exe";
    fs::copy_file(SystemToolPath(L"PING.EXE"), exe);
    auto pi = Start(exe.wstring(), QuoteArg(exe.wstring()) + L" -n 60 127.0.0.1");
    Expect(pi.hProcess != nullptr, "Stand-in Tamado.exe runs");

    WriteAll(dir / L"new.exe", "new version");
    Expect(ReplaceExe((dir / L"new.exe").wstring(), exe.wstring(), 2, 50), "A running exe is moved aside and replaced");
    Expect(ReadAll(exe) == "new version" && fs::exists(dir / L"Tamado.exe.old"), "New exe in place, the old one waits for removal");

    {
        const TamadoProcess hung = TamadoProcess::FromPid(pi.dwProcessId);
        Expect(static_cast<bool>(hung), "Process opened by PID");
        // The image was renamed to Tamado.exe.old, which is not Tamado.exe any more: never terminated.
        Expect(!hung.WaitOrTerminate(50), "Only Tamado.exe may be terminated");
    }
    TerminateProcess(pi.hProcess, 0);
    WaitAndClose(pi, 3000);

    const fs::path exe2 = dir / L"b" / L"Tamado.exe";
    fs::create_directories(exe2.parent_path());
    fs::copy_file(SystemToolPath(L"PING.EXE"), exe2);
    auto pi2 = Start(exe2.wstring(), QuoteArg(exe2.wstring()) + L" -n 60 127.0.0.1");
    const TamadoProcess hung2 = TamadoProcess::FromPid(pi2.dwProcessId);
    Expect(SamePath(hung2.Path(), exe2.wstring()), "Image path of the running copy");
    Expect(hung2.WaitOrTerminate(100), "A hung Tamado.exe is ended after the wait");
    WaitAndClose(pi2, 3000);
    fs::remove_all(dir);
}

void TestUninstallCleanup() {
    const fs::path dir = MakeTempDir(L"uninstall");
    // Own program folder + data folder; the exe is locked for a while, like by the uninstalling process.
    const fs::path prog = dir / L"My Apps & Co" / L"Tamado", data = dir / L"data";
    fs::create_directories(prog);
    fs::create_directories(data / L"logs");
    WriteAll(prog / L"Tamado.exe", "exe");
    WriteAll(prog / L"Tamado.exe.old", "old");
    WriteAll(data / L"config.json", "{}");
    WriteAll(data / L"logs" / L"update.log", "x");
    HANDLE lock = CreateFileW((prog / L"Tamado.exe").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    auto pi = Start(SystemToolPath(L"cmd.exe"), BuildUninstallCleanupCommand((prog / L"Tamado.exe").wstring(), prog.wstring(), data.wstring(), false));
    Sleep(700);
    Expect(fs::exists(prog / L"Tamado.exe"), "Clean-up waits while the exe is locked");
    CloseHandle(lock);
    Expect(WaitAndClose(pi, 15000), "Clean-up ends by itself");
    Expect(!fs::exists(prog), "Uninstall removes the exe and its empty folder");
    Expect(fs::exists(data / L"config.json") && !fs::exists(data / L"logs"), "Settings are kept unless asked, logs are removed");

    fs::create_directories(prog);
    WriteAll(prog / L"Tamado.exe", "exe");
    WriteAll(prog / L"notes.txt", "user file");
    pi = Start(SystemToolPath(L"cmd.exe"), BuildUninstallCleanupCommand((prog / L"Tamado.exe").wstring(), prog.wstring(), data.wstring(), true));
    Expect(WaitAndClose(pi, 15000), "Second clean-up ends");
    Expect(!fs::exists(data) && !fs::exists(prog / L"Tamado.exe") && fs::exists(prog / L"notes.txt"),
           "Settings removed on request, a foreign file in the program folder survives");
    fs::remove_all(dir);
}

bool RunUpdateScript(const PortableUpdateScript& p, const fs::path& scriptPath) {
    WriteAll(scriptPath, "\xEF\xBB\xBF" + [&] {
        const std::wstring w = BuildPortableUpdateScript(p);
        std::string s(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), static_cast<int>(s.size()), nullptr, nullptr);
        return s;
    }());
    const std::wstring ps = SystemToolPath(L"WindowsPowerShell\\v1.0\\powershell.exe");
    auto pi = Start(ps, QuoteArg(ps) + L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " + QuoteArg(scriptPath.wstring()));
    return WaitAndClose(pi, 40000);
}

// `rundll32.exe` without arguments exits at once and shows nothing: the stand-in for the relaunched exe.
enum class Case { Normal, BrokenZip, LockedExe, HungTamado };
void TestPortableUpdate(Case kind) {
    static constexpr const char* kNames[] = {"normal", "broken zip", "locked exe", "hung Tamado"};
    const std::string name = kNames[static_cast<int>(kind)];
    const bool brokenZip = kind == Case::BrokenZip;
    const bool running = kind == Case::LockedExe || kind == Case::HungTamado;
    const fs::path dir = MakeTempDir((L"upd" + std::to_wstring(static_cast<int>(kind))).c_str());
    const fs::path app = dir / L"it's app", work = dir / L"work";
    fs::create_directories(app);
    fs::create_directories(work);
    const std::string stub = ReadAll(SystemToolPath(L"rundll32.exe"));
    const std::string payload = stub + "new";  // still a valid exe
    if (running) fs::copy_file(SystemToolPath(L"PING.EXE"), app / L"Tamado.exe");  // a real running exe locks its file
    else WriteAll(app / L"Tamado.exe", stub);
    WriteAll(work / L"u.zip", brokenZip ? std::string("not a zip") : diag::BuildStoredZip({{"Tamado/Tamado.exe", payload}}, 0, 0x5A21));

    PortableUpdateScript p;
    p.pid = 0x7FFFFFF0;  // no such process
    p.zipPath = (work / L"u.zip").wstring();
    p.targetExe = (app / L"Tamado.exe").wstring();
    p.workDir = work.wstring();
    p.startedFlag = (work / L"started.flag").wstring();
    p.logPath = UpdateLogPath((app / L"data").wstring());
    p.replaceAttempts = 2;
    p.waitSeconds = 1;
    PROCESS_INFORMATION proc{};
    if (running) proc = Start(p.targetExe, QuoteArg(p.targetExe) + L" -n 60 127.0.0.1");
    if (kind == Case::HungTamado) p.pid = proc.dwProcessId;  // else: a second copy the script knows nothing about
    Expect(RunUpdateScript(p, work / L"apply.ps1"), "Portable update script ends (" + name + ")");
    if (running) {
        const bool alive = WaitForSingleObject(proc.hProcess, 0) == WAIT_TIMEOUT;
        Expect(alive == (kind == Case::LockedExe), "Only the Tamado being updated is ended (" + name + ")");
        TerminateProcess(proc.hProcess, 0);
        WaitAndClose(proc, 3000);
    }
    Expect(fs::exists(work / L"started.flag"), "Script reports its start (" + name + ")");
    Expect(ReadAll(app / L"Tamado.exe") == (brokenZip ? stub : payload), "Right exe after the update (" + name + ")");
    Expect(!fs::exists(app / L"Tamado.exe.new"), "No temporary exe left (" + name + ")");

    const std::string log = ReadAll(p.logPath);
    std::wstring message;
    Expect(PendingUpdateError(log, message) == brokenZip, "update.log tells failure from success (" + name + "): " + log);
    Expect(log.find("app") == std::string::npos && log.find(":\\") == std::string::npos, "update.log has no paths (" + name + ")");
    if (brokenZip) {
        Expect(!TakePendingUpdateError(p.logPath).empty() && TakePendingUpdateError(p.logPath).empty(), "The error is shown exactly once");
    }
    std::error_code ec;
    for (int i = 0; i < 20 && fs::exists(dir); ++i) {
        fs::remove_all(dir, ec);
        if (ec) Sleep(100);
    }
}

void TestAutoStartTarget() {
    const std::wstring exe = L"C:\\Apps\\Tamado\\Tamado.exe";
    Expect(ClassifyAutoStart(L"", exe) == AutoStartTarget::Off, "No autostart entry");
    Expect(ClassifyAutoStart(L"\"c:\\apps\\tamado\\Tamado.exe\"", exe) == AutoStartTarget::ThisExe, "Autostart: this exe, any case");
    Expect(ClassifyAutoStart(exe, exe) == AutoStartTarget::ThisExe && ClassifyAutoStart(exe + L" --x", exe) == AutoStartTarget::ThisExe,
           "Autostart: unquoted, with arguments");
    Expect(ClassifyAutoStart(L"\"D:\\Old\\Tamado.exe\"", exe) == AutoStartTarget::OtherExe, "Autostart: another copy");
}

void TestLogParsing() {
    std::wstring m;
    Expect(!PendingUpdateError("", m) && !PendingUpdateError("2026-12-21 10:00:00 INFO ok\r\n", m), "Nothing to show");
    Expect(PendingUpdateError("2026-12-21 10:00:00 INFO a\r\n2026-12-21 10:00:01 ERROR step\r\n", m) && m == L"step", "Last line is an error");
    Expect(!PendingUpdateError("2026-12-21 10:00:01 ERROR step\r\n2026-12-21 10:00:02 INFO ok\r\n", m), "A later success clears it");
}

void TestSystemPaths() {
    Expect(GetFileAttributesW(SystemToolPath(L"cmd.exe").c_str()) != INVALID_FILE_ATTRIBUTES, "cmd.exe by full path");
    // A file planted into the program folder and the current directory is not found through PATH,
    // even when PATH ends with ';', contains ';;', or lists '.'.
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path planted = fs::path(self).parent_path() / L"tamado-planted-tool.exe";
    WriteAll(planted, "x");
    Expect(FindOnPath(L"tamado-planted-tool.exe").empty(), "FindOnPath skips the program folder");
    Expect(FindOnPathIn(SystemDirectory() + L";", L"tamado-planted-tool.exe").empty(),
           "FindOnPathIn skips empty trailing segment");
    Expect(FindOnPathIn(L".;;" + SystemDirectory() + L";", L"tamado-planted-tool.exe").empty(),
           "FindOnPathIn skips dot and empty segments");
    fs::remove(planted);
    Expect(!FindOnPath(L"cmd.exe").empty(), "FindOnPath finds programs from PATH");
    Expect(!FindOnPathIn(L" \"" + SystemDirectory() + L"\" ;", L"cmd.exe").empty(),
           "FindOnPathIn handles quoted PATH entries");
}

} // namespace

int main() {
    TestInstallDir();
    TestLogParsing();
    TestAutoStartTarget();
    TestSystemPaths();
    // Independent folders and processes: side by side, the slowest one sets the time.
    std::thread jobs[] = {std::thread(TestProcessAndReplace), std::thread(TestUninstallCleanup),
                          std::thread(TestPortableUpdate, Case::Normal), std::thread(TestPortableUpdate, Case::BrokenZip),
                          std::thread(TestPortableUpdate, Case::LockedExe), std::thread(TestPortableUpdate, Case::HungTamado)};
    for (auto& t : jobs) t.join();
    if (g_failures == 0) {
        std::cout << "InstallLogicTests: all checks passed\n";
        return 0;
    }
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
}
