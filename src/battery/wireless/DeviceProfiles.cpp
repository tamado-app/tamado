#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/WirelessProtocols.h"

#include <algorithm>
#include <array>
#include <cwctype>

#include "ai/MiniJson.h"

namespace tamado::wireless {

namespace {

// ---- constexpr built-in table ---------------------------------------------------------------

struct ProfileSpec {
    const char* id;
    const wchar_t* name;
    DeviceCategory kind;
    ProtocolFamily family;
    int priority;
    uint16_t vid;
    std::array<uint16_t, 24> pids;  // zero-terminated; all zero = any PID
    uint16_t usagePage;
    int usage;
    int inLen;
    int outLen;
    int featLen;
    int minInLen;
    int maxInLen;
    int interfaceNumber;
    int pollIntervalSec;
    int warmupSec;
    uint32_t flags;
    const wchar_t* excludeProduct;
    const wchar_t* note;
    uint8_t variant;  // Wave 2 sub-protocol (0 for Wave 1 rows)
};

constexpr int kAny = -1;
constexpr int kForbiddenPriority = 1000;

using DC = DeviceCategory;
using PF = ProtocolFamily;

constexpr ProfileSpec kBuiltin[] = {
    // ---- Forbidden: never opened -----------------------------------------------------------
    {"forbid_g435_rev1", L"Logitech G435", DC::Headset, PF::Forbidden, kForbiddenPriority, 0x046D, {0x0ACB},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"По донглу заряд недоступен — подключите по Bluetooth"},
    {"forbid_areson_fa7b", L"Мышь Areson", DC::Mouse, PF::Forbidden, kForbiddenPriority, 0x25A7, {0xFA7B, 0xFA7C},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"Пока не поддерживается — соберите диагностику"},
    {"forbid_areson_fa70", L"Клавиатура Areson", DC::Keyboard, PF::Forbidden, kForbiddenPriority, 0x25A7, {0xFA70},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"Заряд по 2.4 ГГц не передаётся"},
    {"forbid_no_battery_10d6", L"Устройство 2.4 ГГц", DC::Other, PF::Forbidden, kForbiddenPriority, 0x10D6, {0x4801, 0x4802},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"Заряд только по Bluetooth"},
    {"forbid_rapoo_old", L"Мышь Rapoo", DC::Mouse, PF::Forbidden, kForbiddenPriority, 0x24AE, {0x2015, 0x4133},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"Ресивер не передаёт заряд"},
    {"forbid_sinowealth_isp", L"Загрузчик SinoWealth", DC::Other, PF::Forbidden, kForbiddenPriority, 0x0603, {0x1020},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr, nullptr},
    {"forbid_sonix_isp", L"Загрузчик SONiX", DC::Other, PF::Forbidden, kForbiddenPriority, 0x0C45, {0x7040},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr, nullptr},
    // collection-level: the device may still be read through its safe collection
    {"forbid_compx_ff04", L"", DC::Other, PF::Forbidden, kForbiddenPriority, 0x3554, {},
     0xFF04, 0x0002, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"forbid_rapoo_fw_in", L"", DC::Other, PF::Forbidden, kForbiddenPriority, 0x24AE, {},
     0, kAny, 513, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"forbid_rapoo_fw_out", L"", DC::Other, PF::Forbidden, kForbiddenPriority, 0x24AE, {},
     0, kAny, kAny, 513, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"forbid_rapoo_fw_feat", L"", DC::Other, PF::Forbidden, kForbiddenPriority, 0x24AE, {},
     0, kAny, kAny, kAny, 513, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"forbid_rapoo_ff0b", L"", DC::Other, PF::Forbidden, kForbiddenPriority, 0x24AE, {},
     0xFF0B, 0x0104, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    // Corsair Slipstream V2 / 1B1C:0A97: never send active writes or keepalive frames.
    {"forbid_corsair_0a97", L"Гарнитура Corsair", DC::Headset, PF::Forbidden, kForbiddenPriority, 0x1B1C, {0x0A97},
     0, kAny, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileDeviceLevel, nullptr,
     L"Заряд по 2.4 ГГц пока не поддерживается"},

    // ---- 4. Logitech G435 rev.2 (before the generic HID++ profiles) ------------------------
    {"logitech_g435_rev2", L"Logitech G435", DC::Headset, PF::LogitechG435Holtek, 95, 0x046D, {0x0ADF},
     0xFF00, kAny, 65, 65, kAny, kAny, kAny, kAny, 300, 0, 0, nullptr, nullptr},

    // ---- 1. Beken / Xenta (passive — NEVER send Report ID 0x10 bootloader command!) -------
    {"beken_xenta", L"Мышь Attack Shark / Beken", DC::Mouse, PF::BekenPassive, 90, 0x1D57,
     {0xFA60, 0xFA61, 0xFA55, 0xFA65}, 0xFF00, 0x0001, kAny, kAny, kAny, 5, 64, kAny, 0, 0, 0, nullptr, nullptr},
    {"beken_xenta_mi02", L"Мышь Attack Shark / Beken", DC::Mouse, PF::BekenPassive, 89, 0x1D57,
     {0xFA60}, 0, 0x000A, kAny, kAny, kAny, 5, 64, 2, 0, 0, 0, nullptr, nullptr},

    // ---- 6. Rapoo (passive) -------------------------------------------------------------------
    {"rapoo_passive", L"Мышь Rapoo", DC::Mouse, PF::RapooPassive, 90, 0x24AE, {},
     0xFF00, 0x0002, kAny, kAny, kAny, 7, 64, kAny, 0, 0, 0, nullptr, nullptr},

    // ---- 7. Sony (passive) ---------------------------------------------------------------------
    {"sony_dualsense", L"DualSense", DC::Controller, PF::SonyPassive, 90, 0x054C, {0x0CE6, 0x0DF2},
     0x0001, 0x0005, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"sony_dualshock4", L"DualShock 4", DC::Controller, PF::SonyPassive, 90, 0x054C, {0x05C4, 0x09CC, 0x0BA0},
     0x0001, 0x0005, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},

    // ---- 2. CompX 17B ------------------------------------------------------------------------
    {"compx17_corsair_sabre", L"Corsair Sabre V2 Pro", DC::Mouse, PF::Compx17, 85, 0x1B1C, {0x2B2A},
     0xFF02, 0x0002, 17, 17, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"compx17_cherry_xtrfy", L"Cherry XTRFY", DC::Mouse, PF::Compx17, 85, 0x046A, {0x0330},
     0xFF02, 0x0002, 17, 17, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"compx17_dareu", L"DAREU A950", DC::Mouse, PF::Compx17, 85, 0x260D, {0x1154},
     0xFF02, 0x0002, 17, 17, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"compx17_3554", L"Мышь CompX 2.4 ГГц", DC::Mouse, PF::Compx17, 80, 0x3554, {},
     0xFF02, 0x0002, 17, 17, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"compx17_373b", L"Мышь ATK / CompX", DC::Mouse, PF::Compx17, 80, 0x373B, {},
     0xFF02, 0x0002, 17, 17, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"compx_areson_split", L"Мышь Redragon (Areson)", DC::Mouse, PF::CompxAresonSplit, 85, 0x25A7, {0xFA07, 0xFA08},
     0xFF01, 0x0000, 17, kAny, kAny, kAny, kAny, kAny, 0, 0, kProfileScaleX10, nullptr, nullptr},

    // ---- 3. Keyboards: CompX 0x13 0x4A and SONiX 20 01 ---------------------------------------
    {"compx_kb_3554", L"Клавиатура AULA / CompX", DC::Keyboard, PF::CompxKeyboard, 75, 0x3554, {},
     0xFF02, 0x0002, 20, 20, kAny, kAny, kAny, kAny, 0, 0, kProfileFalseFullOnCable, nullptr, nullptr},
    {"compx_kb_41e4", L"Клавиатура MCHOSE", DC::Keyboard, PF::CompxKeyboard, 75, 0x41E4, {0x2001, 0x2004},
     0xFF02, 0x0002, 20, 20, kAny, kAny, kAny, kAny, 0, 0, kProfileFalseFullOnCable, nullptr, nullptr},
    {"sonix_fake_apple", L"Клавиатура SONiX 2.4 ГГц", DC::Keyboard, PF::SonixKeyboard, 80, 0x05AC, {0x024F},
     0xFF60, 0x0061, 33, 33, kAny, kAny, kAny, 3, 0, 0, kProfileNeedFF59Companion | kProfileFalseFullOnCable,
     L"F99 MAX Dongle", nullptr},
    {"sonix_0c45", L"Клавиатура SONiX 2.4 ГГц", DC::Keyboard, PF::SonixKeyboard, 80, 0x0C45, {0xFEFE, 0xFDFD},
     0xFF60, 0x0061, 33, 33, kAny, kAny, kAny, 3, 0, 0, kProfileFalseFullOnCable, nullptr, nullptr},

    // ---- 5. Razer ----------------------------------------------------------------------------
    {"razer_mouse", L"Мышь Razer", DC::Mouse, PF::Razer90, 70, 0x1532, {},
     0x0001, 0x0002, kAny, kAny, 91, kAny, kAny, kAny, 0, 0, kProfileAccessZero, nullptr, nullptr},
    {"razer_keyboard", L"Клавиатура Razer", DC::Keyboard, PF::Razer90, 69, 0x1532, {},
     0x0001, 0x0006, kAny, kAny, 91, kAny, kAny, kAny, 0, 0, kProfileAccessZero, nullptr, nullptr},

    // ==== Wave 2 (v1.1): exact PID allowlists verified against open protocol docs ====
    // ---- SteelSeries (0x1038) ---------------------------------------------------------------
    {"steelseries_mouse", L"Мышь SteelSeries", DC::Mouse, PF::SteelSeriesMouse, 85, 0x1038,
     {0x1838, 0x183A, 0x1878, 0x187A, 0x1852, 0x1854, 0x185C, 0x185E, 0x1860, 0x1862, 0x1858, 0x185A,
      0x1874, 0x1876, 0x1840, 0x1842, 0x1848, 0x184A},
     0, kAny, kAny, kAny, kAny, kAny, kAny, 3, 0, 0, kProfileVendorPage, nullptr, nullptr, 0},
    {"steelseries_arctis7", L"SteelSeries Arctis 7", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038, {0x1260, 0x12AD},
     0xFF43, 0x0202, kAny, kAny, kAny, kAny, kAny, 5, 0, 0, 0, nullptr, nullptr, 1},
    {"steelseries_arctis1", L"SteelSeries Arctis", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x12B3, 0x12B6, 0x12D7, 0x12D5}, 0xFF43, 0x0202, kAny, kAny, kAny, kAny, kAny, 3, 0, 0, 0, nullptr, nullptr, 2},
    {"steelseries_nova5", L"SteelSeries Arctis Nova", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x2232, 0x2253, 0x2269, 0x226D}, 0xFFC0, 0x0001, kAny, kAny, kAny, kAny, kAny, 3, 0, 0, 0, nullptr, nullptr, 3},
    {"steelseries_arctis7plus", L"SteelSeries Arctis 7+", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x220E, 0x2212, 0x2216, 0x2236}, 0xFFC0, 0x0001, kAny, kAny, kAny, kAny, kAny, 3, 0, 0, 0, nullptr, nullptr, 4},
    {"steelseries_nova7_steps", L"SteelSeries Arctis Nova 7", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x2202, 0x2206, 0x223A, 0x227A, 0x22A4, 0x220A}, 0xFFC0, 0x0001, kAny, kAny, kAny, kAny, kAny, 3, 0, 0, 0,
     nullptr, nullptr, 5},
    {"steelseries_nova7", L"SteelSeries Arctis Nova 7", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x22A1, 0x227E, 0x2258, 0x229E, 0x22AD, 0x22A9, 0x22A5, 0x22A7, 0x2298}, 0xFFC0, 0x0001,
     kAny, kAny, kAny, kAny, kAny, 3, 0, 0, 0, nullptr, nullptr, 6},
    {"steelseries_nova_pro", L"SteelSeries Arctis Nova Pro Wireless", DC::Headset, PF::SteelSeriesHeadset, 85, 0x1038,
     {0x12E0, 0x12E5}, 0, kAny, kAny, kAny, kAny, 16, kAny, 4, 0, 0, kProfileVendorPage, nullptr, nullptr, 7},
    {"steelseries_arctis_pro_wireless", L"SteelSeries Arctis Pro Wireless", DC::Headset, PF::SteelSeriesHeadset, 85,
     0x1038, {0x1290}, 0, kAny, kAny, kAny, kAny, 2, kAny, 0, 0, 0, kProfileVendorPage, nullptr, nullptr, 8},

    // ---- Corsair (0x1B1C) -------------------------------------------------------------------
    {"corsair_void", L"Corsair Void", DC::Headset, PF::CorsairVoid, 85, 0x1B1C,
     {0x1B27, 0x0A14, 0x0A16, 0x0A17, 0x0A1D, 0x0A1A, 0x1B2A, 0x1B23, 0x1B29, 0x0A55, 0x0A51, 0x0A52,
      0x0A38, 0x0A4F, 0x0A2B, 0x0A75, 0x0A56},
     0xFFC5, 0x0001, kAny, kAny, kAny, 5, kAny, 3, 0, 0, 0, nullptr, nullptr, 0},
    {"corsair_bragi_xt", L"Corsair Virtuoso", DC::Headset, PF::CorsairBragi, 85, 0x1B1C, {0x0A64, 0x0A3E},
     0xFF42, 0x0001, kAny, kAny, kAny, 8, kAny, 3, 0, 0, 0, nullptr, nullptr, 1},
    {"corsair_bragi_v2", L"Гарнитура Corsair", DC::Headset, PF::CorsairBragi, 85, 0x1B1C, {0x2A08, 0x2A02},
     0, kAny, kAny, 65, kAny, 8, kAny, 4, 0, 0, 0, nullptr, nullptr, 2},
    {"corsair_hs80_events", L"Corsair HS80 RGB Wireless", DC::Headset, PF::CorsairBragiPassive, 85, 0x1B1C, {0x0A6B},
     0, kAny, kAny, kAny, kAny, 7, 65, kAny, 0, 0, kProfileVendorPage, nullptr, nullptr, 0},

    // ---- HyperX (0x03F0 HP, 0x0951 Kingston) ------------------------------------------------
    {"hyperx_cloud_alpha", L"HyperX Cloud Alpha Wireless", DC::Headset, PF::HyperxActive, 85, 0x03F0,
     {0x098D, 0x1743, 0x1765}, 0, kAny, kAny, kAny, kAny, 4, kAny, kAny, 300, 0, kProfileVendorPage, nullptr, nullptr, 1},
    {"hyperx_cloud_alpha2", L"HyperX Cloud Alpha 2 Wireless", DC::Headset, PF::HyperxActive, 85, 0x03F0, {0x08BE},
     0xFF13, 0xFF00, kAny, kAny, kAny, 8, kAny, 2, 300, 0, 0, nullptr, nullptr, 2},
    {"hyperx_haste2", L"HyperX Pulsefire Haste 2", DC::Mouse, PF::HyperxActive, 85, 0x03F0,
     {0x0F98, 0x0D97, 0x0AB5, 0x0DA0}, 0, kAny, kAny, kAny, kAny, 8, kAny, 2, 0, 0, kProfileVendorPage, nullptr, nullptr, 2},
    {"hyperx_cloud2", L"HyperX Cloud II Wireless", DC::Headset, PF::HyperxActive, 85, 0x03F0, {0x0696, 0x018B},
     0xFF90, 0x0303, kAny, kAny, kAny, 8, kAny, 0, 300, 0, 0, nullptr, nullptr, 3},
    {"hyperx_flight_kingston", L"HyperX Cloud Flight", DC::Headset, PF::HyperxActive, 85, 0x0951,
     {0x16C4, 0x1723, 0x1749}, 0, kAny, kAny, kAny, kAny, 5, kAny, kAny, 300, 0, kProfileVendorPage, nullptr, nullptr, 4},
    {"hyperx_flight_hp", L"HyperX Cloud Flight", DC::Headset, PF::HyperxActive, 85, 0x03F0, {0x0E90},
     0, kAny, kAny, kAny, kAny, 5, kAny, kAny, 300, 0, kProfileVendorPage, nullptr, nullptr, 4},
    {"hyperx_listen", L"HyperX Cloud III Wireless", DC::Headset, PF::HyperxPassive, 85, 0x03F0,
     {0x05B7, 0x0C9D, 0x0FCC, 0x069F, 0x0995, 0x0795}, 0, kAny, kAny, kAny, kAny, 62, 65, kAny, 0, 0,
     kProfileVendorPage, nullptr, nullptr, 0},

    // ---- ASUS ROG (0x0B05) ------------------------------------------------------------------
    {"asus_rog_mouse_a", L"Мышь ASUS ROG", DC::Mouse, PF::AsusRog, 85, 0x0B05,
     {0x1C69, 0x1B67, 0x1B63, 0x1B16, 0x1C0C, 0x1D4C, 0x1A72, 0x1A70, 0x1B0C, 0x1B0A, 0x197F, 0x197D,
      0x1A1A, 0x1A18, 0x1A94, 0x1A92, 0x1A68, 0x1A66},
     0, kAny, 65, 65, kAny, kAny, kAny, 0, 0, 0, kProfileVendorPage, nullptr, nullptr, 0},
    {"asus_rog_mouse_b", L"Мышь ASUS ROG", DC::Mouse, PF::AsusRog, 85, 0x0B05,
     {0x1979, 0x1977, 0x19F4, 0x1A8D, 0x1AF5, 0x1AF3, 0x18E5, 0x18E3, 0x1960, 0x195E, 0x1A59, 0x1A57,
      0x1908, 0x1906, 0x1949, 0x1947, 0x1C57, 0x1C56},
     0, kAny, 65, 65, kAny, kAny, kAny, 0, 0, 0, kProfileVendorPage, nullptr, nullptr, 0},
    {"asus_speednova", L"ROG Harpe II Ace", DC::Mouse, PF::AsusRog, 85, 0x0B05, {0x1AD0},
     0, kAny, kAny, kAny, kAny, 11, kAny, 2, 0, 0, kProfileVendorPage, nullptr, nullptr, 1},
    {"asus_rog_omni", L"ROG Omni", DC::Other, PF::AsusRog, 85, 0x0B05, {0x1ACE},
     0, kAny, kAny, kAny, kAny, 8, kAny, 2, 0, 0, kProfileVendorPage, nullptr, nullptr, 2},

    // ---- Telink FF1C:0092: EVision, Cherry, WLmouse Beast X 4K -------------------------------
    {"evision_320f", L"Клавиатура EVision 2.4 ГГц", DC::Keyboard, PF::TelinkFf1c, 85, 0x320F, {0x5088, 0x5055, 0x50C3},
     0xFF1C, 0x0092, kAny, kAny, kAny, 10, kAny, kAny, 600, 0, 0, nullptr, nullptr, 1},
    {"evision_redragon_mouse", L"Мышь Redragon", DC::Mouse, PF::TelinkFf1c, 85, 0x320F, {0x226F},
     0xFF1C, 0x0092, kAny, kAny, kAny, 10, kAny, kAny, 600, 0, 0, nullptr, nullptr, 1},
    {"evision_atk_z87", L"Клавиатура ATK Z87", DC::Keyboard, PF::TelinkFf1c, 85, 0x373B, {0x1012},
     0xFF1C, 0x0092, kAny, kAny, kAny, 10, kAny, kAny, 600, 0, 0, nullptr, nullptr, 1},
    {"cherry_ff1c", L"Клавиатура Cherry", DC::Keyboard, PF::TelinkFf1c, 85, 0x046A,
     {0x00EA, 0x00E3, 0x01DA, 0x01DB, 0x01B2, 0x01B7, 0x01CF, 0x01C3},
     0xFF1C, 0x0092, 64, 64, kAny, kAny, kAny, kAny, 300, 0, 0, nullptr, nullptr, 2},
    {"wlmouse_beast_x_4k", L"WLmouse Beast X", DC::Mouse, PF::TelinkFf1c, 85, 0x36A7, {0xA887, 0xA888},
     0xFF1C, 0x0092, kAny, kAny, kAny, 10, kAny, kAny, 0, 0, 0, nullptr, nullptr, 3},

    // ---- Machenike, ROYUAN, Glorious / WLmouse ----------------------------------------------
    {"machenike_l7", L"Мышь Machenike L7", DC::Mouse, PF::MachenikeFeature, 85, 0x248A, {0xFF4C, 0xFF4E},
     0x008C, 0x0001, kAny, kAny, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr, 0},
    {"royuan_4011", L"Клавиатура MonsGeek / Akko", DC::Keyboard, PF::RoyuanFeature, 85, 0x3151, {0x4011},
     0xFFFF, 0x0002, kAny, kAny, 65, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr, 0},
    {"glorious_258a", L"Мышь Glorious", DC::Mouse, PF::SinowealthFeature, 85, 0x258A,
     {0x2011, 0x2012, 0x2013, 0x2014, 0x201A, 0x2018, 0x2022, 0x2023, 0x2024, 0x2025, 0x2027, 0x2031,
      0x2033, 0x2034, 0x2036},
     0, kAny, kAny, kAny, 65, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr, 1},
    {"wlmouse_ffff", L"Мышь WLmouse", DC::Mouse, PF::SinowealthFeature, 85, 0x36A7,
     {0xA885, 0xA886, 0xA868, 0xA869, 0xA880, 0xA856, 0xA860, 0xA861, 0xA870, 0xA871, 0xA878, 0xA879,
      0xA883, 0xA884},
     0xFFFF, kAny, kAny, kAny, 65, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr, 2},
    {"glorious_model_i2", L"Мышь Glorious", DC::Mouse, PF::GloriousPassive, 85, 0x093A,
     {0x821D, 0x822D, 0x822A, 0x824D, 0x826D}, 0xFF00, 0xFF00, 8, kAny, kAny, kAny, kAny, 1, 0, 0, 0,
     nullptr, nullptr, 0},

    // ---- 4. Logitech HID++ (USB/receiver 0xFF00: 7/7 or 20/20 B; BLE HID-over-GATT 0xFF43:0x0202) ---
    {"logitech_hidpp_ble", L"Logitech", DC::Other, PF::LogitechHidpp, 55, 0x046D, {},
     0xFF43, 0x0202, kAny, kAny, kAny, 20, kAny, kAny, 0, 0,
     kProfileBluetoothOnly | kProfileRequireReport11, nullptr, nullptr},
    {"logitech_hidpp_long", L"Logitech", DC::Other, PF::LogitechHidpp, 50, 0x046D, {},
     0xFF00, kAny, 20, 20, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"logitech_hidpp_short", L"Logitech", DC::Other, PF::LogitechHidpp, 50, 0x046D, {},
     0xFF00, kAny, 7, 7, kAny, kAny, kAny, kAny, 0, 0, 0, nullptr, nullptr},
    {"logitech_hidpp_ble_fallback", L"Logitech", DC::Other, PF::LogitechHidpp, 45, 0x046D, {},
     0xFF43, kAny, kAny, kAny, kAny, 20, kAny, kAny, 0, 0,
     kProfileBluetoothOnly | kProfileRequireReport11, nullptr, nullptr},
};

