#include "battery/TwsRfcommAdapter.h"

#include <winsock2.h>
#include <ws2bth.h>
#include <windows.h>
#include <bluetoothapis.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <set>

#include "app/I18n.h"

namespace tamado {

namespace {

constexpr DWORD kConnectTimeoutMs      = 2000;
constexpr DWORD kPushReadTimeoutMs     = 3000;
constexpr DWORD kQueryReadTimeoutMs    = 2500;
constexpr DWORD kSelectSliceMs         = 100;
constexpr size_t kMaxStreamBytes       = 4096;
constexpr int64_t kCachedStatusMaxSec  = 15 * 60;

TwsUuid FromWinGuid(const GUID& g) {
    TwsUuid u;
    u.data1 = g.Data1;
    u.data2 = g.Data2;
    u.data3 = g.Data3;
    std::memcpy(u.data4.data(), g.Data4, 8);
    return u;
}

GUID ToWinGuid(const TwsUuid& u) {
    GUID g{};
    g.Data1 = u.data1;
    g.Data2 = u.data2;
    g.Data3 = u.data3;
    std::memcpy(g.Data4, u.data4.data(), 8);
    return g;
}

struct ScopedSocket {
    SOCKET s = INVALID_SOCKET;
    ScopedSocket() = default;
    explicit ScopedSocket(SOCKET sock) : s(sock) {}
    ~ScopedSocket() { Reset(); }
    ScopedSocket(const ScopedSocket&) = delete;
    ScopedSocket& operator=(const ScopedSocket&) = delete;
    void Reset() {
        if (s != INVALID_SOCKET) {
            closesocket(s);
            s = INVALID_SOCKET;
        }
    }
    bool Valid() const { return s != INVALID_SOCKET; }
};

bool IsBusyWsaError(int err) {
    return err == WSAECONNREFUSED || err == WSAEACCES || err == WSAEADDRINUSE || err == WSAECONNRESET;
}

std::vector<TwsUuid> EnumerateInstalledServices(uint64_t bthAddr) {
    std::vector<TwsUuid> out;
    if (bthAddr == 0) return out;
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    info.Address.ullLong = bthAddr;

    DWORD count = 0;
    DWORD rc = BluetoothEnumerateInstalledServices(nullptr, &info, &count, nullptr);
    if ((rc != ERROR_MORE_DATA && rc != ERROR_SUCCESS) || count == 0 || count > 128) {
        return out;
    }
    std::vector<GUID> guids(count);
    rc = BluetoothEnumerateInstalledServices(nullptr, &info, &count, guids.data());
    if (rc != ERROR_SUCCESS) return out;

    out.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        const TwsUuid u = FromWinGuid(guids[i]);
        if (!IsForbiddenRfcommUuid(u)) {
            out.push_back(u);
        }
    }
    return out;
}

bool ConnectRfcomm(uint64_t bthAddr,
                   const TwsRfcommCandidate& cand,
                   const std::atomic<bool>& stopFlag,
                   ScopedSocket& outSock,
                   bool& outBusy) {
    outBusy = false;
    outSock.Reset();
    if (bthAddr == 0 || IsForbiddenRfcommUuid(cand.serviceUuid)) {
        return false;
    }

    ScopedSocket sock(socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM));
    if (!sock.Valid()) return false;

    u_long nonBlocking = 1;
    if (ioctlsocket(sock.s, FIONBIO, &nonBlocking) != 0) {
        return false;
    }

    SOCKADDR_BTH sa{};
    sa.addressFamily = AF_BTH;
    sa.btAddr = static_cast<BTH_ADDR>(bthAddr);
    if (cand.rfcommChannel > 0) {
        sa.port = static_cast<ULONG>(cand.rfcommChannel);
    } else {
        sa.serviceClassId = ToWinGuid(cand.serviceUuid);
        sa.port = BT_PORT_ANY;
    }

    const int rc = connect(sock.s, reinterpret_cast<const sockaddr*>(&sa), sizeof(sa));
    if (rc == 0) {
        outSock.s = sock.s;
        sock.s = INVALID_SOCKET;
        return true;
    }

