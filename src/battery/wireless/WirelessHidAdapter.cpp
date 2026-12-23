#include "battery/wireless/WirelessHidAdapter.h"

#include <winioctl.h>
#include <tlhelp32.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <hidclass.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <functional>
#include <thread>

#include "battery/BatteryRegistry.h"
#include "battery/wireless/WirelessHidWave2.h"
#include "battery/wireless/WirelessProtocols.h"
#include "battery/wireless/WirelessProtocolsWave2.h"

namespace tamado::wireless {

struct WirelessHidAdapter::Listener {
    HidHandle handle;
    std::unique_ptr<OverlappedIo> io;
    uint16_t inLen = 0;
    bool used = false;
    bool modelKnown = false;
    uint8_t modelId = 0;
    uint16_t embeddedPid = 0;
    // Change-only pushers (HS80 RGB events, HyperX 0x66 frames): the last state stays valid until the
    // device reports a change or says it is off.
    int stickyPercent = -1;
    bool stickyChargingKnown = false;
    bool stickyCharging = false;
    bool stickyOff = false;
    int64_t stickyAtUnix = 0;  // when the last level / charging frame really arrived
};

struct WirelessHidAdapter::ActiveState {
    ULONGLONG lastPollTick = 0;
    int failures = 0;
    bool everAnswered = false;
    bool razerTxKnown = false;
    uint8_t razerTx = 0;
    uint8_t g435Transmission = 0;
    Wave2State wave2;
    bool used = false;
};

namespace {

struct Job {
    ProtocolFamily family = ProtocolFamily::None;
    const DeviceProfile* profile = nullptr;
    std::vector<const HidCollectionInfo*> cols;
    WirelessHidAdapter::Listener* listener = nullptr;
    WirelessHidAdapter::ActiveState* state = nullptr;
    std::vector<WirelessObservation> obs;
    WirelessJobStatus status;
    int extraMinSec = 0;  // the brand's own software runs: ask at most every 5 minutes
};

std::wstring Ascii(const char* s) {
    return std::wstring(s, s + std::strlen(s));
}

std::wstring DefaultKey(const HidCollectionInfo& c) {
    return c.containerId.empty() ? (L"hid24:" + FormatVidPid(c.vid, c.pid)) : c.containerId;
}

std::wstring NameFor(const DeviceProfile* p, const HidCollectionInfo& c) {
    if (p && p->family == ProtocolFamily::SonyPassive) {
        return c.pid == 0x0DF2 ? std::wstring(L"DualSense Edge") : p->name;
    }
    if (!c.productName.empty() && !IsGenericReceiverName(c.productName)) return c.productName;
    if (p && !p->name.empty()) return p->name;
    return c.productName.empty() ? FormatVidPid(c.vid, c.pid) : c.productName;
}

DeviceCategory CategoryFor(const DeviceProfile* p, const HidCollectionInfo& c) {
    if (p && p->kind != DeviceCategory::Other) return p->kind;
    const DeviceCategory byUsage = CategoryFromUsage(c.usagePage, c.usage);
    return byUsage != DeviceCategory::Other ? byUsage : InferDeviceCategory(c.productName);
}

BatterySource SourceFor(ProtocolFamily f) {
    if (f == ProtocolFamily::SonyPassive) return BatterySource::Gamepad;
    if (f == ProtocolFamily::StandardHid) return BatterySource::HidStandard;
    return BatterySource::Receiver24;
}

WirelessObservation MakeObs(const Job& job, const HidCollectionInfo& c, ObservationKind kind) {
    WirelessObservation o;
    o.logicalKey = DefaultKey(c);
    o.containerId = c.containerId;
    o.name = NameFor(job.profile, c);
    o.category = CategoryFor(job.profile, c);
    o.source = SourceFor(job.family);
    o.kind = kind;
    if (job.profile) {
        o.warmupSec = job.profile->warmupSec;
        o.falseFullOnCable = (job.profile->flags & kProfileFalseFullOnCable) != 0;
    }
    return o;
}

ObservationKind KindOf(const FrameDecode& d) {
    if (d.result == FrameResult::Reading) return ObservationKind::Reading;
    if (d.result == FrameResult::Asleep) return ObservationKind::Asleep;
    return ObservationKind::Silent;
}

std::wstring ResultText(const WirelessObservation& o) {
    switch (o.kind) {
    case ObservationKind::Reading:
        if (o.battery.percent >= 0) {
            return std::to_wstring(o.battery.percent) + L" %" + (o.battery.charging ? L", заряжается" : L"");
        }
        return o.battery.charging ? L"заряжается, уровень неизвестен" : L"уровень неизвестен";
    case ObservationKind::Asleep: return L"устройство спит / выключено";
    case ObservationKind::NotPolled: return L"пропуск (интервал или пауза)";
    case ObservationKind::NoteOnly: return L"не трогаем: " + o.note;
    case ObservationKind::Silent:
    default: return L"нет ответа";
    }
}

bool ShouldPollActive(const WirelessHidAdapter::ActiveState& st, const DeviceProfile* p,
                      const WirelessPollOptions& opt, ULONGLONG now, int extraMinSec = 0) {
    if (!opt.activeAllowed) return false;
    const int minSec = std::max(p ? p->pollIntervalSec : 0, extraMinSec);
    int sec = opt.forceRefresh ? minSec : std::max(opt.globalIntervalSec, minSec);
    if (!st.everAnswered && st.failures > 0) {
        sec = std::max(sec, std::min(3600, 300 << std::min(st.failures - 1, 4)));
    }
    if (st.lastPollTick == 0) return true;
    return now - st.lastPollTick + 2000 >= static_cast<ULONGLONG>(sec) * 1000ULL;
}

void FinishActive(WirelessHidAdapter::ActiveState& st, ObservationKind kind) {
    st.lastPollTick = GetTickCount64();
    if (kind == ObservationKind::Reading || kind == ObservationKind::Asleep) {
        st.everAnswered = true;
        st.failures = 0;
    } else {
        st.failures = std::min(st.failures + 1, 16);
    }
}

// ---- passive: Beken, Rapoo -------------------------------------------------------------------

void RunPassiveListener(Job& job, const WirelessPollOptions& opt) {
    auto& L = *job.listener;
    const auto& c = *job.cols.front();
    if (!L.handle.Valid()) {
        L.handle = OpenHidCollection(c.path, HidAccess::Read, true);  // read-only: zero bytes can be written
        if (!L.handle.Valid()) {
            job.obs.push_back(MakeObs(job, c, ObservationKind::Silent));
            job.status.result = L"нет доступа к коллекции";
            return;
        }
        HidD_SetNumInputBuffers(L.handle.Get(), 64);
        L.io = std::make_unique<OverlappedIo>(opt.stopEvent);
        L.inLen = c.inLen;
    }
    FrameDecode latest;
    const bool rapoo = job.family == ProtocolFamily::RapooPassive;
    const bool sticky = job.family == ProtocolFamily::CorsairBragiPassive || job.family == ProtocolFamily::HyperxPassive;
    // Change-only pushers get a short look; Beken / Rapoo / Glorious send status frames every few seconds.
    const ULONGLONG listenMs = sticky ? 600 : 4000;
    const bool alive = DrainReports(L.handle.Get(), *L.io, L.inLen, GetTickCount64() + listenMs, 600,
        [&](const uint8_t* p, size_t n) {
            const Bytes f(p, n);
            if (job.family == ProtocolFamily::CorsairBragiPassive) {
                BragiEvent ev;
                if (!DecodeBragiEvent(f, ev)) return kFrameSkip;
                if (ev.percent >= 0) L.stickyPercent = ev.percent;
                if (ev.chargingKnown) {
                    L.stickyChargingKnown = true;
                    L.stickyCharging = ev.charging;
                }
                L.stickyOff = false;
                L.stickyAtUnix = static_cast<int64_t>(std::time(nullptr));
                return kFrameUseful;
            }
            if (job.family == ProtocolFamily::HyperxPassive) {
                HyperxEvent ev;
                if (!DecodeHyperx66(f, ev)) return kFrameSkip;
                if (ev.percent >= 0) {
                    L.stickyPercent = ev.percent;
                    L.stickyOff = false;
                }
                if (ev.chargingKnown) {
                    L.stickyChargingKnown = true;
                    L.stickyCharging = ev.charging;
                }
                if (ev.percent >= 0 || ev.chargingKnown) L.stickyAtUnix = static_cast<int64_t>(std::time(nullptr));
                if (ev.linkKnown) L.stickyOff = !ev.linked;
                return kFrameUseful;
            }
            FrameDecode d;
            if (rapoo) d = DecodeRapooFrame(f);
            else if (job.family == ProtocolFamily::GloriousPassive) d = DecodeGloriousI2(f);
            else d = DecodeBekenFrame(f);
            if (d.result == FrameResult::Ignore) return kFrameSkip;
            latest = d;
            return kFrameUseful;
        });
    if (!alive) {
        L.handle.Reset();
        L.io.reset();
    }
    if (sticky && alive) {
        if (L.stickyOff) {
            latest.result = FrameResult::Asleep;
        } else if (L.stickyPercent >= 0 || (L.stickyChargingKnown && L.stickyCharging)) {
            latest.result = FrameResult::Reading;
            latest.battery.percent = L.stickyPercent;
            latest.battery.charging = L.stickyChargingKnown && L.stickyCharging;
            latest.battery.accuracy = BatteryAccuracy::Exact;
        }
    }
    WirelessObservation o = MakeObs(job, c, KindOf(latest));
    o.battery = latest.battery;
    if (sticky && o.kind == ObservationKind::Reading) o.observedAtUnixSec = L.stickyAtUnix;
    if (sticky || job.family == ProtocolFamily::GloriousPassive) {
        // no model / embedded PID keys
    } else if (rapoo) {
        if (latest.battery.embeddedPid) L.embeddedPid = latest.battery.embeddedPid;
        if (L.embeddedPid) o.logicalKey = L"rapoo:" + Hex4(L.embeddedPid);
    } else {
        if (latest.result != FrameResult::Ignore && latest.battery.modelId) {
            L.modelKnown = true;
            L.modelId = latest.battery.modelId;
        }
        if (L.modelKnown) o.logicalKey = L"beken:" + Hex2(L.modelId);
        if (c.pid == 0xFA61) o.battery.transport = LinkTransport::Cable;  // the mouse on its cable
    }
    job.status.result = ResultText(o);
    job.obs.push_back(std::move(o));
}

// ---- passive: Sony --------------------------------------------------------------------------

void RunSony(Job& job, const WirelessPollOptions& opt) {
    const auto& c = *job.cols.front();
    HidHandle h = OpenHidCollection(c.path, HidAccess::Read, true);
    if (!h.Valid()) {
        job.obs.push_back(MakeObs(job, c, ObservationKind::Silent));
        job.status.result = L"нет доступа (занят другой программой?)";
        return;
    }
    OverlappedIo io(opt.stopEvent);
    const SonyModel model = SonyModelFromPid(c.pid);
    const bool bluetooth = c.bluetooth || c.inLen > 64;
    FrameDecode found;
    DrainReports(h.Get(), io, c.inLen, GetTickCount64() + 300, 256, [&](const uint8_t* p, size_t n) {
        const FrameDecode d = DecodeSonyFrame(Bytes(p, n), model, bluetooth);
        if (d.result == FrameResult::Ignore) return kFrameSkip;
        found = d;
        return kFrameFinal;
    });
    WirelessObservation o = MakeObs(job, c, KindOf(found));
    o.battery = found.battery;
    job.status.result = (found.result == FrameResult::Ignore && bluetooth)
        ? std::wstring(L"нет батареи в коротком отчёте Bluetooth (ждём расширенный 0x31/0x11)")
        : ResultText(o);
    job.obs.push_back(std::move(o));
}

// ---- active helpers -----------------------------------------------------------------------

using FrameFn = std::function<int(const uint8_t*, size_t)>;

bool WriteAndWait(HANDLE h, OverlappedIo& io, const uint8_t* req, DWORD len, uint16_t inLen, DWORD waitMs,
                  const FrameFn& onFrame) {
    if (io.Write(h, req, len, GetTickCount64() + 300) != IoStatus::Ok) return false;
    DrainReports(h, io, inLen, GetTickCount64() + waitMs, 64, onFrame);
    return true;
}

// ---- 2. CompX 17B --------------------------------------------------------------------------

FrameDecode RunCompx17(const HidCollectionInfo& c, const WirelessPollOptions& opt, std::wstring& note) {
    FrameDecode power;
    if (c.inLen != kCompxFrameLen || c.outLen != kCompxFrameLen || !c.HasReportId(HidReportKind::Output, 0x08)) {
        note = L"неожиданная форма коллекции — пропуск";
        return power;
    }
    HidHandle h = OpenHidCollection(c.path, HidAccess::ReadWrite, true);
    if (!h.Valid()) {
        note = L"нет доступа к коллекции";
        return power;
    }
    OverlappedIo io(opt.stopEvent);
    enum class Phase { Flush, Connect, Power } phase = Phase::Flush;
    bool connectKnown = false, connected = true;
    const FrameFn onFrame = [&](const uint8_t* p, size_t n) {
        const Bytes f(p, n);
        bool c2 = false;
        if (DecodeCompxConnect(f, c2)) {
            connectKnown = true;
            connected = c2;
            return phase == Phase::Connect ? kFrameFinal : kFrameSkip;
        }
        const FrameDecode d = DecodeCompxPower(f, false);
        if (d.result != FrameResult::Ignore) {
            power = d;  // an answer, or a push of a running vendor app
            return phase == Phase::Power ? kFrameFinal : kFrameSkip;
        }
        return kFrameSkip;
    };
    DrainReports(h.Get(), io, c.inLen, 0, 64, onFrame);
    phase = Phase::Connect;
    const auto connectReq = BuildCompxRequest(kCompxCmdConnect);
    if (!WriteAndWait(h.Get(), io, connectReq.data(), kCompxFrameLen, c.inLen, 400, onFrame)) {
        note = L"запрос не принят";
        return power;
    }
    if (connectKnown && !connected) {
        FrameDecode asleep;
        asleep.result = FrameResult::Asleep;
        return asleep;
    }
    phase = Phase::Power;
    const auto powerReq = BuildCompxRequest(kCompxCmdPower);
    WriteAndWait(h.Get(), io, powerReq.data(), kCompxFrameLen, c.inLen, 500, onFrame);
    return power;
}

// ---- 2. Areson split (feature request, input answer on another collection) ---------------------

FrameDecode RunAreson(const HidCollectionInfo& in, const HidCollectionInfo* feat, bool scaleX10,
                      const WirelessPollOptions& opt, std::wstring& note) {
    FrameDecode power;
    if (!feat) {
        note = L"нет коллекции Feature 17 B с отчётом 0x08 — пропуск";
        return power;
    }
    HidHandle ih = OpenHidCollection(in.path, HidAccess::Read, true);
    HidHandle fh = OpenHidCollection(feat->path, HidAccess::ReadWrite, true);
    if (!fh.Valid()) fh = OpenHidCollection(feat->path, HidAccess::None, true);
    if (!ih.Valid() || !fh.Valid()) {
        note = L"нет доступа к коллекциям";
        return power;
    }
    OverlappedIo io(opt.stopEvent);
    DrainReports(ih.Get(), io, in.inLen, 0, 64, [](const uint8_t*, size_t) { return kFrameSkip; });
    auto req = BuildCompxRequest(kCompxCmdPower);
    if (!io.SetFeature(fh.Get(), req.data(), static_cast<DWORD>(req.size()))) {
        note = L"запрос не принят";
        return power;
    }
    DrainReports(ih.Get(), io, in.inLen, GetTickCount64() + 500, 32, [&](const uint8_t* p, size_t n) {
        const FrameDecode d = DecodeCompxPower(Bytes(p, n), scaleX10);
        if (d.result == FrameResult::Ignore) return kFrameSkip;
        power = d;
        return kFrameFinal;
    });
    return power;
}

// ---- 3. Keyboards: CompX 0x13 0x4A and SONiX 20 01 ---------------------------------------------

template <size_t N>
FrameDecode RunRequestResponse(const HidCollectionInfo& c, const std::array<uint8_t, N>& req, DWORD waitMs,
                               bool retry, FrameDecode (*decode)(Bytes), const WirelessPollOptions& opt,
                               std::wstring& note) {
    FrameDecode result;
    HidHandle h = OpenHidCollection(c.path, HidAccess::ReadWrite, true);
    if (!h.Valid()) {
        note = L"нет доступа к коллекции";
        return result;
    }
    OverlappedIo io(opt.stopEvent);
    const FrameFn onFrame = [&](const uint8_t* p, size_t n) {
        const FrameDecode d = decode(Bytes(p, n));
        if (d.result == FrameResult::Ignore) return kFrameSkip;
        result = d;
        return kFrameFinal;
    };
    DrainReports(h.Get(), io, c.inLen, 0, 64, [](const uint8_t*, size_t) { return kFrameSkip; });
    const int attempts = retry ? 2 : 1;
    for (int i = 0; i < attempts && result.result == FrameResult::Ignore; ++i) {
        if (i > 0 && !SleepOrStop(opt.stopEvent, 200)) break;
        if (!WriteAndWait(h.Get(), io, req.data(), static_cast<DWORD>(N), c.inLen, waitMs, onFrame)) {
            note = L"запрос не принят";
            break;
        }
    }
    return result;
}

// ---- 4. G435 rev.2: exactly four steps --------------------------------------------------------

FrameDecode RunG435(const HidCollectionInfo& c, WirelessHidAdapter::ActiveState& st, const WirelessPollOptions& opt,
                    std::wstring& note) {
    FrameDecode result;
    if (c.inLen != kG435FrameLen || c.outLen != kG435FrameLen || !c.HasReportId(HidReportKind::Output, 0x00)) {
        note = L"неожиданная форма коллекции — пропуск";
        return result;
    }
    HidHandle h = OpenHidCollection(c.path, HidAccess::ReadWrite, true);
    if (!h.Valid()) {
        note = L"нет доступа к коллекции";
        return result;
    }
    OverlappedIo io(opt.stopEvent);
    DrainReports(h.Get(), io, c.inLen, 0, 64, [](const uint8_t*, size_t) { return kFrameSkip; });

    auto send = [&](const std::array<uint8_t, kG435FrameLen>& frame, bool needAck) {
        if (io.Write(h.Get(), frame.data(), kG435FrameLen, GetTickCount64() + 500) != IoStatus::Ok) return false;
        if (!SleepOrStop(opt.stopEvent, 10)) return false;
        std::array<uint8_t, kG435FrameLen> rep{};
        DWORD n = 0;
        const IoStatus s = io.GetReport(h.Get(), IOCTL_HID_GET_INPUT_REPORT, rep.data(), kG435FrameLen,
                                        GetTickCount64() + 500, n);
        if (s != IoStatus::Ok) return !needAck;
        return !needAck || IsG435Ack(Bytes(rep.data(), n > 0 ? n : kG435FrameLen));
    };

    // 1. bridge power saving off
    send(BuildG435PowerSavingOff(), false);
    // 2. remote mode
    st.g435Transmission = NextG435Transmission(st.g435Transmission);
    const bool remoteOk = send(BuildG435SetMode(st.g435Transmission, true), true);
    int mv = -1;
    if (remoteOk) {
        // 3. OTA battery voltage
        st.g435Transmission = NextG435Transmission(st.g435Transmission);
        const uint8_t tr = st.g435Transmission;
        if (send(BuildG435OtaBattery(tr), true)) {
            DrainReports(h.Get(), io, c.inLen, GetTickCount64() + 3000, 200, [&](const uint8_t* p, size_t n) {
                const int v = DecodeG435OtaMillivolts(Bytes(p, n), tr);
                if (v <= 0) return kFrameSkip;
                mv = v;
                return kFrameFinal;
            });
        }
    } else {
        note = L"мост не подтвердил режим";
    }
    // 4. back to local mode, always once remote mode was requested
    st.g435Transmission = NextG435Transmission(st.g435Transmission);
    send(BuildG435SetMode(st.g435Transmission, false), true);

    if (mv > 0) {
        result.result = FrameResult::Reading;
        result.battery.percent = G435MillivoltsToPercent(mv);
        result.battery.millivolts = mv;
        result.battery.accuracy = BatteryAccuracy::Coarse;
    }
    return result;
}

// ---- 5. Razer ---------------------------------------------------------------------------

FrameDecode RunRazer(const HidCollectionInfo& c, WirelessHidAdapter::ActiveState& st, const WirelessPollOptions& opt,
                     std::wstring& note) {
    FrameDecode result;
    if (c.featLen != kRazerReportLen || !c.HasReportId(HidReportKind::Feature, 0x00)) {
        note = L"неожиданная форма коллекции — пропуск";
        return result;
    }
    HidHandle h = OpenHidCollection(c.path, HidAccess::None, true);  // dwDesiredAccess = 0
    if (!h.Valid()) {
        note = L"нет доступа к коллекции";
        return result;
    }
    OverlappedIo io(opt.stopEvent);
    auto transact = [&](uint8_t tx, uint8_t cmd, RazerStatus& status, uint8_t& value) {
        auto req = BuildRazerRequest(tx, cmd);
        if (!io.SetFeature(h.Get(), req.data(), static_cast<DWORD>(req.size()))) return false;
        for (int attempt = 0; attempt < 4; ++attempt) {
            if (!SleepOrStop(opt.stopEvent, 70)) return false;
            std::array<uint8_t, kRazerReportLen> resp{};
            if (!io.GetFeature(h.Get(), resp.data(), static_cast<DWORD>(resp.size()))) return false;
            RazerStatus s{};
            uint8_t v = 0;
            if (!DecodeRazerResponse(Bytes(resp.data(), resp.size()), tx, cmd, s, v)) continue;  // foreign answer
            if (s == RazerStatus::Busy || s == RazerStatus::New) continue;
            status = s;
            value = v;
            return true;
        }
        return false;
    };

    std::vector<uint8_t> txs;
    if (st.razerTxKnown) txs.push_back(st.razerTx);
    for (uint8_t tx : kRazerTransactionIds) {
        if (!st.razerTxKnown || tx != st.razerTx) txs.push_back(tx);
    }
    for (uint8_t tx : txs) {
        RazerStatus status{};
        uint8_t raw = 0;
        if (!transact(tx, kRazerCmdBatteryLevel, status, raw)) continue;
        if (status == RazerStatus::Timeout) {
            result.result = FrameResult::Asleep;
            st.razerTxKnown = true;
            st.razerTx = tx;
            return result;
        }
        if (status != RazerStatus::Ok) continue;
        st.razerTxKnown = true;
        st.razerTx = tx;
        result.result = FrameResult::Reading;
        result.battery.percent = RazerRawToPercent(raw);
        RazerStatus chgStatus{};
        uint8_t chg = 0;
        if (transact(tx, kRazerCmdChargingStatus, chgStatus, chg) && chgStatus == RazerStatus::Ok) {
            result.battery.charging = chg != 0;
        }
        return result;
    }
    return result;
}

// ---- 9. standard HID battery ---------------------------------------------------------------

FrameDecode RunStandardHid(const HidCollectionInfo& c, bool activeAllowed, const WirelessPollOptions& opt,
                           std::wstring& note) {
    FrameDecode result;
    auto apply = [&](ULONG raw, const HidBatteryUsage& u) {
        const int pct = ScaleHidBatteryValue(static_cast<int32_t>(raw), u.logicalMin, u.logicalMax);
        if (pct < 0) return false;
        result.result = pct == 0 ? FrameResult::Asleep : FrameResult::Reading;
        result.battery.percent = pct;
        result.battery.accuracy = BatteryAccuracy::Exact;
        return true;
    };
    const bool hasFeature = std::any_of(c.batteryUsages.begin(), c.batteryUsages.end(),
                                        [](const HidBatteryUsage& u) { return u.kind == HidReportKind::Feature; });
    if (hasFeature && activeAllowed && c.featLen > 0) {
        HidHandle h = OpenHidCollection(c.path, HidAccess::None, true);
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (h.Valid() && HidD_GetPreparsedData(h.Get(), &pp) && pp) {
            OverlappedIo io(opt.stopEvent);
            std::vector<uint8_t> buf(c.featLen, 0);
            for (const auto& u : c.batteryUsages) {
                if (u.kind != HidReportKind::Feature) continue;
                std::fill(buf.begin(), buf.end(), static_cast<uint8_t>(0));
                buf[0] = u.reportId;
                DWORD n = 0;
                if (io.GetReport(h.Get(), IOCTL_HID_GET_FEATURE, buf.data(), c.featLen, GetTickCount64() + 300, n) !=
                    IoStatus::Ok) {
                    continue;
                }
                ULONG raw = 0;
                if (HidP_GetUsageValue(HidP_Feature, u.usagePage, u.linkCollection, u.usage, &raw, pp,
                                       reinterpret_cast<PCHAR>(buf.data()), c.featLen) == HIDP_STATUS_SUCCESS &&
                    apply(raw, u)) {
                    break;
                }
            }
            HidD_FreePreparsedData(pp);
        }
    }
    const bool exclusiveTlc = c.usagePage == 0x0001 && (c.usage == 0x0002 || c.usage == 0x0006);
    const bool hasInput = std::any_of(c.batteryUsages.begin(), c.batteryUsages.end(),
                                      [](const HidBatteryUsage& u) { return u.kind == HidReportKind::Input; });
    if (result.result == FrameResult::Ignore && hasInput && !exclusiveTlc && c.inLen > 0) {
        HidHandle h = OpenHidCollection(c.path, HidAccess::Read, true);
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (h.Valid() && HidD_GetPreparsedData(h.Get(), &pp) && pp) {
            OverlappedIo io(opt.stopEvent);
            DrainReports(h.Get(), io, c.inLen, GetTickCount64() + 300, 128, [&](const uint8_t* p, size_t n) {
                for (const auto& u : c.batteryUsages) {
                    if (u.kind != HidReportKind::Input || n == 0 || p[0] != u.reportId) continue;
                    ULONG raw = 0;
                    std::vector<uint8_t> copy(p, p + n);
                    copy.resize(c.inLen, 0);
                    if (HidP_GetUsageValue(HidP_Input, u.usagePage, u.linkCollection, u.usage, &raw, pp,
                                           reinterpret_cast<PCHAR>(copy.data()), c.inLen) == HIDP_STATUS_SUCCESS &&
                        apply(raw, u)) {
                        return kFrameFinal;
                    }
                }
                return kFrameSkip;
            });
            HidD_FreePreparsedData(pp);
        } else {
            note = L"нет доступа к коллекции";
        }
    }
    return result;
}

void RunActiveJob(Job& job, const std::vector<HidCollectionInfo>& all, const WirelessPollOptions& opt) {
    auto& st = *job.state;
    const HidCollectionInfo& primary = *job.cols.front();
    const ULONGLONG now = GetTickCount64();
    const bool standard = job.family == ProtocolFamily::StandardHid;
    if (!standard && !ShouldPollActive(st, job.profile, opt, now, job.extraMinSec)) {
        WirelessObservation o = MakeObs(job, primary, ObservationKind::NotPolled);
        job.status.result = opt.activeAllowed ? L"пропуск: интервал опроса" : L"пауза (игра или простой ПК)";
        job.obs.push_back(std::move(o));
        return;
    }
    std::wstring note;
    if (IsExperimentalActiveFamily(job.family) && job.profile) {
        st.wave2.vendorAppRunning = job.extraMinSec > 0;
        const auto readings = RunWave2Active(*job.profile, job.cols, st.wave2, opt, note);
        ObservationKind best = ObservationKind::Silent;
        std::wstring text;
        for (const auto& r : readings) {
            WirelessObservation o = MakeObs(job, primary, KindOf(r.decode));
            o.battery = r.decode.battery;
            if (!r.mergeKey.empty()) o.logicalKey = r.mergeKey;
            if (!r.keySuffix.empty()) o.logicalKey = DefaultKey(primary) + L"|" + r.keySuffix;
            if (!r.name.empty()) o.name = r.name;
            if (r.category != DeviceCategory::Other) o.category = r.category;
            if (o.kind == ObservationKind::Reading || (o.kind == ObservationKind::Asleep && best == ObservationKind::Silent)) {
                best = o.kind;
            }
            if (!text.empty()) text += L"; ";
            text += (readings.size() > 1 ? (o.name + L": ") : std::wstring()) + ResultText(o);
            job.obs.push_back(std::move(o));
        }
        if (readings.empty()) {
            job.obs.push_back(MakeObs(job, primary, ObservationKind::Silent));
            text = L"нет ответа";
        }
        FinishActive(st, best);
        if (job.extraMinSec > 0) text += L" (программа бренда открыта — опрос раз в 5 мин)";
        job.status.result = note.empty() ? text : (text + L" (" + note + L")");
        return;
    }
    FrameDecode d;
    switch (job.family) {
    case ProtocolFamily::Compx17:
        d = RunCompx17(primary, opt, note);
        break;
    case ProtocolFamily::CompxAresonSplit: {
        const HidCollectionInfo* feat = nullptr;
        for (const auto& c : all) {
            if (c.DeviceKey() == primary.DeviceKey() && c.interfaceNumber == primary.interfaceNumber &&
                c.featLen == kCompxFrameLen && c.HasReportId(HidReportKind::Feature, 0x08)) {
                feat = &c;
                break;
            }
        }
        d = RunAreson(primary, feat, job.profile && (job.profile->flags & kProfileScaleX10), opt, note);
        break;
    }
    case ProtocolFamily::CompxKeyboard:
        if (primary.inLen == kCompxKbFrameLen && primary.outLen == kCompxKbFrameLen &&
            primary.HasReportId(HidReportKind::Output, 0x13)) {
            d = RunRequestResponse(primary, BuildCompxKbRequest(), 300, true, &DecodeCompxKbFrame, opt, note);
        } else {
            note = L"неожиданная форма коллекции — пропуск";
        }
        break;
    case ProtocolFamily::SonixKeyboard:
        if (primary.inLen == kSonixFrameLen && primary.outLen == kSonixFrameLen &&
            primary.HasReportId(HidReportKind::Output, 0x00)) {
            d = RunRequestResponse(primary, BuildSonixRequest(), 500, true, &DecodeSonixFrame, opt, note);
        } else {
            note = L"неожиданная форма коллекции — пропуск";
        }
        break;
    case ProtocolFamily::LogitechG435Holtek:
        d = RunG435(primary, st, opt, note);
        break;
    case ProtocolFamily::Razer90:
        d = RunRazer(primary, st, opt, note);
        break;
    case ProtocolFamily::StandardHid:
        d = RunStandardHid(primary, ShouldPollActive(st, job.profile, opt, now), opt, note);
        break;
    default:
        break;
    }
    WirelessObservation o = MakeObs(job, primary, KindOf(d));
    o.battery = d.battery;
    if (!standard || KindOf(d) != ObservationKind::Silent) FinishActive(st, o.kind);
    job.status.result = note.empty() ? ResultText(o) : (ResultText(o) + L" (" + note + L")");
    job.obs.push_back(std::move(o));
}

} // namespace

WirelessHidAdapter::WirelessHidAdapter() = default;

WirelessHidAdapter::~WirelessHidAdapter() {
    CloseAll();
}

void WirelessHidAdapter::CloseAll() {
    listeners_.clear();
    active_.clear();
    sanitizer_.Reset();
}

std::vector<WirelessJobStatus> WirelessHidAdapter::LastStatus() const {
    std::lock_guard lock(statusMutex_);
    return lastStatus_;
}

std::vector<BatteryReading> WirelessHidAdapter::Poll(const std::vector<HidCollectionInfo>& collections,
                                                     const std::vector<CollectionAssignment>& assignments,
                                                     const PollContext& ctx,
                                                     const std::vector<DeviceProfile>& profiles,
                                                     const WirelessPollOptions& options,
                                                     const std::atomic<bool>& stop) {
    for (auto& [k, l] : listeners_) l->used = false;
    for (auto& [k, a] : active_) a->used = false;

    std::vector<Job> jobs;
    std::vector<WirelessObservation> notes;
    std::vector<WirelessJobStatus> statuses;
    std::map<std::wstring, size_t> activeJobByDevice;
    std::map<std::wstring, bool> notedDevices;

    auto statusFor = [](const HidCollectionInfo& c, const DeviceProfile* p, ProtocolFamily f) {
        WirelessJobStatus s;
        s.vidPid = FormatVidPid(c.vid, c.pid);
        s.product = c.productName;
        s.profileId = p ? p->id : std::string("standard_hid");
        s.family = f;
        s.interfaceNumber = c.interfaceNumber;
        return s;
    };

    for (const auto& a : assignments) {
        const auto& c = collections[a.index];
        const DeviceProfile* p = a.profile;
        if (!p) continue;
        switch (p->family) {
        case ProtocolFamily::Forbidden: {
            const std::wstring dk = c.DeviceKey();
            if (notedDevices[dk]) break;
            notedDevices[dk] = true;
            WirelessJobStatus s = statusFor(c, p, p->family);
            s.result = L"не трогаем" + (p->note.empty() ? std::wstring() : (L": " + p->note));
            statuses.push_back(std::move(s));
            if (!p->note.empty()) {
                WirelessObservation o;
                o.logicalKey = DefaultKey(c);
                o.containerId = c.containerId;
                o.name = NameFor(p, c);
                o.category = CategoryFor(p, c);
                o.source = BatterySource::Receiver24;
                o.kind = ObservationKind::NoteOnly;
                o.note = p->note;
                notes.push_back(std::move(o));
            }
            break;
        }
        case ProtocolFamily::LogitechHidpp:
            break;  // LogitechHidppAdapter polls these collections
        case ProtocolFamily::BekenPassive:
        case ProtocolFamily::RapooPassive:
        case ProtocolFamily::SonyPassive:
        case ProtocolFamily::CorsairBragiPassive:
        case ProtocolFamily::HyperxPassive:
        case ProtocolFamily::GloriousPassive: {
            Job job;
            job.family = p->family;
            job.profile = p;
            job.cols.push_back(&c);
            job.status = statusFor(c, p, p->family);
            if (p->family != ProtocolFamily::SonyPassive) {
                auto& slot = listeners_[c.path];
                if (!slot) slot = std::make_unique<Listener>();
                slot->used = true;
                job.listener = slot.get();
            }
            jobs.push_back(std::move(job));
            break;
        }
        default: {
            if (IsExperimentalActiveFamily(p->family) && !options.experimentalActive) {
                // Not opened at all; the diagnostics report says why there is no level.
                const std::wstring dk = c.DeviceKey();
                if (!notedDevices[dk]) {
                    notedDevices[dk] = true;
                    WirelessJobStatus s = statusFor(c, p, p->family);
                    s.result = L"экспериментальный опрос выключен в настройках";
                    statuses.push_back(std::move(s));
                }
                break;
            }
            const std::wstring key = c.DeviceKey() + L"|" + Ascii(FamilyKey(p->family));
            auto it = activeJobByDevice.find(key);
            if (it != activeJobByDevice.end()) {
                // Razer: prefer the mouse collection when a device exposes several 91-byte ones.
                Job& existing = jobs[it->second];
                if (p->family == ProtocolFamily::Razer90 && c.usage == 0x0002 && existing.cols.front()->usage != 0x0002) {
                    existing.cols.insert(existing.cols.begin(), &c);
                } else {
                    existing.cols.push_back(&c);
                }
                break;
            }
            Job job;
            job.family = p->family;
            job.profile = p;
            job.cols.push_back(&c);
            job.status = statusFor(c, p, p->family);
            auto& slot = active_[key];
            if (!slot) slot = std::make_unique<ActiveState>();
            slot->used = true;
            job.state = slot.get();
            activeJobByDevice[key] = jobs.size();
            jobs.push_back(std::move(job));
            break;
        }
        }
    }

    // 9. Standard HID fallback on unclaimed devices.
    std::vector<bool> assigned(collections.size(), false);
    for (const auto& a : assignments) assigned[a.index] = true;
    for (size_t i = 0; i < collections.size(); ++i) {
        const auto& c = collections[i];
        if (assigned[i] || !IsStandardHidCandidate(c, ctx, profiles)) continue;
        Job job;
        job.family = ProtocolFamily::StandardHid;
        job.cols.push_back(&c);
        job.status = statusFor(c, nullptr, ProtocolFamily::StandardHid);
        auto& slot = active_[c.path + L"|std"];
        if (!slot) slot = std::make_unique<ActiveState>();
        slot->used = true;
        job.state = slot.get();
        jobs.push_back(std::move(job));
    }

    // Vendor software of the polled brands: one process snapshot at most every 10 minutes, and only
    // while a device of that brand is connected (an idle PC without such devices never looks).
    {
        std::map<VendorBrand, bool> needed;
        for (const auto& job : jobs) {
            const VendorBrand b = BrandOf(job.family);
            if (b != VendorBrand::None && FamilyMode(job.family) == PollMode::Active) needed[b] = true;
        }
        bool newBrand = false;
        for (const auto& kv : needed) newBrand = newBrand || vendorRunning_.find(kv.first) == vendorRunning_.end();
        const ULONGLONG nowTick = GetTickCount64();
        if (!needed.empty() && (newBrand || vendorCheckTick_ == 0 || nowTick - vendorCheckTick_ > 10ULL * 60 * 1000)) {
            vendorCheckTick_ = nowTick;
            std::map<VendorBrand, bool> running;
            for (const auto& kv : needed) running[kv.first] = false;
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe{};
                pe.dwSize = sizeof(pe);
                for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
                    const std::wstring exe(pe.szExeFile);
                    for (auto& [b, isRunning] : running) {
                        if (!isRunning && IsVendorAppProcess(b, exe)) isRunning = true;
                    }
                }
                CloseHandle(snap);
            }
            vendorRunning_ = std::move(running);
        }
        for (auto& job : jobs) {
            const auto it = vendorRunning_.find(BrandOf(job.family));
            if (it != vendorRunning_.end() && it->second) job.extraMinSec = kVendorAppMinIntervalSec;
        }
    }

    // Each device in its own job, all jobs in parallel; every wait has an absolute deadline.
    auto runOne = [&](Job& job) {
        if (stop.load()) return;
        switch (job.family) {
        case ProtocolFamily::BekenPassive:
        case ProtocolFamily::RapooPassive:
        case ProtocolFamily::CorsairBragiPassive:
        case ProtocolFamily::HyperxPassive:
        case ProtocolFamily::GloriousPassive:
            RunPassiveListener(job, options);
            break;
        case ProtocolFamily::SonyPassive:
            RunSony(job, options);
            break;
        default:
            RunActiveJob(job, collections, options);
            break;
        }
    };
    if (jobs.size() == 1) {
        runOne(jobs.front());
    } else if (!jobs.empty()) {
        std::vector<std::thread> threads;
        threads.reserve(jobs.size());
        for (auto& job : jobs) threads.emplace_back([&runOne, &job]() { runOne(job); });
        for (auto& t : threads) t.join();
    }

    for (auto it = listeners_.begin(); it != listeners_.end();) {
        it = it->second->used ? std::next(it) : listeners_.erase(it);
    }
    for (auto it = active_.begin(); it != active_.end();) {
        it = it->second->used ? std::next(it) : active_.erase(it);
    }

    std::vector<WirelessObservation> observations = std::move(notes);
    for (auto& job : jobs) {
        for (auto& o : job.obs) observations.push_back(std::move(o));
        statuses.push_back(std::move(job.status));
    }
    {
        std::lock_guard lock(statusMutex_);
        lastStatus_ = std::move(statuses);
    }
    return sanitizer_.Process(observations, static_cast<int64_t>(std::time(nullptr)));
}

} // namespace tamado::wireless