// VIDs the standard HID fallback never touches: ODM controllers whose service channel shares
// the transport with ISP / DFU, and VIDs owned by dedicated families.
constexpr uint16_t kStandardHidSkipVids[] = {
    0x258A, 0x0C45, 0x05AC, 0x3554, 0x373B, 0x25A7, 0x1D57, 0x24AE, 0x0603, 0x054C,
    0x1532, 0x046D, 0x320F, 0x248A, 0x3151, 0x1915, 0x093A, 0x41E4};

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

DeviceProfile FromSpec(const ProfileSpec& s) {
    DeviceProfile p;
    p.id = s.id;
    p.name = s.name ? s.name : L"";
    p.kind = s.kind;
    p.family = s.family;
    p.priority = s.priority;
    p.vid = s.vid;
    for (uint16_t pid : s.pids) {
        if (pid == 0) break;
        p.pids.push_back(pid);
    }
    p.usagePage = s.usagePage;
    p.usage = s.usage;
    p.inLen = s.inLen;
    p.outLen = s.outLen;
    p.featLen = s.featLen;
    p.minInLen = s.minInLen;
    p.maxInLen = s.maxInLen;
    p.interfaceNumber = s.interfaceNumber;
    p.pollIntervalSec = s.pollIntervalSec;
    p.warmupSec = s.warmupSec;
    p.flags = s.flags;
    p.excludeProduct = s.excludeProduct ? s.excludeProduct : L"";
    p.note = s.note ? s.note : L"";
    p.variant = s.variant;
    p.builtin = true;
    return p;
}

