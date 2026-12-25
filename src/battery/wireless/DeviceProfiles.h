#pragma once

// Declarative device profiles of the wireless HID core (pure, no <windows.h>).
//
// A profile matches one HID collection by (VID, PID list, UsagePage:Usage, report lengths,
// interface) and names the protocol family that may talk to it. The highest priority wins and
// claims the whole (VID, PID) through PollContext::Claim, so a more generic family or the
// standard HID fallback never polls the same device twice.
//
// Built-in profiles live in a constexpr table. An optional device_profiles.json in the data
// folder may add VID:PID entries to an existing family or switch a built-in profile off. It can
// never override a Forbidden rule, and every family still enforces its own collection shape
// (report lengths and report IDs) before sending anything.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/HidCollection.h"

namespace tamado::wireless {

enum class ProtocolFamily : uint8_t {
    None = 0,
    Forbidden,           // never opened (bootloaders, firmware interfaces, audio bridges that drop sound)
    BekenPassive,        // 1. Attack Shark X6/R1/X11, Delux M900 Pro, IO Nova SE, ARDOR
    Compx17,             // 2. VGN, VXE, ATK, Zaopin, Kysona, Scyrox, Redragon, AJAZZ AJ199, DAREU, Lofree
    CompxAresonSplit,    // 2. Redragon M915RGB-WL / M913 / M711 Pro (25A7:FA07/FA08)
    CompxKeyboard,       // 3. AULA F75/F87/F98/F99, Epomaker, AJAZZ, MCHOSE (0x13 0x4A)
    SonixKeyboard,       // 3. SONiX / Microdia receivers (20 01)
    LogitechHidpp,       // 4. Unifying / Bolt / LIGHTSPEED (HID++ 1.0/2.0)
    LogitechG435Holtek,  // 4. G435 rev.2 046D:0ADF
    Razer90,             // 5. Razer HyperSpeed (90-byte feature report)
    RapooPassive,        // 6. Rapoo legacy BB B0 + nRF54L 0x07
    SonyPassive,         // 7. DualSense / DualSense Edge / DualShock 4
    StandardHid,         // 9. Battery Strength / RemainingCapacity of the descriptor
    // ---- Wave 2 (v1.1 Stage 3); `variant` of the profile picks the sub-protocol ---------------
    SteelSeriesMouse,    // Aerox 3/5/9, Prime Wireless (00 92 / 00 D2)
    SteelSeriesHeadset,  // Arctis 7 / 1 / 7+ / Nova 3P / 5 / 7 / Pro Wireless (ArctisVariant)
    CorsairVoid,         // Void / Void Pro / Void Elite / HS70 (C9 64)
    CorsairBragi,        // Virtuoso XT / SE (numbered), Void Wireless V2 / Virtuoso MAX / HS80 MAX (variant 2)
    CorsairBragiPassive, // HS80 RGB Wireless: listen to its 03 01 01 events only
    HyperxActive,        // Cloud Alpha, Cloud Alpha 2, Cloud II, Cloud Flight, Pulsefire Haste 2 (HyperxVariant)
    HyperxPassive,       // Cloud III / Cloud II Core: listen only (polling resets the auto power-off)
    AsusRog,             // ROG / TUF mice (12 07), SpeedNova (variant 1), Omni receiver (variant 2)
    TelinkFf1c,          // EVision / Cherry / WLmouse Beast X 4K (Ff1cVariant)
    MachenikeFeature,    // Machenike L7 Mix (feature 0x51)
    RoyuanFeature,       // ROYUAN 3151:4011 (feature F7)
    SinowealthFeature,   // Glorious (variant 1), WLmouse (variant 2): feature 00 00 02 02 00 83
    GloriousPassive,     // Glorious Model I 2 family: listen to input report 06 FB
};
inline constexpr ProtocolFamily kLastProtocolFamily = ProtocolFamily::GloriousPassive;

// Wave 2 families that send requests. Their formats come from sources only, so they run only when the user
// turned the experimental polling on; the passive Wave 2 listeners never send anything and stay on.
bool IsExperimentalActiveFamily(ProtocolFamily family);

enum class PollMode : uint8_t { Passive, Active, System };

// Brands whose own software (iCUE, SteelSeries GG, Armoury Crate, NGENUITY) may poll the same
// device: while it runs, Tamado asks that brand's devices at most once in 5 minutes.
enum class VendorBrand : uint8_t { None, SteelSeries, Corsair, HyperX, Asus };
VendorBrand BrandOf(ProtocolFamily family);
// Pure check of one executable name (e.g. "iCUE.exe") against the brand's known processes.
bool IsVendorAppProcess(VendorBrand brand, const std::wstring& exeName);
inline constexpr int kVendorAppMinIntervalSec = 300;

const char* FamilyKey(ProtocolFamily family);           // "compx_17b"
ProtocolFamily FamilyFromKey(const std::string& key);   // None when unknown
const wchar_t* FamilyLabel(ProtocolFamily family);      // "CompX 17B" for diagnostics
PollMode FamilyMode(ProtocolFamily family);

// Profile flags.
inline constexpr uint32_t kProfileScaleX10 = 1u << 0;          // level in 0..10 steps of 10 %
inline constexpr uint32_t kProfileFalseFullOnCable = 1u << 1;  // receiver pins 100 % on the cable
inline constexpr uint32_t kProfileNeedFF59Companion = 1u << 2; // fake Apple 05AC:024F: FF59:0061 65/65 must exist
inline constexpr uint32_t kProfileDeviceLevel = 1u << 3;       // Forbidden: the whole (VID, PID), not one collection
inline constexpr uint32_t kProfileAccessZero = 1u << 4;        // open with dwDesiredAccess = 0 (Razer)
inline constexpr uint32_t kProfileVendorPage = 1u << 5;        // any vendor-defined usage page (>= 0xFF00)
inline constexpr uint32_t kProfileBluetoothOnly = 1u << 6;     // Bluetooth / BLE HID collections only (excludes USB)
inline constexpr uint32_t kProfileRequireReport11 = 1u << 7;   // requires Report ID 0x11 in Input & Output (>= 20 B)

struct DeviceProfile {
    std::string id;
    std::wstring name;                 // shown when the product string is generic
    DeviceCategory kind = DeviceCategory::Other;
    ProtocolFamily family = ProtocolFamily::None;
    int priority = 0;
    uint16_t vid = 0;
    std::vector<uint16_t> pids;        // empty = any PID of the VID
    uint16_t usagePage = 0;            // 0 = any
    int usage = -1;                    // -1 = any
    int inLen = -1;                    // -1 = any (exact match otherwise)
    int outLen = -1;
    int featLen = -1;
    int minInLen = -1;                 // inclusive range when inLen is -1
    int maxInLen = -1;
    int interfaceNumber = -1;          // -1 = any
    int pollIntervalSec = 0;           // 0 = the global preset; otherwise a minimum
    int warmupSec = 0;                 // ignore readings this long after the link comes up
    uint32_t flags = 0;
    std::wstring excludeProduct;       // exact product string that must not match (case-insensitive)
    std::wstring note;                 // user hint (e.g. "use Bluetooth"), shown for Forbidden devices
    uint8_t variant = 0;               // sub-protocol of a Wave 2 family (ArctisVariant, HyperxVariant, ...)
    bool builtin = true;
};

// The constexpr-backed built-in table (copied once into owning objects).
const std::vector<DeviceProfile>& BuiltinDeviceProfiles();

// Any profile of this USB vendor (only such devices are asked for their product string).
bool IsKnownVendor(const std::vector<DeviceProfile>& profiles, uint16_t vid);

struct ProfileOverrides {
    std::vector<DeviceProfile> added;
    std::vector<std::string> disabledIds;
    std::vector<std::string> errors;  // human-readable, for diagnostics
};

// device_profiles.json (schema_version 1):
// {"schema_version":1,"profiles":[{"id":"...","name":"...","kind":"mouse","family":"compx_17b",
//   "vid":"0x3554","pids":["0xF527"],"usage_page":"0xFF02","usage":"0x02","in_len":17,"out_len":17,
//   "priority":80,"poll_interval_sec":90}],"disabled":["builtin_id"]}
// User profiles may not use the "forbidden" or "standard_hid" families, priority is clamped to
// 1..900 and Forbidden built-ins cannot be disabled.
ProfileOverrides ParseDeviceProfilesJson(const std::string& utf8Json);

// Built-ins minus disabled ids, plus user profiles.
std::vector<DeviceProfile> ComposeProfiles(const ProfileOverrides& overrides);

// True when the profile accepts this collection (siblings = the other collections of the same
// device, needed for companion checks).
bool ProfileMatches(const DeviceProfile& profile, const HidCollectionInfo& c,
                    const std::vector<const HidCollectionInfo*>& siblings);

// A collection that must never be opened by any family (collection-level Forbidden rules:
// CompX FF04:0002, the Rapoo 513-byte firmware interface and FF0B:0104, ...).
bool IsForbiddenCollection(const HidCollectionInfo& c, const std::vector<DeviceProfile>& profiles);

// Ownership of a physical device by exactly one family.
class PollContext {
public:
    // Claims (vid, pid) for the family. Re-claiming by the same family succeeds; another family fails.
    bool Claim(uint16_t vid, uint16_t pid, ProtocolFamily family);
    bool IsClaimed(uint16_t vid, uint16_t pid) const;
    ProtocolFamily Owner(uint16_t vid, uint16_t pid) const;
    size_t Size() const { return claims_.size(); }

private:
    std::map<uint32_t, ProtocolFamily> claims_;
};

struct CollectionAssignment {
    size_t index = 0;                       // into the collections vector
    const DeviceProfile* profile = nullptr; // owner profile (Forbidden for device-level notes)
};

// Matches every collection, sorts candidates by priority and claims devices: a device-level
// Forbidden rule claims first, then the most specific family. Collections of a device that is
// owned by another family stay unassigned. Collection-level Forbidden collections are skipped.
std::vector<CollectionAssignment> AssignCollections(
    const std::vector<HidCollectionInfo>& collections,
    const std::vector<DeviceProfile>& profiles,
    PollContext& ctx);

// Standard HID battery fallback: only unclaimed devices, never risky ODM VIDs (bootloader-prone
// SinoWealth / SONiX / CompX ...), never UPS collections, and only collections whose descriptor
// declares a battery usage.
bool IsStandardHidCandidate(const HidCollectionInfo& c, const PollContext& ctx,
                            const std::vector<DeviceProfile>& profiles);

// Category from the top-level usage (mouse / keyboard / gamepad / consumer).
DeviceCategory CategoryFromUsage(uint16_t usagePage, uint16_t usage);

// Generic receiver names ("2.4G Wireless Receiver", "USB Receiver") are replaced by the profile name.
bool IsGenericReceiverName(const std::wstring& productName);

} // namespace tamado::wireless
