#pragma once

// Short, human audio device names for buttons and lists (pure, unit-tested).
// The full PKEY_Device_FriendlyName is always kept separately for tooltips.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tamado {

// PKEY_AudioEndpoint_FormFactor (EndpointFormFactor in mmdeviceapi.h).
enum class AudioFormFactor : uint32_t {
    RemoteNetworkDevice = 0,
    Speakers = 1,
    LineLevel = 2,
    Headphones = 3,
    Microphone = 4,
    Headset = 5,
    Handset = 6,
    DigitalPassthrough = 7,
    Spdif = 8,
    DigitalAudioDisplay = 9,
    Unknown = 10,
};

// Where the endpoint lives, from DEVPKEY_Device_EnumeratorName of its device.
enum class AudioBus {
    Internal,   // HDAUDIO / INTELAUDIO / ACP: the PC's own codec, HDMI / DisplayPort audio
    Usb,
    Bluetooth,  // BTHENUM / BTHHFENUM / BTHLEDEVICE
    Virtual,    // ROOT / SWD: virtual mixers (SteelSeries Sonar, VB-Cable, Voicemeeter)
    Other,
};

AudioBus ClassifyAudioBus(std::wstring_view enumeratorName);
AudioFormFactor ToAudioFormFactor(uint32_t raw);

struct AudioNameSource {
    std::wstring_view deviceDesc;     // PKEY_Device_DeviceDesc: "Динамики", or the user's own rename
    std::wstring_view interfaceName;  // PKEY_DeviceInterface_FriendlyName: "G435 Wireless Gaming Headset"
    std::wstring_view friendlyName;   // PKEY_Device_FriendlyName: "Наушники гарнитуры (G435 Wireless Gaming Headset)"
    AudioFormFactor formFactor = AudioFormFactor::Unknown;
    AudioBus bus = AudioBus::Other;
};

// True for the generic category names Windows and drivers give endpoints ("Динамики",
// "Наушники гарнитуры", "Speakers", "Microphone Array" ...), ignoring a "(2)" counter.
bool IsTemplateAudioCategory(std::wstring_view deviceDesc);

// Removes counters ("2- ", " (2)"), trademark marks and repeated vendor tails
// ("Wireless Gaming Headset", "Hands-Free AG Audio", "Audio Device" ...). A step that would
// leave fewer than 3 characters is skipped.
std::wstring CleanAudioName(std::wstring_view raw);

// Normalization:
//  1. a non-template DeviceDesc (user rename, HDMI monitor, virtual mixer channel) is kept;
//  2. a template DeviceDesc of the PC's own codec stays the category ("Динамики");
//  3. otherwise the cleaned interface name of the external device ("G435").
std::wstring FormatShortAudioDeviceName(const AudioNameSource& src);

struct AudioShortNameItem {
    std::wstring shortName;
    AudioBus bus = AudioBus::Other;
    AudioFormFactor formFactor = AudioFormFactor::Unknown;
};

// Equal short names among active devices of one direction get the smallest distinguishing tag:
// the bus ("· USB", "· BT"), then the form factor ("· Динам.", "· Наушн."), then a number.
void ResolveAudioShortNameCollisions(std::vector<AudioShortNameItem>& items);

// Speaker-like outputs (speakers, line out, S/PDIF, HDMI monitors) vs. head-worn ones.
bool IsHeadWornAudio(AudioFormFactor formFactor);

} // namespace tamado