bool ParseHexOrNumber(const JsonValue* v, int& out) {
    if (!v) return false;
    if (v->IsNumber()) {
        out = v->AsInt(-1);
        return out >= 0;
    }
    if (!v->IsString()) return false;
    std::string s = v->AsString();
    if (s.empty()) return false;
    int base = 16;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    unsigned value = 0;
    for (char ch : s) {
        int d = -1;
        if (ch >= '0' && ch <= '9') d = ch - '0';
        else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
        if (d < 0 || d >= base) return false;
        value = value * static_cast<unsigned>(base) + static_cast<unsigned>(d);
        if (value > 0xFFFF) return false;
    }
    out = static_cast<int>(value);
    return true;
}

DeviceCategory KindFromKey(const std::string& k) {
    if (k == "mouse") return DeviceCategory::Mouse;
    if (k == "keyboard") return DeviceCategory::Keyboard;
    if (k == "headset") return DeviceCategory::Headset;
    if (k == "controller" || k == "gamepad") return DeviceCategory::Controller;
    return DeviceCategory::Other;
}

} // namespace

const char* FamilyKey(ProtocolFamily family) {
    switch (family) {
    case PF::Forbidden: return "forbidden";
    case PF::BekenPassive: return "beken_passive";
    case PF::Compx17: return "compx_17b";
    case PF::CompxAresonSplit: return "compx_areson_split";
    case PF::CompxKeyboard: return "compx_kb";
    case PF::SonixKeyboard: return "sonix_kb";
    case PF::LogitechHidpp: return "logitech_hidpp";
    case PF::LogitechG435Holtek: return "logitech_g435_holtek";
    case PF::Razer90: return "razer_90b";
    case PF::RapooPassive: return "rapoo_passive";
    case PF::SonyPassive: return "sony_passive";
    case PF::StandardHid: return "standard_hid";
    case PF::SteelSeriesMouse: return "steelseries_mouse";
    case PF::SteelSeriesHeadset: return "steelseries_headset";
    case PF::CorsairVoid: return "corsair_void";
    case PF::CorsairBragi: return "corsair_bragi";
    case PF::CorsairBragiPassive: return "corsair_bragi_passive";
    case PF::HyperxActive: return "hyperx";
    case PF::HyperxPassive: return "hyperx_passive";
    case PF::AsusRog: return "asus_rog";
    case PF::TelinkFf1c: return "telink_ff1c";
    case PF::MachenikeFeature: return "machenike";
    case PF::RoyuanFeature: return "royuan";
    case PF::SinowealthFeature: return "sinowealth";
    case PF::GloriousPassive: return "glorious_passive";
    case PF::None:
    default: return "none";
    }
}