    const int err = WSAGetLastError();
    if (err != WSAEWOULDBLOCK) {
        outBusy = IsBusyWsaError(err);
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + kConnectTimeoutMs;
    while (!stopFlag.load()) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(kSelectSliceMs, deadline - now));
        fd_set writeSet{};
        fd_set exceptSet{};
        FD_ZERO(&writeSet);
        FD_ZERO(&exceptSet);
        FD_SET(sock.s, &writeSet);
        FD_SET(sock.s, &exceptSet);
        timeval tv{};
        tv.tv_sec = static_cast<long>(slice / 1000);
        tv.tv_usec = static_cast<long>((slice % 1000) * 1000);
        const int sel = select(0, nullptr, &writeSet, &exceptSet, &tv);
        if (sel < 0) return false;
        if (sel == 0) continue;

        int soErr = 0;
        int soLen = sizeof(soErr);
        if (getsockopt(sock.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &soLen) != 0 ||
            soErr != 0 || FD_ISSET(sock.s, &exceptSet)) {
            outBusy = IsBusyWsaError(soErr);
            return false;
        }
        if (FD_ISSET(sock.s, &writeSet)) {
            outSock.s = sock.s;
            sock.s = INVALID_SOCKET;
            return true;
        }
    }
    return false;
}

bool SendAll(SOCKET s, std::span<const uint8_t> data, const std::atomic<bool>& stopFlag) {
    size_t sent = 0;
    const ULONGLONG deadline = GetTickCount64() + 1000;
    while (sent < data.size() && !stopFlag.load()) {
        const int n = send(s, reinterpret_cast<const char*>(data.data() + sent),
                           static_cast<int>(data.size() - sent), 0);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        const int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) return false;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        fd_set writeSet{};
        FD_ZERO(&writeSet);
        FD_SET(s, &writeSet);
        timeval tv{};
        tv.tv_usec = 50 * 1000;
        select(0, nullptr, &writeSet, nullptr, &tv);
    }
    return sent == data.size();
}

// Reads chunks until `tryDecode(buf)` succeeds, the peer closes, timeout expires, or stopFlag is set.
template <typename DecoderFn>
bool RecvUntil(SOCKET s,
               DWORD timeoutMs,
               const std::atomic<bool>& stopFlag,
               std::vector<uint8_t>& buf,
               DecoderFn&& tryDecode) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    uint8_t tmp[512];
    while (!stopFlag.load()) {
        if (!buf.empty() && tryDecode(buf)) return true;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(kSelectSliceMs, deadline - now));

        fd_set readSet{};
        FD_ZERO(&readSet);
        FD_SET(s, &readSet);
        timeval tv{};
        tv.tv_sec = static_cast<long>(slice / 1000);
        tv.tv_usec = static_cast<long>((slice % 1000) * 1000);
        const int sel = select(0, &readSet, nullptr, nullptr, &tv);
        if (sel < 0) return false;
        if (sel == 0) continue;

        const int n = recv(s, reinterpret_cast<char*>(tmp), static_cast<int>(sizeof(tmp)), 0);
        if (n <= 0) {
            if (n == 0) break;
            if (WSAGetLastError() == WSAEWOULDBLOCK) continue;
            break;
        }
        if (buf.size() + static_cast<size_t>(n) > kMaxStreamBytes) {
            const size_t drop = (buf.size() + static_cast<size_t>(n)) - kMaxStreamBytes;
            if (drop >= buf.size()) buf.clear();
            else buf.erase(buf.begin(), buf.begin() + static_cast<ptrdiff_t>(drop));
        }
        buf.insert(buf.end(), tmp, tmp + n);
        if (tryDecode(buf)) return true;
    }
    return false;
}

