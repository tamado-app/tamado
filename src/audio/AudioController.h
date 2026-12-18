#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

namespace tamado {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefaultConsole = false;
    bool isDefaultComms = false;
};

struct AudioAppSession {
    std::wstring id;
    std::wstring name;
    uint32_t pid = 0;
    float volume = 1.0f;
    bool muted = false;
    bool active = false;
};

struct AudioSnapshot {
    std::vector<AudioDeviceInfo> outputs;
    std::vector<AudioDeviceInfo> inputs;
    std::vector<AudioAppSession> sessions;
    float masterVolume = 0.0f;
    bool masterMuted = false;
    bool micMuted = false;
    bool hasMic = false;
    bool hasActivePlayback = false;
    std::wstring defaultOutputId;
    std::wstring defaultOutputName;
    std::wstring defaultInputId;
    std::wstring defaultInputName;
};

class AudioController {
public:
    using ChangeCallback = std::function<void()>;

    AudioController() = default;
    ~AudioController();

    AudioController(const AudioController&) = delete;
    AudioController& operator=(const AudioController&) = delete;

    bool Initialize(ChangeCallback onChanged);
    void Shutdown();

    AudioSnapshot QuerySnapshot(bool includeSessions = false);
    std::vector<AudioAppSession> QueryAppSessions();
    bool HasActivePlayback();
    bool SetDefaultOutput(const std::wstring& deviceId);
    bool SetDefaultInput(const std::wstring& deviceId);
    bool SetMasterVolume(float scalar01);
    bool ToggleMasterMute();
    bool ToggleMicMute();
    bool SetAppSessionVolume(uint32_t pid, float scalar01);
    bool ToggleAppSessionMute(uint32_t pid);

private:
    class NotificationClient;

    IMMDeviceEnumerator* enumerator_ = nullptr;
    NotificationClient* client_ = nullptr;
    void RefreshVolumeSubscriptions();
    void ClearVolumeSubscriptions();

    struct VolumeSubscription {
        std::wstring id;
        IAudioEndpointVolume* volume = nullptr;
    };
    std::wstring defaultRenderId_;
    std::vector<VolumeSubscription> volumes_;
};

} // namespace tamado