ProtocolFamily FamilyFromKey(const std::string& key) {
    for (int i = 1; i <= static_cast<int>(kLastProtocolFamily); ++i) {
        const auto f = static_cast<ProtocolFamily>(i);
        if (key == FamilyKey(f)) return f;
    }
    return PF::None;
}

const wchar_t* FamilyLabel(ProtocolFamily family) {
    switch (family) {
    case PF::Forbidden: return L"не трогаем";
    case PF::BekenPassive: return L"Beken / Xenta (пассивно)";
    case PF::Compx17: return L"CompX 17B";
    case PF::CompxAresonSplit: return L"CompX / Areson";
    case PF::CompxKeyboard: return L"CompX клавиатура";
    case PF::SonixKeyboard: return L"SONiX клавиатура";
    case PF::LogitechHidpp: return L"Logitech HID++";
    case PF::LogitechG435Holtek: return L"Logitech G435 rev.2";
    case PF::Razer90: return L"Razer HyperSpeed";
    case PF::RapooPassive: return L"Rapoo (пассивно)";
    case PF::SonyPassive: return L"Sony (пассивно)";
    case PF::StandardHid: return L"Стандартный HID";
    case PF::SteelSeriesMouse: return L"SteelSeries мышь";
    case PF::SteelSeriesHeadset: return L"SteelSeries Arctis";
    case PF::CorsairVoid: return L"Corsair Void";
    case PF::CorsairBragi: return L"Corsair Bragi";
    case PF::CorsairBragiPassive: return L"Corsair HS80 (пассивно)";
    case PF::HyperxActive: return L"HyperX";
    case PF::HyperxPassive: return L"HyperX (пассивно)";
    case PF::AsusRog: return L"ASUS ROG";
    case PF::TelinkFf1c: return L"Telink / EVision";
    case PF::MachenikeFeature: return L"Machenike";
    case PF::RoyuanFeature: return L"ROYUAN";
    case PF::SinowealthFeature: return L"Glorious / WLmouse";
    case PF::GloriousPassive: return L"Glorious (пассивно)";
    case PF::None:
    default: return L"—";
    }
}