bool ExchangeSonyMdr(SOCKET s,
                     bool preferV2,
                     const std::wstring& deviceName,
                     const std::atomic<bool>& stopFlag,
                     TwsBatteryStatus& out) {
    uint8_t txSeq = 0;
    bool isV2 = preferV2;
    std::vector<uint8_t> rxBuf;

    auto sendAndWait = [&](std::span<const uint8_t> payload,
                           DWORD waitMs,
                           auto&& onDataFrame) -> bool {
        const auto frame = BuildSonyMdrFrame(0x0Cu, txSeq, payload);
        txSeq = static_cast<uint8_t>(txSeq ^ 1u);
        if (!SendAll(s, frame, stopFlag)) return false;

        bool matched = false;
        const ULONGLONG deadline = GetTickCount64() + waitMs;
        uint8_t tmp[512];
        while (!stopFlag.load() && !matched) {
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(kSelectSliceMs, deadline - now));
            fd_set readSet{};
            FD_ZERO(&readSet);
            FD_SET(s, &readSet);
            timeval tv{};
            tv.tv_sec = static_cast<long>(slice / 1000);
            tv.tv_usec = static_cast<long>((slice % 1000) * 1000);
            const int sel = select(0, &readSet, nullptr, nullptr, &tv);
            if (sel < 0) return false;
            if (sel == 0) continue;

            const int n = recv(s, reinterpret_cast<char*>(tmp), static_cast<int>(sizeof(tmp)), 0);
            if (n <= 0) {
                if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) continue;
                return matched;
            }
            if (rxBuf.size() + static_cast<size_t>(n) > kMaxStreamBytes) {
                rxBuf.clear();
            }
            rxBuf.insert(rxBuf.end(), tmp, tmp + n);

            size_t consumed = 0;
            const auto frames = DecodeSonyMdrFrames(rxBuf, &consumed);
            if (consumed > 0) {
                rxBuf.erase(rxBuf.begin(), rxBuf.begin() + static_cast<ptrdiff_t>(consumed));
            }
            for (const auto& f : frames) {
                if (f.dataType == 0x01u) continue; // ACK
                // Strict Stop-and-Wait ARQ: acknowledge every incoming non-ACK frame immediately.
                const auto ack = BuildSonyAckFrame(f.seq);
                SendAll(s, ack, stopFlag);
                if ((f.dataType == 0x0Cu || f.dataType == 0x0Eu) && onDataFrame(f.payload)) {
                    matched = true;
                }
            }
        }
        return matched;
    };

    // Handshake: CONNECT_GET_PROTOCOL_INFO (0x00 0x00). WH-1000XM4 ignores the very first 00 00,
    // so retry once if no reply arrives.
    const uint8_t protoReq[2] = {0x00u, 0x00u};
    bool handshakeOk = false;
    for (int attempt = 0; attempt < 2 && !handshakeOk && !stopFlag.load(); ++attempt) {
        handshakeOk = sendAndWait(protoReq, 850, [&](std::span<const uint8_t> p) {
            if (!p.empty() && p[0] == 0x01u) {
                if (p.size() >= 8u) isV2 = true;
                else if (p.size() == 4u) isV2 = false;
                return true;
            }
            return false;
        });
    }

    TwsBatteryStatus status{};
    const uint8_t getCmd = isV2 ? 0x22u : 0x10u;
    auto queryBatteryType = [&](uint8_t inqType, DWORD waitMs) -> bool {
        const uint8_t req[2] = {getCmd, inqType};
        return sendAndWait(req, waitMs, [&](std::span<const uint8_t> p) {
            return ParseSonyBatteryPayload(isV2, p, status);
        });
    };

    if (IsSonyTwsName(deviceName)) {
        bool gotLr = queryBatteryType(0x01u, 850);
        if (!gotLr && isV2 && !stopFlag.load()) {
            gotLr = queryBatteryType(0x0Bu, 700);
        }
        if (!stopFlag.load()) {
            if (!queryBatteryType(0x02u, 550) && isV2 && !stopFlag.load()) {
                queryBatteryType(0x0Cu, 450);
            }
        }
        if (!gotLr && !stopFlag.load()) {
            queryBatteryType(0x00u, 600);
        }
    } else {
        if (!queryBatteryType(0x00u, 850) && isV2 && !stopFlag.load()) {
            queryBatteryType(0x0Au, 650);
        }
    }

    if (TwsMainPercent(status) >= 0) {
        out = status;
        return true;
    }
    return false;
}

