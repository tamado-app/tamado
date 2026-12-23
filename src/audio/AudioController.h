#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#include "audio/AudioNaming.h"

namespace tamado {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;       // full PKEY_Device_FriendlyName, for tooltips
    bool isDefaultConsole = false;
    bool isDefaultComms = false;
    // Appended last so {id, name, console, comms} initializers keep working.
    std::wstring shortName;  // normalized label for buttons and lists ("G435" instead of "Наушники гар...")
    AudioFormFactor formFactor = AudioFormFactor::Unknown;
    AudioBus bus = AudioBus::Other;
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
    std::wstring defaultOutputName;       // full names
    std::wstring defaultOutputShortName;  // short labels
    AudioFormFactor defaultOutputFormFactor = AudioFormFactor::Unknown;
    std::wstring defaultInputId;
    std::wstring defaultInputName;
    std::wstring defaultInputShortName;
};

class AudioController {
public:
    using ChangeCallback = std::function<void()>;

    AudioController() = default;
    ~AudioController();

    AudioController(const AudioController&) = delete;
    AudioController& operator=(const AudioController&) = delete;

    // onDeviceArrived: an audio endpoint appeared or became active (e.g. Bluetooth headphones connected).
    // onLevels: only a volume or mute changed (a call app may do this several times a second).
    bool Initialize(ChangeCallback onChanged, ChangeCallback onDeviceArrived = {}, ChangeCallback onLevels = {});
    void Shutdown();

    AudioSnapshot QuerySnapshot(bool includeSessions = false);
    // Re-reads only the master level and the mute flags through the cached endpoints: no device enumeration.
    // True when something in `snap` changed.
    bool UpdateLevels(AudioSnapshot& snap);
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