PollMode FamilyMode(ProtocolFamily family) {
    switch (family) {
    case PF::BekenPassive:
    case PF::RapooPassive:
    case PF::SonyPassive:
    case PF::CorsairBragiPassive:
    case PF::HyperxPassive:
    case PF::GloriousPassive:
        return PollMode::Passive;
    case PF::StandardHid:
        return PollMode::System;
    default:
        return PollMode::Active;
    }
}

VendorBrand BrandOf(ProtocolFamily family) {
    switch (family) {
    case PF::SteelSeriesMouse:
    case PF::SteelSeriesHeadset:
        return VendorBrand::SteelSeries;
    case PF::CorsairVoid:
    case PF::CorsairBragi:
    case PF::CorsairBragiPassive:
        return VendorBrand::Corsair;
    case PF::HyperxActive:
    case PF::HyperxPassive:
        return VendorBrand::HyperX;
    case PF::AsusRog:
        return VendorBrand::Asus;
    default:
        return VendorBrand::None;
    }
}

bool IsVendorAppProcess(VendorBrand brand, const std::wstring& exeName) {
    const std::wstring s = ToLower(exeName);
    auto starts = [&](const wchar_t* prefix) { return s.rfind(prefix, 0) == 0; };
    switch (brand) {
    case VendorBrand::SteelSeries:
        return starts(L"steelseries");                     // SteelSeriesGG, SteelSeriesEngine, Sonar ...
    case VendorBrand::Corsair:
        return s == L"icue.exe" || starts(L"corsair");     // iCUE, Corsair.Service, CorsairDeviceControlService
    case VendorBrand::HyperX:
        return s.find(L"ngenuity") != std::wstring::npos;  // HyperX NGENUITY
    case VendorBrand::Asus:
        return starts(L"armoury");                         // ArmouryCrate, ArmourySocketServer, ArmourySwAgent
    case VendorBrand::None:
    default:
        return false;
    }
}