bool PollCandidate(uint64_t bthAddr,
                   const std::wstring& deviceName,
                   const TwsRfcommCandidate& cand,
                   const std::atomic<bool>& stopFlag,
                   TwsBatteryStatus& out,
                   bool& outBusy) {
    out = {};
    outBusy = false;
    ScopedSocket sock;
    if (!ConnectRfcomm(bthAddr, cand, stopFlag, sock, outBusy)) {
        return false;
    }

    std::vector<uint8_t> rxBuf;
    switch (cand.family) {
    case TwsProtocolFamily::GoogleFastPair:
        // Zero-write passive push: headset pushes [03 03 00 03 L R C] within ~3 s of connect.
        return RecvUntil(sock.s, kPushReadTimeoutMs, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeFastPairBatteryStream(b, out); });

    case TwsProtocolFamily::SamsungGalaxyBuds:
        // Zero-write passive push: earbuds push 0x60 / 0x61 status frame right after connect.
        return RecvUntil(sock.s, kPushReadTimeoutMs, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeSamsungBudsStream(b, out); });

    case TwsProtocolFamily::OppoOnePlusRealme: {
        const auto req = BuildOppoBatteryQuery(0xF0u);
        if (!SendAll(sock.s, req, stopFlag)) return false;
        return RecvUntil(sock.s, kQueryReadTimeoutMs, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeOppoBatteryStream(b, out); });
    }

    case TwsProtocolFamily::HuaweiFreeBuds: {
        const auto reqSimple = BuildHuaweiBatteryQuery(false);
        if (!SendAll(sock.s, reqSimple, stopFlag)) return false;
        if (RecvUntil(sock.s, 1200, stopFlag, rxBuf,
                      [&](std::span<const uint8_t> b) { return DecodeHuaweiBatteryStream(b, out); })) {
            return true;
        }
        if (stopFlag.load()) return false;
        const auto reqTagged = BuildHuaweiBatteryQuery(true);
        if (!SendAll(sock.s, reqTagged, stopFlag)) return false;
        return RecvUntil(sock.s, 1300, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeHuaweiBatteryStream(b, out); });
    }

    case TwsProtocolFamily::NothingCmf: {
        const auto req = BuildNothingBatteryQuery(1u);
        if (!SendAll(sock.s, req, stopFlag)) return false;
        return RecvUntil(sock.s, kQueryReadTimeoutMs, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeNothingBatteryStream(b, out); });
    }

    case TwsProtocolFamily::AnkerSoundcore: {
        const auto req = BuildSoundcoreStateQuery();
        if (!SendAll(sock.s, req, stopFlag)) return false;
        return RecvUntil(sock.s, kQueryReadTimeoutMs, stopFlag, rxBuf,
                         [&](std::span<const uint8_t> b) { return DecodeSoundcoreBatteryStream(b, out); });
    }

    case TwsProtocolFamily::SonyMdrV1:
        return ExchangeSonyMdr(sock.s, false, deviceName, stopFlag, out);

    case TwsProtocolFamily::SonyMdrV2:
        return ExchangeSonyMdr(sock.s, true, deviceName, stopFlag, out);

    case TwsProtocolFamily::Unknown:
    default:
        return false;
    }
}

} // namespace

TwsRfcommAdapter::TwsRfcommAdapter() = default;

TwsRfcommAdapter::~TwsRfcommAdapter() {
    Reset();
    if (wsaReady_) {
        WSACleanup();
        wsaReady_ = false;
    }
}

bool TwsRfcommAdapter::EnsureWinsock() {
    if (wsaReady_) return true;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        wsaReady_ = true;
    }
    return wsaReady_;
}

void TwsRfcommAdapter::Reset() {
    slots_.clear();
}

