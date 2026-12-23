#include "battery/wireless/WirelessHidWave2.h"

#include <hidsdi.h>

#include <functional>
#include <memory>

#include "battery/wireless/HidAccess.h"
#include "battery/wireless/WirelessHidAdapter.h"
#include "battery/wireless/WirelessProtocolsWave2.h"

namespace tamado::wireless {

namespace {

using FrameFn = std::function<int(const uint8_t*, size_t)>;
using ColList = std::vector<const HidCollectionInfo*>;

const HidCollectionInfo* Pick(const ColList& cols, const std::function<bool(const HidCollectionInfo&)>& ok) {
    for (const auto* c : cols) {
        if (c && ok(*c)) return c;
    }
    return nullptr;
}

// One output/input request channel on one collection (overlapped, absolute deadlines).
class Channel {
public:
    bool Open(const HidCollectionInfo& c, const WirelessPollOptions& opt) {
        c_ = &c;
        h_ = OpenHidCollection(c.path, HidAccess::ReadWrite, true);
        if (!h_.Valid()) return false;
        io_ = std::make_unique<OverlappedIo>(opt.stopEvent);
        // Stale reports of an earlier poll or of a running vendor app are dropped first.
        DrainReports(h_.Get(), *io_, c.inLen, 0, 64, [](const uint8_t*, size_t) { return kFrameSkip; });
        return true;
    }

    // Drops every buffered input report (late answers to earlier requests).
    void Flush() {
        if (c_ && io_) DrainReports(h_.Get(), *io_, c_->inLen, 0, 64, [](const uint8_t*, size_t) { return kFrameSkip; });
    }

