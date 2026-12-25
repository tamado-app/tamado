#include "battery/BluetoothClassicAdapter.h"

#include <windows.h>
#include <objbase.h>
#include <bluetoothapis.h>
#include <cfgmgr32.h>
#include <devpropdef.h>

#include <ctime>
#include <cwctype>
#include <map>
#include <string>
#include <vector>

#include "app/I18n.h"
#include "battery/BatteryRegistry.h"

namespace tamado {

namespace {

static constexpr DEVPROPKEY kPropDeviceDesc = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
static constexpr DEVPROPKEY kPropFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
static constexpr DEVPROPKEY kPropContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
static constexpr DEVPROPKEY kPropBluetoothBattery = {
    {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};
static constexpr DEVPROPKEY kPropBluetoothAddress = {
    {0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 1};
static constexpr DEVPROPKEY kPropBluetoothClassOfDevice = {
    {0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 10};
static constexpr DEVPROPKEY kPropAepIsConnected = {
    {0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};

struct RadioDeviceInfo {
    std::wstring name;
    bool connected = false;
    uint32_t classOfDevice = 0;
};

std::wstring FormatMacUpper(const BLUETOOTH_ADDRESS& addr) {
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02X%02X%02X%02X%02X%02X",
               addr.rgBytes[5], addr.rgBytes[4], addr.rgBytes[3],
               addr.rgBytes[2], addr.rgBytes[1], addr.rgBytes[0]);
    return buf;
}

uint64_t ParseMacToBthAddr(const std::wstring& macUpper) {
    if (macUpper.size() != 12) return 0;
    uint64_t val = 0;
    for (wchar_t ch : macUpper) {
        val <<= 4;
        if (ch >= L'0' && ch <= L'9') val |= static_cast<uint64_t>(ch - L'0');
        else if (ch >= L'A' && ch <= L'F') val |= static_cast<uint64_t>(10 + (ch - L'A'));
        else if (ch >= L'a' && ch <= L'f') val |= static_cast<uint64_t>(10 + (ch - L'a'));
        else return 0;
    }
    return val;
}

std::wstring NormalizeMacUpper(const std::wstring& raw) {
    std::wstring out;
    out.reserve(12);
    for (wchar_t ch : raw) {
        if ((ch >= L'0' && ch <= L'9') ||
            (ch >= L'a' && ch <= L'f') ||
            (ch >= L'A' && ch <= L'F')) {
            out.push_back(static_cast<wchar_t>(std::towupper(ch)));
        }
    }
    return out.size() == 12 ? out : std::wstring{};
}

std::wstring ExtractMacFromInstanceId(const std::wstring& instanceId) {
    // Например: BTHENUM\DEV_AABBCCDDEEFF\... или BTHENUM\{...}_LOCALMFG&0000\..._AABBCCDDEEFF
    const size_t devPos = instanceId.find(L"DEV_");
    if (devPos != std::wstring::npos && devPos + 16 <= instanceId.size()) {
        std::wstring mac = NormalizeMacUpper(instanceId.substr(devPos + 4, 12));
        if (!mac.empty()) return mac;
    }
    // Ищем 12 подряд идущих hex-символов после '_' или '&'
    for (size_t i = 0; i + 12 <= instanceId.size(); ++i) {
        if (i > 0 && instanceId[i - 1] != L'_' && instanceId[i - 1] != L'&' && instanceId[i - 1] != L'\\') {
            continue;
        }
        bool ok = true;
        for (size_t j = 0; j < 12; ++j) {
            wchar_t ch = instanceId[i + j];
            if (!((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F'))) {
                ok = false;
                break;
            }
        }
        if (ok && (i + 12 == instanceId.size() || !std::iswalnum(instanceId[i + 12]))) {
            std::wstring mac = NormalizeMacUpper(instanceId.substr(i, 12));
            if (!mac.empty() && mac != L"000000000000") {
                return mac;
            }
        }
    }
    return {};
}

bool ReadDevNodeString(DEVINST devInst, const DEVPROPKEY& key, std::wstring& out) {
    DEVPROPTYPE propType = 0;
    ULONG bufSize = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, nullptr, &bufSize, 0);
    if (cr != CR_BUFFER_SMALL || propType != DEVPROP_TYPE_STRING || bufSize < sizeof(wchar_t)) {
        return false;
    }
    std::vector<wchar_t> buf(bufSize / sizeof(wchar_t) + 1, L'\0');
    cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, reinterpret_cast<PBYTE>(buf.data()), &bufSize, 0);
    if (cr != CR_SUCCESS) return false;
    out = buf.data();
    return !out.empty();
}

bool ReadDevNodeGuid(DEVINST devInst, const DEVPROPKEY& key, std::wstring& out) {
    DEVPROPTYPE propType = 0;
    GUID guid{};
    ULONG bufSize = sizeof(guid);
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, reinterpret_cast<PBYTE>(&guid), &bufSize, 0);
    if (cr != CR_SUCCESS || propType != DEVPROP_TYPE_GUID) {
        return false;
    }
    wchar_t str[64]{};
    if (StringFromGUID2(guid, str, 64) <= 0) return false;
    out = NormalizeContainerId(str);
    return !out.empty();
}

bool ReadDevNodeByte(DEVINST devInst, const DEVPROPKEY& key, uint8_t& out) {
    DEVPROPTYPE propType = 0;
    uint8_t val = 0;
    ULONG bufSize = sizeof(val);
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, &val, &bufSize, 0);
    if (cr != CR_SUCCESS || propType != DEVPROP_TYPE_BYTE) {
        return false;
    }
    out = val;
    return true;
}

bool ReadDevNodeUint32(DEVINST devInst, const DEVPROPKEY& key, uint32_t& out) {
    DEVPROPTYPE propType = 0;
    uint32_t val = 0;
    ULONG bufSize = sizeof(val);
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, reinterpret_cast<PBYTE>(&val), &bufSize, 0);
    if (cr != CR_SUCCESS || propType != DEVPROP_TYPE_UINT32) {
        return false;
    }
    out = val;
    return true;
}

bool ReadDevNodeBool(DEVINST devInst, const DEVPROPKEY& key, bool& out) {
    DEVPROPTYPE propType = 0;
    DEVPROP_BOOLEAN val = DEVPROP_FALSE;
    ULONG bufSize = sizeof(val);
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &propType, reinterpret_cast<PBYTE>(&val), &bufSize, 0);
    if (cr != CR_SUCCESS || propType != DEVPROP_TYPE_BOOLEAN) {
        return false;
    }
    out = (val != DEVPROP_FALSE);
    return true;
}

bool IsGenericPnpName(const std::wstring& name) {
    if (name.empty()) return true;
    return name.find(L"Hands-Free") != std::wstring::npos ||
           name.find(L"Avrcp") != std::wstring::npos ||
           name.find(L"Bluetooth Device") != std::wstring::npos ||
           name.find(L"Служба") != std::wstring::npos;
}

} // namespace