std::vector<BatteryReading> TwsRfcommAdapter::Query(const std::vector<BatteryReading>& classic,
                                                    bool enabled,
                                                    bool allowActiveSockets,
                                                    bool force,
                                                    const std::atomic<bool>& stopFlag) {
    std::vector<BatteryReading> out;
    if (!enabled || stopFlag.load()) {
        if (!enabled) slots_.clear();
        return out;
    }

    // Track currently connected Classic Bluetooth audio devices with a valid 48-bit MAC.
    std::set<uint64_t> activeAddrs;
    std::vector<const BatteryReading*> targets;
    for (const auto& r : classic) {
        if (!r.isConnected || r.bluetoothAddress == 0) continue;
        if (r.category != DeviceCategory::Headset && r.category != DeviceCategory::Other) continue;
        activeAddrs.insert(r.bluetoothAddress);
        targets.push_back(&r);
    }

    // Drop disconnected devices so reconnecting triggers an immediate fresh read.
    for (auto it = slots_.begin(); it != slots_.end();) {
        if (activeAddrs.count(it->first) == 0) it = slots_.erase(it);
        else ++it;
    }

    if (targets.empty()) return out;

    const ULONGLONG nowTick = GetTickCount64();
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));

    for (const BatteryReading* card : targets) {
        if (stopFlag.load()) break;
        const uint64_t addr = card->bluetoothAddress;
        auto& slot = slots_[addr];

        if (!slot.sdpEnumerated) {
            const auto services = EnumerateInstalledServices(addr);
            slot.candidates = SelectTwsCandidates(card->name, services);
            slot.sdpEnumerated = true;
        }
        if (slot.candidates.empty()) continue;

        if (allowActiveSockets &&
            TwsPollSchedule::ShouldPoll(slot.poll, nowTick, force, slot.lastAttemptTickMs) &&
            EnsureWinsock()) {
            slot.lastAttemptTickMs = nowTick;

            // Try previously working protocol first, then remaining candidates.
            std::vector<TwsRfcommCandidate> order = slot.candidates;
            if (slot.poll.preferredFamily != TwsProtocolFamily::Unknown) {
                std::stable_partition(order.begin(), order.end(), [&](const TwsRfcommCandidate& c) {
                    return c.family == slot.poll.preferredFamily;
                });
            }

            bool ok = false;
            bool anyBusy = false;
            bool samsungBusy = false;
            TwsProtocolFamily winningFamily = TwsProtocolFamily::Unknown;
            TwsBatteryStatus fresh{};

            for (const auto& cand : order) {
                if (stopFlag.load()) break;
                bool busy = false;
                if (PollCandidate(addr, card->name, cand, stopFlag, fresh, busy)) {
                    const int mainPct = TwsMainPercent(fresh);
                    if (mainPct >= 0) {
                        ok = true;
                        winningFamily = cand.family;
                        break;
                    }
                }
                if (busy) {
                    anyBusy = true;
                    if (cand.family == TwsProtocolFamily::SamsungGalaxyBuds) {
                        samsungBusy = true;
                    }
                }
            }

            if (ok) {
                slot.lastStatus = fresh;
                slot.hasStatus = true;
                slot.statusUnixSec = nowSec;
                slot.samsungBusyHint = false;
                TwsPollSchedule::RecordSuccess(slot.poll, winningFamily, nowTick);
            } else if (!stopFlag.load()) {
                slot.samsungBusyHint = samsungBusy;
                TwsPollSchedule::RecordFailure(slot.poll, anyBusy, nowTick);
            }
        }

        // Emit fresh cached status (or a helpful Samsung busy hint when no cached status is fresh).
        if (slot.hasStatus && (nowSec - slot.statusUnixSec) <= kCachedStatusMaxSec) {
            const int pct = TwsMainPercent(slot.lastStatus);
            if (pct >= 0) {
                BatteryReading r;
                r.id = card->id;
                r.containerId = card->containerId;
                r.name = card->name;
                r.category = DeviceCategory::Headset;
                r.source = BatterySource::TwsRfcomm;
                r.accuracy = BatteryAccuracy::Exact;
                r.percent = std::clamp(pct, 0, 100);
                r.isCharging = TwsIsCharging(slot.lastStatus);
                r.isConnected = true;
                r.hasBatteryReport = true;
                r.updatedAtUnixSec = slot.statusUnixSec;
                r.parts = FormatTwsParts(slot.lastStatus);
                r.partList = BuildTwsPartList(slot.lastStatus);
                r.bluetoothAddress = addr;
                out.push_back(std::move(r));
            }
        } else if (slot.samsungBusyHint) {
            BatteryReading r;
            r.id = card->id;
            r.containerId = card->containerId;
            r.name = card->name;
            r.category = DeviceCategory::Headset;
            r.source = BatterySource::TwsRfcomm;
            r.accuracy = BatteryAccuracy::Unknown;
            r.percent = -1;
            r.isConnected = true;
            r.hasBatteryReport = false;
            r.note = Tr("battery.note.samsung_close_app");
            r.bluetoothAddress = addr;
            out.push_back(std::move(r));
        }
    }

    return out;
}

} // namespace tamado