const std::vector<DeviceProfile>& BuiltinDeviceProfiles() {
    static const std::vector<DeviceProfile> table = [] {
        std::vector<DeviceProfile> v;
        v.reserve(std::size(kBuiltin));
        for (const auto& s : kBuiltin) v.push_back(FromSpec(s));
        return v;
    }();
    return table;
}

ProfileOverrides ParseDeviceProfilesJson(const std::string& utf8Json) {
    ProfileOverrides out;
    JsonValue root;
    std::string err;
    if (!ParseJson(utf8Json, root, &err) || !root.IsObject()) {
        out.errors.push_back("device_profiles.json: не удалось разобрать JSON");
        return out;
    }
    if (const auto* ver = root.Get("schema_version"); ver && ver->AsInt(1) != 1) {
        out.errors.push_back("device_profiles.json: неизвестная schema_version");
        return out;
    }
    if (const auto* disabled = root.Get("disabled"); disabled && disabled->IsArray()) {
        for (const auto& item : disabled->ArrayItems()) {
            if (item.IsString()) out.disabledIds.push_back(item.AsString());
        }
    }
    const auto* profiles = root.Get("profiles");
    if (!profiles || !profiles->IsArray()) return out;
    for (const auto& item : profiles->ArrayItems()) {
        if (!item.IsObject()) continue;
        DeviceProfile p;
        p.builtin = false;
        p.id = item.Get("id") ? item.Get("id")->AsString() : std::string();
        if (p.id.empty()) {
            out.errors.push_back("профиль без id пропущен");
            continue;
        }
        p.name = Utf8ToWide(item.Get("name") ? item.Get("name")->AsString() : std::string());
        p.kind = KindFromKey(item.Get("kind") ? item.Get("kind")->AsString() : std::string());
        p.family = FamilyFromKey(item.Get("family") ? item.Get("family")->AsString() : std::string());
        if (p.family == PF::None || p.family == PF::Forbidden || p.family == PF::StandardHid) {
            out.errors.push_back("профиль " + p.id + ": недопустимое семейство");
            continue;
        }
        p.priority = std::clamp(item.Get("priority") ? item.Get("priority")->AsInt(60) : 60, 1, 900);
        const JsonValue* match = item.Get("match");
        const JsonValue& m = (match && match->IsObject()) ? *match : item;
        int vid = 0;
        if (!ParseHexOrNumber(m.Get("vid"), vid) || vid == 0) {
            out.errors.push_back("профиль " + p.id + ": нет vid");
            continue;
        }
        p.vid = static_cast<uint16_t>(vid);
        if (const auto* pids = m.Get("pids"); pids && pids->IsArray()) {
            for (const auto& pv : pids->ArrayItems()) {
                int pid = 0;
                if (ParseHexOrNumber(&pv, pid)) p.pids.push_back(static_cast<uint16_t>(pid));
            }
        }
        if (p.pids.empty()) {
            // A user profile must name its PIDs: a whole VID could hit unrelated devices.
            out.errors.push_back("профиль " + p.id + ": нужен список pids");
            continue;
        }
        int up = 0;
        if (ParseHexOrNumber(m.Get("usage_page"), up)) p.usagePage = static_cast<uint16_t>(up);
        int usage = 0;
        if (ParseHexOrNumber(m.Get("usage"), usage)) p.usage = usage;
        if (const auto* v = m.Get("in_len")) p.inLen = v->AsInt(-1);
        if (const auto* v = m.Get("out_len")) p.outLen = v->AsInt(-1);
        if (const auto* v = m.Get("feat_len")) p.featLen = v->AsInt(-1);
        if (const auto* v = m.Get("interface")) p.interfaceNumber = v->AsInt(-1);
        if (const auto* v = item.Get("poll_interval_sec")) p.pollIntervalSec = std::clamp(v->AsInt(0), 0, 3600);
        if (const auto* v = item.Get("warmup_sec")) p.warmupSec = std::clamp(v->AsInt(0), 0, 60);
        if (const auto* params = item.Get("params"); params && params->IsObject()) {
            if (const auto* v = params->Get("scale_x10"); v && v->AsBool(false)) p.flags |= kProfileScaleX10;
            if (const auto* v = params->Get("variant")) p.variant = static_cast<uint8_t>(std::clamp(v->AsInt(0), 0, 15));
        }
        if (const auto* quirks = item.Get("quirks"); quirks && quirks->IsObject()) {
            if (const auto* v = quirks->Get("false_full_on_cable"); v && v->AsBool(false)) p.flags |= kProfileFalseFullOnCable;
        }
        if (p.family == PF::Razer90) p.flags |= kProfileAccessZero;
        out.added.push_back(std::move(p));
    }
    return out;
}

