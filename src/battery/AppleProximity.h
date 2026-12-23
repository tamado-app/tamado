#pragma once

// Apple AirPods / Beats battery from the "Proximity Pairing" BLE advertisement (pure, no <windows.h>).
//
// The headphones broadcast it on their own: Tamado only listens (passive scan), never connects and
// never sends a byte. Manufacturer data of company 0x004C as Windows returns it (without the company
// ID): 07 19 01 <model lo> <model hi> <status> <pods> <case + charging> <lid> ...
//   [5] bit 5 — the broadcasting pod is the left one (then left = low nibble of [6]);
//   [6] pods, two nibbles 0..10 (x 10 %), 0xF = unknown;
//   [7] low nibble — case level, bits 4/5/6 — broadcasting pod / other pod / case charging.
// Layout facts: furiousMAC/continuity, AirPodsDesktop, CAPod, LightPods (clean-room, no code copied).

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace tamado {

enum class AppleAudioFamily : uint8_t { Unknown, AirPods, AirPodsPro, AirPodsMax, Beats };

struct ApplePodsStatus {
    uint16_t model = 0;  // printed form: [3] << 8 | [4], e.g. 0x0E20 = AirPods Pro
    int left = -1;       // 0..100, -1 = unknown / in the case without data
    int right = -1;
    int casePercent = -1;
    bool leftCharging = false;
    bool rightCharging = false;
    bool caseCharging = false;
    bool singleUnit = false;  // AirPods Max, over-ear and neckband Beats: one level only
    int single = -1;          // the level of a single-unit product
    bool operator==(const ApplePodsStatus&) const = default;
};

// Validates the 0x07 / 0x19 / paired header and decodes the levels. False for any other message.
bool DecodeAppleProximity(std::span<const uint8_t> data, ApplePodsStatus& out);

const wchar_t* AppleModelName(uint16_t model);  // nullptr for unknown models
AppleAudioFamily AppleModelFamily(uint16_t model);
// Family of a Windows Bluetooth device name ("AirPods Pro Маши" -> AirPodsPro); Unknown for others.
AppleAudioFamily AppleFamilyFromName(const std::wstring& name);

// Main level of the card: the lower of the two pods (a pod without data is skipped), or the single level.
int ApplePodsMainPercent(const ApplePodsStatus& s);
bool ApplePodsCharging(const ApplePodsStatus& s);
// "Л 80 · П 70 · Кейс 40" (unknown parts are left out); empty for single-unit products.
std::wstring FormatApplePodsParts(const ApplePodsStatus& s);

// Scanning in short windows: on many combined Wi-Fi + Bluetooth adapters a permanent scan makes the sound
// of the very same headphones stutter. A window opens when they connect, when the panel opens or the user
// refreshes, and otherwise about every 3 minutes; readings stay valid across several windows.
class AppleScanSchedule {
public:
    static constexpr uint64_t kWindowMs = 15000;
    static constexpr uint64_t kRescanMs = 175000;      // a little under the usual 3-minute poll
    static constexpr uint64_t kOnDemandGapMs = 30000;  // opening the panel again and again does not scan non-stop
    static constexpr uint64_t kSampleFreshMs = 10ULL * 60 * 1000;
    static constexpr uint64_t kSampleForgetMs = 15ULL * 60 * 1000;

    // Called every poll cycle while Apple headphones are connected; true = open a window now.
    bool ShouldStart(uint64_t nowMs, bool newlyConnected, bool onDemand);
    bool Scanning(uint64_t nowMs) const { return startMs_ != 0 && nowMs - startMs_ < kWindowMs; }
    uint64_t WindowEndMs() const { return startMs_ == 0 ? 0 : startMs_ + kWindowMs; }
    void Reset() { startMs_ = 0; }  // headphones disconnected, PC paused

private:
    uint64_t startMs_ = 0;  // of the last window
};

// Which advertisement belongs to the user's headphones: the strongest one of the latest window. Addresses
// rotate, so an older sample of the same headphones may still be in memory with a better signal.
struct AppleSampleRank {
    uint64_t tickMs = 0;
    int rssi = -127;
};
bool IsBetterAppleSample(const AppleSampleRank& candidate, const AppleSampleRank& best);

// Signal floor for advertisements of the user's own headphones (neighbours' are usually weaker).
inline constexpr int kAppleRssiFloorDbm = -70;

} // namespace tamado
