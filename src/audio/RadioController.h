#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tamado {

struct RadioSnapshot {
    bool initialized = false;
    bool accessAllowed = true;
    bool hasBluetooth = false;
    bool bluetoothOn = false;
    bool hasWifi = false;
    bool wifiOn = false;
    bool operator==(const RadioSnapshot&) const = default;
};

struct RadioProbeEntry {
    std::wstring name;
    std::wstring kind;
    std::wstring state;
};

struct RadioProbeResult {
    RadioSnapshot snapshot;
    std::wstring accessStatus;
    std::vector<RadioProbeEntry> radios;
};

// Lightweight lazy WinRT controller for Windows.Devices.Radios (no UAC, ~0% CPU in idle).
class RadioController {
public:
    RadioController();
    ~RadioController();

    RadioController(const RadioController&) = delete;
    RadioController& operator=(const RadioController&) = delete;

    void Initialize(std::function<void()> onChanged);
    void Shutdown();

    bool IsRunning() const;
    RadioSnapshot GetSnapshot() const;
    void RequestRefresh();
    void ToggleBluetooth();
    void ToggleWifi();

    static RadioProbeResult ProbeOnce();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tamado