std::vector<DeviceProfile> ComposeProfiles(const ProfileOverrides& overrides) {
    std::vector<DeviceProfile> result;
    for (const auto& p : BuiltinDeviceProfiles()) {
        const bool disabled = std::find(overrides.disabledIds.begin(), overrides.disabledIds.end(), p.id) !=
                              overrides.disabledIds.end();
        if (disabled && p.family != PF::Forbidden) continue;
        result.push_back(p);
    }
    for (const auto& p : overrides.added) result.push_back(p);
    return result;
}

bool ProfileMatches(const DeviceProfile& p, const HidCollectionInfo& c,
                    const std::vector<const HidCollectionInfo*>& siblings) {
    if (p.vid != c.vid) return false;
    if (!p.pids.empty() && std::find(p.pids.begin(), p.pids.end(), c.pid) == p.pids.end()) return false;
    if (p.family == PF::Forbidden && (p.flags & kProfileDeviceLevel)) return true;
    if (p.usagePage != 0 && p.usagePage != c.usagePage) return false;
    if ((p.flags & kProfileVendorPage) && c.usagePage < 0xFF00) return false;
    if (p.usage >= 0 && p.usage != c.usage) return false;
    if (p.inLen >= 0 && p.inLen != c.inLen) return false;
    if (p.outLen >= 0 && p.outLen != c.outLen) return false;
    if (p.featLen >= 0 && p.featLen != c.featLen) return false;
    if (p.minInLen >= 0 && c.inLen < p.minInLen) return false;
    if (p.maxInLen >= 0 && c.inLen > p.maxInLen) return false;
    if (p.interfaceNumber >= 0 && p.interfaceNumber != c.interfaceNumber) return false;
    if (p.flags & kProfileBluetoothOnly) {
        if (!c.bluetooth) return false;
        // Legacy Logitech USB Bluetooth bridges (MX5000/MX5500, PID C70A..C71F) do not speak BLE 0xFF43 HID++.
        if (c.vid == 0x046D && c.pid >= 0xC70Au && c.pid <= 0xC71Fu) return false;
    }
    if (p.flags & kProfileRequireReport11) {
        if (c.inLen < 20 || c.outLen < 20) return false;
        if (!c.HasReportId(HidReportKind::Input, 0x11) || !c.HasReportId(HidReportKind::Output, 0x11)) return false;
    }
    if (!p.excludeProduct.empty() && ToLower(p.excludeProduct) == ToLower(c.productName)) return false;
    if (p.flags & kProfileNeedFF59Companion) {
        const bool hasCompanion = std::any_of(siblings.begin(), siblings.end(), [](const HidCollectionInfo* s) {
            return s && s->usagePage == 0xFF59 && s->usage == 0x0061 && s->inLen == 65 && s->outLen == 65;
        });
        if (!hasCompanion) return false;
    }
    return true;
}

bool IsForbiddenCollection(const HidCollectionInfo& c, const std::vector<DeviceProfile>& profiles) {
    static const std::vector<const HidCollectionInfo*> kNoSiblings;
    for (const auto& p : profiles) {
        if (p.family != PF::Forbidden || (p.flags & kProfileDeviceLevel)) continue;
        if (ProfileMatches(p, c, kNoSiblings)) return true;
    }
    return false;
}

bool PollContext::Claim(uint16_t vid, uint16_t pid, ProtocolFamily family) {
    const uint32_t key = (static_cast<uint32_t>(vid) << 16) | pid;
    auto it = claims_.find(key);
    if (it == claims_.end()) {
        claims_.emplace(key, family);
        return true;
    }
    return it->second == family;
}

bool PollContext::IsClaimed(uint16_t vid, uint16_t pid) const {
    return claims_.count((static_cast<uint32_t>(vid) << 16) | pid) != 0;
}

ProtocolFamily PollContext::Owner(uint16_t vid, uint16_t pid) const {
    const auto it = claims_.find((static_cast<uint32_t>(vid) << 16) | pid);
    return it == claims_.end() ? PF::None : it->second;
}

bool IsExperimentalActiveFamily(ProtocolFamily f) {
    switch (f) {
    case ProtocolFamily::SteelSeriesMouse:
    case ProtocolFamily::SteelSeriesHeadset:
    case ProtocolFamily::CorsairVoid:
    case ProtocolFamily::CorsairBragi:
    case ProtocolFamily::HyperxActive:
    case ProtocolFamily::AsusRog:
    case ProtocolFamily::TelinkFf1c:
    case ProtocolFamily::MachenikeFeature:
    case ProtocolFamily::RoyuanFeature:
    case ProtocolFamily::SinowealthFeature:
        return true;
    default:
        return false;
    }
}

bool IsKnownVendor(const std::vector<DeviceProfile>& profiles, uint16_t vid) {
    return std::any_of(profiles.begin(), profiles.end(), [vid](const DeviceProfile& p) { return p.vid == vid; });
}

std::vector<CollectionAssignment> AssignCollections(
    const std::vector<HidCollectionInfo>& collections,
    const std::vector<DeviceProfile>& profiles,
    PollContext& ctx) {
    std::map<std::wstring, std::vector<const HidCollectionInfo*>> byDevice;
    for (const auto& c : collections) byDevice[c.DeviceKey()].push_back(&c);

    struct Candidate {
        size_t index;
        const DeviceProfile* profile;
    };
    std::vector<Candidate> candidates;
    for (size_t i = 0; i < collections.size(); ++i) {
        const auto& c = collections[i];
        if (IsForbiddenCollection(c, profiles)) continue;
        const auto& siblings = byDevice[c.DeviceKey()];
        const DeviceProfile* best = nullptr;
        for (const auto& p : profiles) {
            if (p.family == PF::Forbidden && !(p.flags & kProfileDeviceLevel)) continue;
            if (!ProfileMatches(p, c, siblings)) continue;
            if (!best || p.priority > best->priority) best = &p;
        }
        if (best) candidates.push_back({i, best});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.profile->priority > b.profile->priority;
    });
    std::vector<CollectionAssignment> out;
    for (const auto& cand : candidates) {
        const auto& c = collections[cand.index];
        if (ctx.Claim(c.vid, c.pid, cand.profile->family)) {
            out.push_back({cand.index, cand.profile});
        }
    }
    std::sort(out.begin(), out.end(), [](const CollectionAssignment& a, const CollectionAssignment& b) {
        return a.index < b.index;
    });
    return out;
}