std::vector<BatteryReading> BluetoothClassicAdapter::Query(const std::atomic<bool>& stopFlag) {
    std::vector<BatteryReading> results;
    if (stopFlag.load()) return results;

    // 1. Собираем карту известных Classic Bluetooth устройств и их реальный статус подключения
    std::map<std::wstring, RadioDeviceInfo> radioDevices;
    BLUETOOTH_DEVICE_SEARCH_PARAMS sp{};
    sp.dwSize = sizeof(sp);
    sp.fReturnAuthenticated = TRUE;
    sp.fReturnRemembered = TRUE;
    sp.fReturnConnected = TRUE;
    sp.fReturnUnknown = FALSE;
    sp.fIssueInquiry = FALSE;
    sp.cTimeoutMultiplier = 0;

    BLUETOOTH_DEVICE_INFO devInfo{};
    devInfo.dwSize = sizeof(devInfo);
    HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&sp, &devInfo);
    if (hFind) {
        do {
            if (stopFlag.load()) break;
            const std::wstring mac = FormatMacUpper(devInfo.Address);
            if (!mac.empty()) {
                radioDevices[mac] = RadioDeviceInfo{
                    devInfo.szName,
                    devInfo.fConnected != FALSE,
                    static_cast<uint32_t>(devInfo.ulClassofDevice)
                };
            }
            ZeroMemory(&devInfo, sizeof(devInfo));
            devInfo.dwSize = sizeof(devInfo);
        } while (BluetoothFindNextDevice(hFind, &devInfo));
        BluetoothFindDeviceClose(hFind);
    }

    if (stopFlag.load()) return results;

    // 2. Перечисляем присутствующие PnP-узлы BTHENUM, BTHLE и BTHLEDEVICE и группируем по ContainerId
    struct GroupedNode {
        std::wstring containerId;
        std::wstring mac;
        std::wstring classicMac;
        std::wstring bestName;
        int bestNameScore = -1;
        uint32_t classOfDevice = 0;
        int batteryPercent = -1;
        bool hasBattery = false;
        bool connected = false;
        bool hasClassicPnp = false;
        bool isBlePnp = false;
        bool hasAudioProfile = false;
    };

    std::map<std::wstring, GroupedNode> grouped;
    static constexpr const wchar_t* kEnumerators[] = {L"BTHENUM", L"BTHLE", L"BTHLEDEVICE"};
    for (const wchar_t* enumerator : kEnumerators) {
        if (stopFlag.load()) break;
        const bool isBleEnum = (wcscmp(enumerator, L"BTHENUM") != 0);

        ULONG listChars = 0;
        CONFIGRET cr = CM_Get_Device_ID_List_SizeW(
            &listChars, enumerator, CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT);
        if (cr != CR_SUCCESS || listChars <= 1) {
            continue;
        }

        std::vector<wchar_t> idList(listChars, L'\0');
        cr = CM_Get_Device_ID_ListW(
            enumerator, idList.data(), listChars, CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT);
        if (cr != CR_SUCCESS) {
            continue;
        }

        const wchar_t* cur = idList.data();
        while (cur && *cur != L'\0') {
            if (stopFlag.load()) break;
            const std::wstring instanceId(cur);
            cur += instanceId.size() + 1;

            DEVINST devInst = 0;
            if (CM_Locate_DevNodeW(&devInst, const_cast<PWSTR>(instanceId.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
                continue;
            }

            std::wstring cid;
            ReadDevNodeGuid(devInst, kPropContainerId, cid);

            std::wstring mac;
            std::wstring addrStr;
            if (ReadDevNodeString(devInst, kPropBluetoothAddress, addrStr)) {
                mac = NormalizeMacUpper(addrStr);
            }
            if (mac.empty()) {
                mac = ExtractMacFromInstanceId(instanceId);
            }

            const std::wstring groupKey = !cid.empty() ? cid : (!mac.empty() ? (L"mac:" + mac) : instanceId);
            auto& g = grouped[groupKey];
            if (g.containerId.empty() && !cid.empty()) g.containerId = cid;
            if (g.mac.empty() && !mac.empty()) g.mac = mac;
            if (isBleEnum) {
                g.isBlePnp = true;
            } else {
                g.hasClassicPnp = true;
                if (g.classicMac.empty() && !mac.empty()) g.classicMac = mac;
            }

            bool nodeConnected = false;
            if (!mac.empty()) {
                auto it = radioDevices.find(mac);
                if (it != radioDevices.end()) {
                    nodeConnected = it->second.connected;
                    if (g.classOfDevice == 0 && it->second.classOfDevice != 0) {
                        g.classOfDevice = it->second.classOfDevice;
                    }
                    if (!it->second.name.empty() && g.bestNameScore < 20) {
                        g.bestName = it->second.name;
                        g.bestNameScore = 20;
                    }
                }
            }
            if (g.classOfDevice == 0) {
                uint32_t cod = 0;
                if (ReadDevNodeUint32(devInst, kPropBluetoothClassOfDevice, cod) && cod != 0) {
                    g.classOfDevice = cod;
                }
            }
            if (!g.hasAudioProfile &&
                (instanceId.find(L"0000111E") != std::wstring::npos ||
                 instanceId.find(L"0000111e") != std::wstring::npos ||
                 instanceId.find(L"0000110B") != std::wstring::npos ||
                 instanceId.find(L"0000110b") != std::wstring::npos ||
                 instanceId.find(L"00001108") != std::wstring::npos)) {
                g.hasAudioProfile = true;
            }
            if (!nodeConnected) {
                bool aepConn = false;
                if (ReadDevNodeBool(devInst, kPropAepIsConnected, aepConn)) {
                    nodeConnected = aepConn;
                }
            }
            if (nodeConnected) {
                g.connected = true;
            }

            std::wstring nodeName;
            if (!ReadDevNodeString(devInst, kPropFriendlyName, nodeName)) {
                ReadDevNodeString(devInst, kPropDeviceDesc, nodeName);
            }
            if (!nodeName.empty()) {
                const int score = IsGenericPnpName(nodeName) ? 5 : 15;
                if (score > g.bestNameScore) {
                    g.bestName = nodeName;
                    g.bestNameScore = score;
                }
            }

            uint8_t bat = 0;
            if (ReadDevNodeByte(devInst, kPropBluetoothBattery, bat) && bat <= 100) {
                g.batteryPercent = static_cast<int>(bat);
                g.hasBattery = true;
            }
        }
    }

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    for (const auto& [key, g] : grouped) {
        if (!g.connected) continue;
        // Для чисто BLE PnP-узлов (без Classic BTHENUM) добавляем только если Windows отдала DEVPKEY_Bluetooth_Battery
        if (!g.hasClassicPnp && g.isBlePnp && !g.hasBattery) continue;

        BatteryReading r;
        r.id = !g.containerId.empty() ? g.containerId : (L"btclassic:" + (!g.mac.empty() ? g.mac : key));
        r.containerId = g.containerId;
        r.name = g.bestName.empty() ? Tr("battery.bt_device_fallback") : g.bestName;
        r.category = InferDeviceCategoryFromBluetoothCod(g.classOfDevice);
        if (r.category == DeviceCategory::Other) {
            r.category = InferDeviceCategory(r.name);
        }
        if (r.category == DeviceCategory::Other && g.hasAudioProfile) {
            r.category = DeviceCategory::Headset;
        }
        r.source = BatterySource::BluetoothClassic;
        r.isConnected = true;
        const std::wstring& rfcommMac = !g.classicMac.empty() ? g.classicMac : (g.hasClassicPnp ? g.mac : std::wstring{});
        if (!rfcommMac.empty()) {
            r.bluetoothAddress = ParseMacToBthAddr(rfcommMac);
        }
        if (g.hasBattery && g.batteryPercent >= 0) {
            r.percent = g.batteryPercent;
            r.accuracy = BatteryAccuracy::Coarse;
            r.updatedAtUnixSec = nowSec;
            r.hasBatteryReport = true;
        } else {
            r.percent = -1;
            r.accuracy = BatteryAccuracy::Unknown;
            r.updatedAtUnixSec = 0;
            r.hasBatteryReport = false;
        }
        results.push_back(std::move(r));
    }

    return results;
}

} // namespace tamado