    // Writes one request of exactly the output report length and waits for the answer the callback
    // marks final. Returns false when the request was not written.
    bool Ask(const std::vector<uint8_t>& req, DWORD waitMs, const FrameFn& onFrame) {
        if (!c_ || req.size() != c_->outLen) return false;
        if (io_->Write(h_.Get(), req.data(), static_cast<DWORD>(req.size()), GetTickCount64() + 300) != IoStatus::Ok) {
            return false;
        }
        DrainReports(h_.Get(), *io_, c_->inLen, GetTickCount64() + waitMs, 64, onFrame);
        return true;
    }

private:
    const HidCollectionInfo* c_ = nullptr;
    HidHandle h_;
    std::unique_ptr<OverlappedIo> io_;
};

// Feature report channel: overlapped with a deadline (dwDesiredAccess = 0 is enough for these IOCTLs).
class FeatureChannel {
public:
    FeatureChannel(const HidCollectionInfo& c, const WirelessPollOptions& opt)
        : h_(OpenHidCollection(c.path, HidAccess::ReadWrite, true)), io_(opt.stopEvent) {
        if (!h_.Valid()) h_ = OpenHidCollection(c.path, HidAccess::None, true);
    }
    bool Valid() const { return h_.Valid(); }
    bool Set(const std::vector<uint8_t>& buf) {
        return io_.SetFeature(h_.Get(), buf.data(), static_cast<DWORD>(buf.size()));
    }
    bool Get(uint8_t reportId, size_t len, std::vector<uint8_t>& out) {
        out.assign(len, 0);
        if (out.empty()) return false;
        out[0] = reportId;
        return io_.GetFeature(h_.Get(), out.data(), static_cast<DWORD>(len));
    }

private:
    HidHandle h_;
    OverlappedIo io_;
};

Wave2Reading One(const FrameDecode& d) {
    Wave2Reading r;
    r.decode = d;
    return r;
}

FrameDecode AsleepDecode() {
    FrameDecode d;
    d.result = FrameResult::Asleep;
    return d;
}

std::wstring Key(const wchar_t* brand, uint16_t pid) {
    return std::wstring(brand) + L":" + Hex4(pid);
}

constexpr const wchar_t* kShapeNote = L"неожиданная форма коллекции — пропуск";
constexpr const wchar_t* kAccessNote = L"нет доступа к коллекции";

// ---- SteelSeries (hidapi buffers of rivalcfg / HeadsetControl) ---------------------------------

// The request as Windows needs it: the hidapi buffer as is when the collection declares its report ID
// (0x00 for a collection without IDs); a numbered hidapi buffer on a collection without IDs gets a
// leading 0x00, so the same bytes reach the wire. Empty when the collection does not fit.
std::vector<uint8_t> HidapiReport(const HidCollectionInfo& c, const std::vector<uint8_t>& hidapi) {
    if (hidapi.empty() || c.outLen == 0) return {};
    std::vector<uint8_t> out;
    if (hidapi[0] == 0x00) {
        if (!c.HasReportId(HidReportKind::Output, 0x00)) return {};
        out = hidapi;
    } else if (c.HasReportId(HidReportKind::Output, hidapi[0])) {
        out = hidapi;
    } else if (c.HasReportId(HidReportKind::Output, 0x00)) {
        out.push_back(0x00);
        out.insert(out.end(), hidapi.begin(), hidapi.end());
    } else {
        return {};
    }
    if (out.size() > c.outLen) return {};
    out.resize(c.outLen, 0);
    return out;
}

// hidapi strips the 0x00 report ID of an unnumbered input report; Windows keeps it in buf[0].
Bytes HidapiView(const HidCollectionInfo& c, const uint8_t* p, size_t n) {
    if (n > 0 && c.HasReportId(HidReportKind::Input, 0x00)) return Bytes(p + 1, n - 1);
    return Bytes(p, n);
}

bool SameReading(const FrameDecode& a, const FrameDecode& b) {
    return a.result == b.result && a.battery.percent == b.battery.percent && a.battery.charging == b.battery.charging;
}

std::vector<Wave2Reading> RunSteelMouse(const ColList& cols, const Wave2State& st, const WirelessPollOptions& opt,
                                        std::wstring& note) {
    const SteelMouseModel* model = cols.empty() || !cols.front() ? nullptr : FindSteelMouseModel(cols.front()->pid);
    const bool cable = model && model->cable;
    const std::vector<uint8_t> hidapi = {0x00, cable ? kSteelMouseCmdCable : kSteelMouseCmdDongle};
    const auto* c = Pick(cols, [&](const HidCollectionInfo& x) {
        return !HidapiReport(x, hidapi).empty() && x.HasReportId(HidReportKind::Input, 0x00) && x.inLen >= 3;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    // rivalcfg reads only byte [1] of the first answer. While SteelSeries GG runs, its own answers may
    // arrive on the same collection, so then two identical answers in a row are required.
    auto askOnce = [&]() {
        FrameDecode got;
        ch.Ask(HidapiReport(*c, hidapi), 400, [&](const uint8_t* p, size_t n) {
            const FrameDecode d = DecodeSteelSeriesMouse(HidapiView(*c, p, n), false);
            if (d.result == FrameResult::Ignore) return kFrameSkip;
            got = d;
            return kFrameFinal;
        });
        return got;
    };
    FrameDecode result = askOnce();
    if (st.vendorAppRunning && result.result != FrameResult::Ignore) {
        if (!SleepOrStop(opt.stopEvent, 300) || !SameReading(result, askOnce())) result = {};
    }
    if (cable) result.battery.transport = LinkTransport::Cable;
    Wave2Reading r = One(result);
    r.mergeKey = Key(L"steelseries", model ? model->receiverPid : c->pid);
    return {r};
}

// ---- SteelSeries headsets ------------------------------------------------------------------

std::vector<Wave2Reading> RunArctis(const DeviceProfile& profile, const ColList& cols, const Wave2State& st,
                                    const WirelessPollOptions& opt, std::wstring& note) {
    const auto v = static_cast<ArctisVariant>(profile.variant);
    const auto first = ArctisHidapiRequest(v, 0);
    const auto* c = Pick(cols, [&](const HidCollectionInfo& x) {
        return !HidapiReport(x, first).empty() && x.inLen >= 2;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    auto ask = [&](int step, DWORD waitMs, const std::function<bool(Bytes)>& accept) {
        ch.Ask(HidapiReport(*c, ArctisHidapiRequest(v, step)), waitMs, [&](const uint8_t* p, size_t n) {
            return accept(HidapiView(*c, p, n)) ? kFrameFinal : kFrameSkip;
        });
    };
    FrameDecode result;
    const auto status = [&](Bytes view) {
        const FrameDecode d = DecodeArctisStatus(v, view);
        if (d.result == FrameResult::Ignore) return false;
        result = d;
        return true;
    };
    if (v == ArctisVariant::Arctis7 || v == ArctisVariant::ProWireless) {
        // Link / status first; the battery request is sent only after its answer arrived (never overlapping).
        bool known = false, online = false;
        ask(0, 400, [&](Bytes view) {
            known = v == ArctisVariant::Arctis7 ? DecodeArctis7Link(view, online) : DecodeArctisProStatus(view, online);
            return known;
        });
        if (!known) return {One(result)};
        if (!online) return {One(AsleepDecode())};
        ask(1, 400, status);
        return {One(result)};
    }
    ask(0, 500, status);
    if (v == ArctisVariant::NovaPro && st.vendorAppRunning && result.result != FrameResult::Ignore) {
        // HeadsetControl checks no header here: with GG open, require two identical answers.
        const FrameDecode firstResult = result;
        result = {};
        if (SleepOrStop(opt.stopEvent, 300)) ask(0, 500, status);
        if (!SameReading(firstResult, result)) result = {};
    }
    return {One(result)};
}

// ---- Corsair ------------------------------------------------------------------------------

std::vector<Wave2Reading> RunCorsairVoid(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0xC9) && x.inLen >= 5;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    ch.Ask(BuildCorsairVoidRequest(c->outLen), 500, [&](const uint8_t* p, size_t n) {
        const FrameDecode d = DecodeCorsairVoid(Bytes(p, n));  // stale 0x65 answers are skipped
        if (d.result == FrameResult::Ignore) return kFrameSkip;
        result = d;
        return kFrameFinal;
    });
    return {One(result)};
}

std::vector<Wave2Reading> RunCorsairBragi(const DeviceProfile& profile, const ColList& cols,
                                          const WirelessPollOptions& opt, std::wstring& note) {
    const bool v2 = profile.variant == 2;
    const auto* c = Pick(cols, [&](const HidCollectionInfo& x) {
        if (v2) return x.HasReportId(HidReportKind::Output, 0x00) && x.outLen == 65 && x.inLen >= 8;
        return x.HasReportId(HidReportKind::Output, 0x02) && x.outLen >= 6 && x.inLen >= 8;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    auto get = [&](uint8_t target, uint8_t prop, uint32_t& value, bool needHeadset) {
        BragiReply status = BragiReply::NotReply;
        ch.Ask(BuildBragiGet(target, prop, v2, c->outLen), 500, [&](const uint8_t* p, size_t n) {
            uint32_t v = 0;
            bool fromHeadset = false;
            const BragiReply r = DecodeBragiReply(Bytes(p, n), v, fromHeadset);
            if (r == BragiReply::NotReply || (needHeadset && r == BragiReply::Ok && !fromHeadset)) return kFrameSkip;
            status = r;
            value = v;
            return kFrameFinal;
        });
        return status;
    };
    if (v2) {
        // Wireless V2 receivers answer only after these read-only GETs (receiver firmware and heartbeats).
        uint32_t ignored = 0;
        get(kBragiTargetReceiver, kBragiPropFirmware, ignored, false);
        get(kBragiTargetReceiver, kBragiPropHeartbeat, ignored, false);
        get(kBragiTargetHeadset, kBragiPropHeartbeat, ignored, false);
    }
    FrameDecode result;
    for (int attempt = 0; attempt < 3; ++attempt) {
        // A late heartbeat answer has the same header as the battery answer: flush first (as HeadsetControl).
        ch.Flush();
        uint32_t tenths = 0;
        const BragiReply r = get(kBragiTargetHeadset, kBragiPropBattery, tenths, true);
        if (r == BragiReply::Failed) {
            result = AsleepDecode();  // the receiver has no headset behind it
            break;
        }
        if (r == BragiReply::NotReply) break;
        const int pct = BragiTenthsToPercent(tenths);
        if (pct < 0) continue;  // the receiver sometimes answers with the paired headset ID
        result.result = FrameResult::Reading;
        result.battery.percent = pct;
        result.battery.accuracy = BatteryAccuracy::Exact;
        uint32_t chg = 0;
        if (get(kBragiTargetHeadset, kBragiPropCharging, chg, true) == BragiReply::Ok) result.battery.charging = chg == 1;
        break;
    }
    return {One(result)};
}

// ---- HyperX -------------------------------------------------------------------------------

std::vector<Wave2Reading> RunHyperxAlpha(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0x21) && x.inLen >= 4;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    auto ask = [&](uint8_t cmd, int& value) {
        value = -1;
        ch.Ask(PadReport({0x21, 0xBB, cmd}, c->outLen), 1000, [&](const uint8_t* p, size_t n) {
            uint8_t v = 0;
            if (!DecodeHyperxAlphaReply(Bytes(p, n), cmd, v)) return kFrameSkip;
            value = v;
            return kFrameFinal;
        });
        return value >= 0;
    };
    int link = -1, chg = -1, level = -1;
    if (ask(kHyperxAlphaLink, link) && link == 0x01) return {One(AsleepDecode())};
    FrameDecode result;
    if (ask(kHyperxAlphaCharging, chg) && chg == 1) {
        result.result = FrameResult::Reading;  // the level is not reliable while charging
        result.battery.percent = -1;
        result.battery.charging = true;
        result.battery.accuracy = BatteryAccuracy::Coarse;
        return {One(result)};
    }
    if (ask(kHyperxAlphaBattery, level) && level <= 100) {
        if (level == 0) return {One(AsleepDecode())};  // sporadic false 0 % of some firmwares
        result.result = FrameResult::Reading;
        result.battery.percent = level;
        result.battery.accuracy = BatteryAccuracy::Exact;
    }
    return {One(result)};
}

std::vector<Wave2Reading> RunHyperxNgenuity(const ColList& cols, Wave2State& st, const WirelessPollOptions& opt,
                                            std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0x50) && x.inLen >= 8;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    const bool cable = c->pid == 0x0D97;  // Haste 2 on its cable: always linked
    // Link: 52 01 -> 53 01 <linked>; FF = the receiver is waking the mouse (asked again, up to 4 times).
    int linked = -1;
    if (c->HasReportId(HidReportKind::Output, 0x52)) {
        for (int i = 0; i < 4 && linked < 0; ++i) {
            bool waking = false;
            ch.Ask(PadReport({0x52, 0x01}, c->outLen), 1000, [&](const uint8_t* p, size_t n) {
                const Bytes f(p, n);
                bool l = false;
                if (DecodeHyperxLink(f, l)) {
                    linked = l ? 1 : 0;
                    return kFrameFinal;
                }
                if (IsHyperxWaking(f)) {
                    waking = true;
                    return kFrameFinal;
                }
                return kFrameSkip;
            });
            if (!waking || !SleepOrStop(opt.stopEvent, 30)) break;
        }
    }
    if (linked == 0) {
        st.linkState = 0;
        return {One(AsleepDecode())};
    }
    if (linked == 1 && st.linkState == 0) {
        // Warmup Gate: the first seconds after the link came up report a false ~40 %.
        if (!SleepOrStop(opt.stopEvent, 6000)) return {};
    }
    if (linked == 1) st.linkState = 1;
    FrameDecode result;
    for (int i = 0; i < 4; ++i) {
        bool waking = false;
        ch.Ask(PadReport({0x50, 0x02}, c->outLen), 1000, [&](const uint8_t* p, size_t n) {
            const Bytes f(p, n);
            if (IsHyperxWaking(f)) {
                waking = true;
                return kFrameFinal;
            }
            const FrameDecode d = DecodeHyperxBattery(f);
            if (d.result == FrameResult::Ignore) return kFrameSkip;
            result = d;
            return kFrameFinal;
        });
        if (!waking || !SleepOrStop(opt.stopEvent, 30)) break;
    }
    if (cable) result.battery.transport = LinkTransport::Cable;
    Wave2Reading r = One(result);
    if (c->pid == 0x0F98 || c->pid == 0x0D97) r.mergeKey = Key(L"hyperx", 0x0F98);
    return {r};
}

std::vector<Wave2Reading> RunHyperxCloudII(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0x06) && x.inLen >= 8;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    auto ask = [&](uint8_t cmd, int& value) {
        value = -1;
        ch.Ask(PadReport({0x06, 0xFF, 0xBB, cmd}, c->outLen), 1000, [&](const uint8_t* p, size_t n) {
            uint8_t v = 0;
            if (!DecodeHyperxCloudIIReply(Bytes(p, n), cmd, v)) return kFrameSkip;
            value = v;
            return kFrameFinal;
        });
        return value >= 0;
    };
    FrameDecode result;
    int level = -1, chg = -1;
    if (!ask(kHyperxCloudIIBattery, level) || level > 100) return {One(result)};
    ask(kHyperxCloudIICharging, chg);
    const bool charging = chg == 1;
    if (level == 0 && !charging) return {One(AsleepDecode())};
    result.result = FrameResult::Reading;
    result.battery.percent = level;
    result.battery.charging = charging;
    result.battery.accuracy = BatteryAccuracy::Exact;
    return {One(result)};
}

std::vector<Wave2Reading> RunHyperxFlight(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0x21) && x.inLen >= 5;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    ch.Ask(PadReport({0x21, 0xFF, 0x05}, c->outLen), 1000, [&](const uint8_t* p, size_t n) {
        const FrameDecode d = DecodeHyperxFlight(Bytes(p, n));
        if (d.result == FrameResult::Ignore) return kFrameSkip;
        result = d;
        return kFrameFinal;
    });
    return {One(result)};
}

// ---- ASUS ROG -----------------------------------------------------------------------------

FrameDecode AskAsus(Channel& ch, const HidCollectionInfo& c, uint8_t reportId, uint8_t cmd2, bool steps, bool keyboard,
                    uint16_t kbPid, const WirelessPollOptions& opt, int attempts) {
    FrameDecode result;
    for (int i = 0; i < attempts; ++i) {
        FrameDecode got;
        ch.Ask(PadReport({reportId, 0x12, cmd2}, c.outLen), 600, [&](const uint8_t* p, size_t n) {
            const Bytes f(p, n);
            const FrameDecode d = keyboard ? DecodeAsusOmniKeyboard(f, kbPid == 0x1B06) : DecodeAsusMouse(f, reportId, steps);
            if (d.result == FrameResult::Ignore) return kFrameSkip;
            got = d;
            return kFrameFinal;
        });
        if (got.result != FrameResult::Ignore) result = got;
        // A waking mouse can miss the request or answer 0: G-Helper asks up to three times.
        if (result.result == FrameResult::Reading || !SleepOrStop(opt.stopEvent, 50)) break;
    }
    return result;
}

std::vector<Wave2Reading> RunAsus(const DeviceProfile& profile, const ColList& cols, const WirelessPollOptions& opt,
                                  std::wstring& note) {
    if (profile.variant == 2) {
        // ROG Omni: col01 pair list (report 01), col02 keyboard (02), col03 mouse (03).
        const auto* pairsCol = Pick(cols, [](const HidCollectionInfo& x) { return x.HasReportId(HidReportKind::Output, 0x01); });
        const auto* kbCol = Pick(cols, [](const HidCollectionInfo& x) { return x.HasReportId(HidReportKind::Output, 0x02); });
        const auto* mouseCol = Pick(cols, [](const HidCollectionInfo& x) { return x.HasReportId(HidReportKind::Output, 0x03); });
        if (!pairsCol || pairsCol->inLen < 8) {
            note = L"нет коллекции списка пар — пропуск";
            return {};
        }
        std::vector<uint16_t> pids;
        {
            Channel ch;
            if (!ch.Open(*pairsCol, opt)) {
                note = kAccessNote;
                return {};
            }
            ch.Ask(PadReport({0x01, 0xA0, 0x00, 0x00}, pairsCol->outLen), 1000, [&](const uint8_t* p, size_t n) {
                return DecodeAsusOmniPairs(Bytes(p, n), pids) ? kFrameFinal : kFrameSkip;
            });
        }
        uint16_t kbPid = 0, mousePid = 0;
        for (uint16_t pid : pids) {
            if (AsusOmniKeyboardName(pid)) {
                if (!kbPid) kbPid = pid;
            } else if (!mousePid) {
                mousePid = pid;
            }
        }
        std::vector<Wave2Reading> out;
        if (kbPid && kbCol && kbCol->inLen >= 12) {
            Channel ch;
            if (ch.Open(*kbCol, opt)) {
                Wave2Reading r = One(AskAsus(ch, *kbCol, 0x02, 0x01, false, true, kbPid, opt, 1));
                r.keySuffix = L"omni:" + Hex4(kbPid);
                r.name = AsusOmniKeyboardName(kbPid);
                r.category = DeviceCategory::Keyboard;
                out.push_back(std::move(r));
            }
        }
        if (mousePid && mouseCol && mouseCol->inLen >= 11) {
            Channel ch;
            if (ch.Open(*mouseCol, opt)) {
                const AsusModel* m = FindAsusModel(mousePid);
                Wave2Reading r = One(AskAsus(ch, *mouseCol, 0x03, 0x07, m && m->steps, false, 0, opt, 1));
                r.keySuffix = L"omni:" + Hex4(mousePid);
                r.name = m ? m->name : L"Мышь ROG";
                r.category = DeviceCategory::Mouse;
                out.push_back(std::move(r));
            }
        }
        if (out.empty()) note = pids.empty() ? L"ресивер не вернул список пар" : L"нет известных устройств в паре";
        return out;
    }

    const bool speedNova = profile.variant == 1;
    const uint8_t rid = speedNova ? 0x03 : 0x00;
    const auto* c = Pick(cols, [&](const HidCollectionInfo& x) {
        if (speedNova) return x.HasReportId(HidReportKind::Output, 0x03) && x.outLen >= 12 && x.inLen >= 11;
        return x.HasReportId(HidReportKind::Output, 0x00) && x.outLen == 65 && x.inLen == 65;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    const AsusModel* m = FindAsusModel(c->pid);
    FrameDecode d = AskAsus(ch, *c, rid, 0x07, m && m->steps, false, 0, opt, 3);
    if (m && m->cable) d.battery.transport = LinkTransport::Cable;
    Wave2Reading r = One(d);
    r.mergeKey = Key(L"asus", m ? m->receiverPid : c->pid);
    return {r};
}

// ---- Telink FF1C:0092 ---------------------------------------------------------------------

std::vector<Wave2Reading> RunFf1c(const DeviceProfile& profile, const ColList& cols, Wave2State& st,
                                  const WirelessPollOptions& opt, std::wstring& note) {
    const auto v = static_cast<Ff1cVariant>(profile.variant);
    const auto* c = Pick(cols, [&](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Output, 0x04) && x.inLen >= 10 &&
               x.outLen >= (v == Ff1cVariant::Wlmouse4k ? 32 : 8);
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    Channel ch;
    if (!ch.Open(*c, opt)) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    const int attempts = v == Ff1cVariant::Cherry ? 2 : 1;
    for (int i = 0; i < attempts && result.result == FrameResult::Ignore; ++i) {
        uint16_t seq = 0;
        std::vector<uint8_t> req;
        if (v == Ff1cVariant::EVision) {
            st.ff1cSeq = static_cast<uint16_t>(st.ff1cSeq + 1);
            if (st.ff1cSeq == 0) st.ff1cSeq = 1;
            seq = st.ff1cSeq;
            req = BuildFf1cRequest(v, seq, EvisionVariantByte(c->vid, c->pid), c->outLen);
        } else {
            req = BuildFf1cRequest(v, 0, 0, c->outLen);
            if (v == Ff1cVariant::Wlmouse4k && c->pid == 0xA888) req[1] = req[2] = 0;  // the cable takes the raw request
        }
        const DWORD wait = v == Ff1cVariant::EVision ? 2500 : 400;
        ch.Ask(req, wait, [&](const uint8_t* p, size_t n) {
            const FrameDecode d = DecodeFf1cReply(v, Bytes(p, n), seq);
            if (d.result == FrameResult::Ignore) return kFrameSkip;
            result = d;
            return kFrameFinal;
        });
    }
    Wave2Reading r = One(result);
    if (c->vid == 0x320F && (c->pid == 0x5088 || c->pid == 0x5055)) {
        if (c->pid == 0x5055) r.decode.battery.transport = LinkTransport::Cable;
        r.mergeKey = Key(L"evision", 0x5088);
    } else if (c->vid == 0x36A7) {
        bool cable = false;
        r.mergeKey = Key(L"wlmouse", WlmouseMergePid(c->pid, cable));
        if (cable) r.decode.battery.transport = LinkTransport::Cable;
    }
    return {r};
}

// ---- Feature-report families: Machenike, ROYUAN, Glorious / WLmouse ------------------------

std::vector<Wave2Reading> RunMachenike(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Feature, 0x51) && x.featLen >= 13;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    FeatureChannel h(*c, opt);
    if (!h.Valid()) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    if (h.Set(BuildMachenikeRequest(c->featLen))) {
        for (int i = 0; i < 5 && result.result == FrameResult::Ignore; ++i) {
            if (!SleepOrStop(opt.stopEvent, 40)) break;
            std::vector<uint8_t> buf;
            if (h.Get(0x51, c->featLen, buf)) result = DecodeMachenike(Bytes(buf.data(), buf.size()));
        }
    } else {
        note = L"запрос не принят";
    }
    Wave2Reading r = One(result);
    r.mergeKey = Key(L"machenike", 0xFF4C);
    return {r};
}

std::vector<Wave2Reading> RunRoyuan(const ColList& cols, const WirelessPollOptions& opt, std::wstring& note) {
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Feature, 0x00) && x.featLen == 65;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    FeatureChannel h(*c, opt);
    if (!h.Valid()) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    for (int i = 0; i < 3 && result.result == FrameResult::Ignore; ++i) {
        if (i > 0 && !SleepOrStop(opt.stopEvent, 100)) break;
        if (!h.Set(BuildRoyuanStatusRequest(c->featLen))) {
            note = L"запрос не принят";
            break;
        }
        if (!SleepOrStop(opt.stopEvent, 100)) break;  // the receiver needs ~100 ms to prepare the answer
        std::vector<uint8_t> buf;
        if (h.Get(0x00, c->featLen, buf)) result = DecodeRoyuanStatus(Bytes(buf.data(), buf.size()));
    }
    return {One(result)};
}

std::vector<Wave2Reading> RunSinowealth(const DeviceProfile& profile, const ColList& cols,
                                        const WirelessPollOptions& opt, std::wstring& note) {
    const bool wlmouse = profile.variant == 2;
    const auto* c = Pick(cols, [](const HidCollectionInfo& x) {
        return x.HasReportId(HidReportKind::Feature, 0x00) && x.featLen == 65;
    });
    if (!c) {
        note = kShapeNote;
        return {};
    }
    FeatureChannel h(*c, opt);
    if (!h.Valid()) {
        note = kAccessNote;
        return {};
    }
    FrameDecode result;
    auto query = [&]() { return h.Set(BuildSinowealthQuery(c->featLen)); };
    if (!query()) {
        note = L"запрос не принят";
        return {One(result)};
    }
    if (wlmouse) {
        for (int i = 0; i < 16 && result.result == FrameResult::Ignore; ++i) {
            if (!SleepOrStop(opt.stopEvent, 50)) break;
            std::vector<uint8_t> buf;
            if (h.Get(0x00, c->featLen, buf)) result = DecodeWlmouseReply(Bytes(buf.data(), buf.size()));
        }
    } else {
        for (int round = 0; round < 2; ++round) {
            if (!SleepOrStop(opt.stopEvent, 100)) break;
            std::vector<uint8_t> buf;
            if (!h.Get(0x00, c->featLen, buf)) break;
            const SinoState s = DecodeGloriousReply(Bytes(buf.data(), buf.size()), result);
            if (s != SinoState::Waking || round > 0) break;
            // The mouse is waking up: ask once more after 400 ms.
            if (!SleepOrStop(opt.stopEvent, 400) || !query()) break;
        }
    }
    Wave2Reading r = One(result);
    bool cable = false;
    const uint16_t merge = wlmouse ? WlmouseMergePid(c->pid, cable) : GloriousMergePid(c->pid, cable);
    if (merge) r.mergeKey = Key(wlmouse ? L"wlmouse" : L"glorious", merge);
    if (cable) r.decode.battery.transport = LinkTransport::Cable;
    return {r};
}

} // namespace

std::vector<Wave2Reading> RunWave2Active(const DeviceProfile& profile, const ColList& cols, Wave2State& st,
                                         const WirelessPollOptions& opt, std::wstring& note) {
    switch (profile.family) {
    case ProtocolFamily::SteelSeriesMouse: return RunSteelMouse(cols, st, opt, note);
    case ProtocolFamily::SteelSeriesHeadset: return RunArctis(profile, cols, st, opt, note);
    case ProtocolFamily::CorsairVoid: return RunCorsairVoid(cols, opt, note);
    case ProtocolFamily::CorsairBragi: return RunCorsairBragi(profile, cols, opt, note);
    case ProtocolFamily::HyperxActive:
        switch (static_cast<HyperxVariant>(profile.variant)) {
        case HyperxVariant::Alpha: return RunHyperxAlpha(cols, opt, note);
        case HyperxVariant::Ngenuity: return RunHyperxNgenuity(cols, st, opt, note);
        case HyperxVariant::CloudII: return RunHyperxCloudII(cols, opt, note);
        case HyperxVariant::Flight: return RunHyperxFlight(cols, opt, note);
        case HyperxVariant::None:
        default: return {};
        }
    case ProtocolFamily::AsusRog: return RunAsus(profile, cols, opt, note);
    case ProtocolFamily::TelinkFf1c: return RunFf1c(profile, cols, st, opt, note);
    case ProtocolFamily::MachenikeFeature: return RunMachenike(cols, opt, note);
    case ProtocolFamily::RoyuanFeature: return RunRoyuan(cols, opt, note);
    case ProtocolFamily::SinowealthFeature: return RunSinowealth(profile, cols, opt, note);
    default: return {};
    }
}

} // namespace tamado::wireless