// Known UPS / power-supply vendors (APC, CyberPower, Eaton/MGE, Liebert/Vertiv): never polled as peripherals.
constexpr uint16_t kUpsVendorIds[] = {0x051D, 0x0764, 0x0463, 0x10AF};

bool IsStandardHidCandidate(const HidCollectionInfo& c, const PollContext& ctx,
                            const std::vector<DeviceProfile>& profiles) {
    if (c.batteryUsages.empty()) return false;
    // 1. Power Device (0x84) / Battery System (0x85) top-level collections (UPS / laptop battery)
    if (IsPowerDeviceCollection(c.usagePage)) return false;
    // 2. System battery class / ACPI / CmBatt / HidBatt / CompBatt
    if (c.isSystemBattery) return false;
    // 3. Known UPS vendors
    if (std::find(std::begin(kUpsVendorIds), std::end(kUpsVendorIds), c.vid) != std::end(kUpsVendorIds)) {
        return false;
    }
    // 4. Already claimed by a dedicated family or owned by ODM/ISP skip VIDs
    if (ctx.IsClaimed(c.vid, c.pid)) return false;
    if (std::find(std::begin(kStandardHidSkipVids), std::end(kStandardHidSkipVids), c.vid) != std::end(kStandardHidSkipVids)) {
        return false;
    }
    // 5. Forbidden collection rules
    if (IsForbiddenCollection(c, profiles)) return false;
    return true;
}

DeviceCategory CategoryFromUsage(uint16_t usagePage, uint16_t usage) {
    if (usagePage == 0x0001) {
        if (usage == 0x0002) return DeviceCategory::Mouse;
        if (usage == 0x0006 || usage == 0x0007) return DeviceCategory::Keyboard;
        if (usage == 0x0004 || usage == 0x0005) return DeviceCategory::Controller;
    }
    return DeviceCategory::Other;
}

bool IsGenericReceiverName(const std::wstring& productName) {
    std::wstring s = ToLower(productName);
    static constexpr const wchar_t* kGeneric[] = {
        L"2.4ghz", L"2.4 ghz", L"2.4g", L"2.4 g", L"wireless", L"receiver", L"dongle", L"usb", L"gaming",
        L"hid", L"device", L"mouse", L"keyboard", L"compx", L"8k", L"4k", L"2k", L"1k", L"ресивер", L"приёмник"};
    for (const wchar_t* g : kGeneric) {
        const std::wstring needle(g);
        size_t pos = 0;
        while ((pos = s.find(needle, pos)) != std::wstring::npos) s.erase(pos, needle.size());
    }
    int meaningful = 0;
    for (wchar_t ch : s) {
        if (std::iswalnum(ch)) ++meaningful;
    }
    return meaningful < 2;
}

// ---- HidCollectionInfo helpers (pure) ----------------------------------------------------

bool HidCollectionInfo::HasReportId(HidReportKind kind, uint8_t id) const {
    const auto& ids = kind == HidReportKind::Input ? inputReportIds
                    : (kind == HidReportKind::Output ? outputReportIds : featureReportIds);
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

std::wstring HidCollectionInfo::DeviceKey() const {
    if (!containerId.empty()) return containerId;
    return L"vidpid:" + FormatVidPid(vid, pid);
}

void ParseHidPathParts(const std::wstring& path, int& interfaceNumber, int& collectionNumber, bool& bluetooth,
                       bool* bluetoothLe) {
    interfaceNumber = -1;
    collectionNumber = -1;
    const std::wstring low = ToLower(path);
    auto readHex2 = [&](size_t pos) -> int {
        if (pos + 2 > low.size()) return -1;
        int v = 0;
        for (size_t i = pos; i < pos + 2; ++i) {
            const wchar_t ch = low[i];
            int d = -1;
            if (ch >= L'0' && ch <= L'9') d = ch - L'0';
            else if (ch >= L'a' && ch <= L'f') d = ch - L'a' + 10;
            if (d < 0) return -1;
            v = v * 16 + d;
        }
        return v;
    };
    if (const size_t mi = low.find(L"&mi_"); mi != std::wstring::npos) interfaceNumber = readHex2(mi + 4);
    if (const size_t col = low.find(L"&col"); col != std::wstring::npos) collectionNumber = readHex2(col + 4);
    // Bluetooth Classic HID ("{00001124-...}") and HID over GATT ("{00001812-...}").
    const bool isBle = low.find(L"00001812-0000-1000-8000-00805f9b34fb") != std::wstring::npos ||
                       low.find(L"bthledevice") != std::wstring::npos;
    if (bluetoothLe) *bluetoothLe = isBle;
    bluetooth = isBle ||
                low.find(L"00001124-0000-1000-8000-00805f9b34fb") != std::wstring::npos ||
                low.find(L"bthenum") != std::wstring::npos;
}

std::wstring Hex4(uint16_t v) {
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring s(4, L'0');
    for (int i = 3; i >= 0; --i) {
        s[static_cast<size_t>(i)] = kHex[v & 0xF];
        v = static_cast<uint16_t>(v >> 4);
    }
    return s;
}

std::wstring Hex2(uint8_t v) {
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring s(2, L'0');
    s[0] = kHex[(v >> 4) & 0xF];
    s[1] = kHex[v & 0xF];
    return s;
}

std::wstring FormatVidPid(uint16_t vid, uint16_t pid) {
    return Hex4(vid) + L":" + Hex4(pid);
}

} // namespace tamado::wireless
