#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tamado {

struct CameraSnapshot {
    bool hasCamera = false;
    bool accessAllowed = true;
    bool inUse = false;
    std::wstring activeApp;
    bool operator==(const CameraSnapshot&) const = default;
};

struct CameraProbeDiagnostics {
    CameraSnapshot snapshot;
    std::wstring method; // "MF" or "ConsentStore"
    bool mfLoaded = false;
    bool mfMonitorStarted = false;
    int mfReportCount = 0;
    std::vector<std::wstring> cameras;
};

class CameraController {
public:
    CameraController();
    ~CameraController();

    CameraController(const CameraController&) = delete;
    CameraController& operator=(const CameraController&) = delete;

    void Initialize(std::function<void()> onChanged);
    void Shutdown();

    bool IsLiveMonitorActive() const;
    CameraSnapshot QuerySnapshot(bool refreshHardware = false);
    CameraProbeDiagnostics ProbeDiagnostics();

    bool SetAccessAllowed(bool allowed);
    bool ToggleAccess();
    static bool OpenPrivacySettings();

private:
    struct Impl;

    bool DetectHardware(std::vector<std::wstring>* outNames = nullptr,
                        std::vector<std::wstring>* outSymLinks = nullptr) const;
    void StartLiveMonitorIfNeeded();
    void StopLiveMonitor();

    std::unique_ptr<Impl> impl_;
    bool initialized_ = false;
    bool hardwareChecked_ = false;
    bool hasCamera_ = false;
    uint64_t lastHardwareCheckMs_ = 0;
};

} // namespace tamado
