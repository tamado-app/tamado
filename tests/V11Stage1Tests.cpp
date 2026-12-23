// Tamado v1.1, Stage 1: precise system sensors, short audio names and a clean first run.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "ai/AiQuotaLogic.h"
#include "app/ConfigStore.h"
#include "audio/AudioNaming.h"
#include "sensors/SensorFormat.h"
#include "sensors/SensorMath.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

// ---------------------------------------------------------------------------
// GPU
// ---------------------------------------------------------------------------

void TestGpuInstanceParser() {
    GpuEngineInstance inst{};
    Expect(ParseGpuEngineInstanceName(L"pid_1234_luid_0x00000000_0x0000D1F2_phys_0_eng_3_engtype_3D", inst),
           "GPU: canonical instance name parses");
    Expect(inst.pid == 1234 && inst.luid == 0xD1F2ull && inst.phys == 0 && inst.eng == 3 && inst.engType == L"3D",
           "GPU: canonical fields");

    Expect(ParseGpuEngineInstanceName(L"pid_8_luid_0x00000001_0x0000abcd_phys_1_eng_12_engtype_VideoDecode", inst),
           "GPU: lower-case hex parses");
    Expect(inst.luid == ((1ull << 32) | 0xABCDull) && inst.phys == 1 && inst.eng == 12 && inst.engType == L"VideoDecode",
           "GPU: high part and lower-case hex are combined");

    // A LUID with HighPart = -1 (0xFFFFFFFF) must not sign-extend into the low half.
    Expect(PackLuid(0x1234u, -1) == 0xFFFFFFFF00001234ull, "GPU: PackLuid casts HighPart to uint32 first");
    Expect(ParseGpuEngineInstanceName(L"pid_1_luid_0xFFFFFFFF_0x00001234_phys_0_eng_0_engtype_Copy", inst) &&
               inst.luid == PackLuid(0x1234u, -1),
           "GPU: parsed LUID matches PackLuid for negative HighPart");

    Expect(ParseGpuEngineInstanceName(L"pid_1_luid_0x0_0x1_phys_0_eng_0_engtype_Video Codec_0", inst) &&
               inst.engType == L"Video Codec_0",
           "GPU: engine type with a space is kept whole");

    Expect(!ParseGpuEngineInstanceName(L"_Total", inst), "GPU: _Total is rejected");
    Expect(!ParseGpuEngineInstanceName(L"pid_x_luid_0x0_0x1_phys_0_eng_0_engtype_3D", inst), "GPU: bad pid rejected");
    Expect(!ParseGpuEngineInstanceName(L"pid_1_luid_0x0_0x1_phys_0_eng_0", inst), "GPU: missing engtype rejected");
    Expect(!ParseGpuEngineInstanceName(L"pid_1_luid_0x123456789_0x1_phys_0_eng_0_engtype_3D", inst),
           "GPU: hex overflow rejected");
}

void TestGpuTaskManagerFormula() {
    const uint64_t dgpu = 0x2000;
    const uint64_t igpu = 0x1000;
    const uint64_t soft = 0x3000;

    // The old bug: summing everything (3D 60 + 30 + Copy 5 + Video 2 + iGPU 40) gave 137 -> capped 100%.
    const std::vector<GpuEngineSample> game = {
        {dgpu, 0, 0, 60.0},  // game, 3D engine
        {dgpu, 0, 0, 30.0},  // browser, same 3D engine
        {dgpu, 0, 1, 5.0},   // copy engine
        {dgpu, 0, 4, 2.0},   // video decode
        {igpu, 0, 0, 40.0},  // desktop on the integrated GPU
    };
    const std::vector<uint64_t> both = {igpu, dgpu};
    Expect(ComputeGpuUtilizationPercent(game, both, dgpu) == 90,
           "GPU: preferred dGPU = busiest engine (60+30 on 3D), engines and adapters are not summed");
    Expect(ComputeGpuUtilizationPercent(game, both, 0) == 90, "GPU: no preference -> busiest adapter");
    Expect(ComputeGpuUtilizationPercent(game, both, igpu) == 40, "GPU: preferred iGPU reports its own engine");

    // Two engines of the same index on different physical nodes (linked adapters) are separate.
    const std::vector<GpuEngineSample> linked = {{dgpu, 0, 0, 30.0}, {dgpu, 1, 0, 45.0}};
    Expect(ComputeGpuUtilizationPercent(linked, both, dgpu) == 45, "GPU: phys nodes are separate engines");

    // Software adapters are filtered by the hardware list.
    const std::vector<GpuEngineSample> basicRender = {{soft, 0, 0, 99.0}, {dgpu, 0, 0, 12.0}};
    Expect(ComputeGpuUtilizationPercent(basicRender, both, 0) == 12, "GPU: Microsoft Basic Render is ignored");

    // Idle: no instances at all, or the preferred GPU has none.
    Expect(ComputeGpuUtilizationPercent({}, both, dgpu) == 0, "GPU: empty instance list is idle 0%");
    const std::vector<GpuEngineSample> igpuOnly = {{igpu, 0, 0, 25.0}};
    Expect(ComputeGpuUtilizationPercent(igpuOnly, both, dgpu) == 0, "GPU: sleeping preferred dGPU reads 0%, not iGPU load");

    // Overlapping process sums above 100% are clamped.
    const std::vector<GpuEngineSample> over = {{dgpu, 0, 0, 70.0}, {dgpu, 0, 0, 45.0}};
    Expect(ComputeGpuUtilizationPercent(over, both, dgpu) == 100, "GPU: per-engine sum is clamped to 100");

    // Empty hardware list -> every adapter allowed.
    Expect(ComputeGpuUtilizationPercent(game, {}, 0) == 90, "GPU: empty hardware list allows every adapter");
}

void TestGpuThermalColor() {
    Expect(EvaluateGpuThermalLevel(-1) == MetricLevel::Normal, "GPU color: unknown temperature is calm");
    Expect(EvaluateGpuThermalLevel(0) == MetricLevel::Normal, "GPU color: 0 °C is calm");
    Expect(EvaluateGpuThermalLevel(72) == MetricLevel::Normal, "GPU color: 72 °C in a game is calm");
    Expect(EvaluateGpuThermalLevel(82) == MetricLevel::Normal, "GPU color: 82 °C is calm");
    Expect(EvaluateGpuThermalLevel(83) == MetricLevel::Warning, "GPU color: warn from 83 °C");
    Expect(EvaluateGpuThermalLevel(91) == MetricLevel::Warning, "GPU color: 91 °C warning");
    Expect(EvaluateGpuThermalLevel(92) == MetricLevel::Critical, "GPU color: critical from 92 °C");

    Expect(!IsPlausibleGpuTempC(0) && IsPlausibleGpuTempC(1) && IsPlausibleGpuTempC(119) && !IsPlausibleGpuTempC(120),
           "GPU temp: only 1..119 °C is plausible");
}

// ---------------------------------------------------------------------------
// Disk
// ---------------------------------------------------------------------------

void TestDiskActiveTime() {
    // 1 s interval (10 000 000 x 100 ns), idle 9.5 s-equivalent -> 5% active.
    Expect(ComputeDiskActivePercent(0, 9'500'000, 0, 10'000'000, 12, 0) == 5, "Disk: 5% active");
    Expect(ComputeDiskActivePercent(100, 100, 0, 10'000'000, 40, 1) == 100, "Disk: never idle -> 100%");
    // NVMe queues made "% Disk Time" exceed 100%; the idle formula can never leave 0..100.
    Expect(ComputeDiskActivePercent(0, 12'000'000, 0, 10'000'000, 3, 0) == 0, "Disk: clock skew clamps to 0");
    Expect(ComputeDiskActivePercent(0, 0, 0, 10'000'000, 0, 0) == 0,
           "Disk: no I/O and empty queue is idle even if IdleTime did not advance");
    Expect(ComputeDiskActivePercent(0, 0, 10, 10, 5, 0) == -1, "Disk: zero interval is unusable");
    Expect(ComputeDiskActivePercent(10, 5, 0, 100, 5, 0) == -1, "Disk: idle counter going back is unusable");
}

// ---------------------------------------------------------------------------
// Network
// ---------------------------------------------------------------------------

NetInterfaceSample Nic(uint64_t luid, uint32_t type, bool hardware, uint64_t in, uint64_t out) {
    NetInterfaceSample s{};
    s.luid = luid;
    s.type = type;
    s.operUp = true;
    s.hardware = hardware;
    s.connected = true;
    s.inOctets = in;
    s.outOctets = out;
    return s;
}

bool Contains(const std::vector<size_t>& v, size_t x) {
    for (const size_t i : v) if (i == x) return true;
    return false;
}

void TestNetworkUnderlayFirst() {
    constexpr uint32_t kEthernet = 6;
    constexpr uint32_t kWifi = 71;

    // VPN (Wintun / WireGuard: IF_TYPE_PROP_VIRTUAL, not hardware) on top of Wi-Fi.
    std::vector<NetInterfaceSample> vpn = {
        Nic(1, kWifi, true, 1000, 500),
        Nic(2, kIfTypePropVirtual, false, 900, 450),
        Nic(3, kIfTypeSoftwareLoopback, false, 50, 50),
        Nic(4, kIfTypeTunnel, false, 10, 10),
    };
    auto filterRow = Nic(5, kWifi, true, 1000, 500);
    filterRow.filter = true;  // "WFP Native MAC Layer LightWeight Filter" duplicate of the Wi-Fi row
    vpn.push_back(filterRow);
    auto sel = SelectUnderlayInterfaces(vpn);
    Expect(sel.size() == 1 && Contains(sel, 0), "Net: VPN tunnel, loopback, Teredo and filter rows are not counted");

    // Hyper-V External Switch: the physical NIC carries the traffic, vEthernet is not hardware.
    std::vector<NetInterfaceSample> hyperv = {
        Nic(10, kEthernet, true, 5000, 2000),
        Nic(11, kEthernet, false, 4000, 1500),
    };
    sel = SelectUnderlayInterfaces(hyperv);
    Expect(sel.size() == 1 && Contains(sel, 0), "Net: Hyper-V External Switch counts only the physical NIC");

    // Disconnected physical NIC (cable out) does not block the Wi-Fi link.
    std::vector<NetInterfaceSample> dock = {Nic(20, kEthernet, true, 0, 0), Nic(21, kWifi, true, 100, 100)};
    dock[0].connected = false;
    sel = SelectUnderlayInterfaces(dock);
    Expect(sel.size() == 1 && Contains(sel, 1), "Net: disconnected Ethernet is skipped");

    // Virtual machine: no hardware interface at all -> fallback to the active non-virtual adapter.
    std::vector<NetInterfaceSample> vm = {Nic(30, kEthernet, false, 700, 300), Nic(31, kIfTypePropVirtual, false, 600, 200)};
    sel = SelectUnderlayInterfaces(vm);
    Expect(sel.size() == 1 && Contains(sel, 0), "Net: VM falls back to the non-virtual adapter");

    std::vector<NetInterfaceSample> onlyVirtual = {Nic(40, kIfTypePropVirtual, false, 1, 1)};
    sel = SelectUnderlayInterfaces(onlyVirtual);
    Expect(sel.size() == 1 && Contains(sel, 0), "Net: last resort uses virtual adapters");

    std::vector<NetInterfaceSample> down = {Nic(50, kWifi, true, 1, 1)};
    down[0].operUp = false;
    Expect(SelectUnderlayInterfaces(down).empty(), "Net: interfaces that are down are never counted");
}

void TestNetworkDelta() {
    constexpr uint32_t kWifi = 71;
    std::vector<NetCounterState> prev;
    std::vector<NetInterfaceSample> rows = {Nic(1, kWifi, true, 1000, 400), Nic(2, kWifi, true, 50, 50)};
    const std::vector<size_t> both = {0, 1};

    NetDelta d = AccumulateNetworkDelta(rows, both, prev);
    Expect(d.rxBytes == 0 && d.txBytes == 0 && prev.size() == 2, "Net delta: first tick only stores the baseline");

    rows[0].inOctets = 3000;
    rows[0].outOctets = 900;
    rows[1].inOctets = 10;  // counter reset after reconnect
    d = AccumulateNetworkDelta(rows, both, prev);
    Expect(d.rxBytes == 2000 && d.txBytes == 500, "Net delta: per-LUID delta, a reset counter contributes 0");

    // Order of the interface table changes: keyed by LUID, not by position.
    std::vector<NetInterfaceSample> swapped = {rows[1], rows[0]};
    swapped[1].inOctets = 3100;
    d = AccumulateNetworkDelta(swapped, both, prev);
    Expect(d.rxBytes == 100, "Net delta: stable LUID key survives table reordering");
}

// ---------------------------------------------------------------------------
// Top processes
// ---------------------------------------------------------------------------

ProcessSample Proc(uint32_t pid, uint64_t created, uint64_t cycles, uint64_t privMb, const wchar_t* name) {
    ProcessSample p{};
    p.pid = pid;
    p.createTime = created;
    p.cycleTime = cycles;
    p.privateWorkingSet = privMb * 1024ull * 1024ull;
    p.imageName = name;
    return p;
}

void TestTopProcesses() {
    std::vector<ProcessCycleState> prev;
    const uint32_t self = 900;
    std::vector<ProcessSample> t0 = {
        Proc(0, 0, 1000, 0, L""),                // System Idle Process
        Proc(4, 0, 100, 0, L"System"),
        Proc(120, 1, 0, 900, L"Memory Compression"),
        Proc(200, 5, 100, 300, L"chrome.exe"),
        Proc(201, 6, 100, 200, L"Chrome.exe"),
        Proc(300, 7, 100, 400, L"Game.exe"),
        Proc(self, 8, 100, 30, L"Tamado.exe"),
        Proc(400, 9, 100, 50, L"svchost.exe"),
    };
    TopProcessesResult r = RankTopProcesses(t0, prev, self);
    Expect(!r.hasCpuBaseline && r.topCpu.empty(), "Top: no CPU list before a baseline exists");
    Expect(r.topRam.size() == 3 && r.topRam[0].name == L"chrome" && r.topRam[0].privateWorkingSet == 500ull * 1024 * 1024,
           "Top RAM: chrome processes merged case-insensitively, .exe stripped");
    Expect(r.topRam[1].name == L"Game" && r.topRam[2].name == L"svchost",
           "Top RAM: Memory Compression is never ranked");

    // +1 s: idle 6000, chrome 1000+1000, game 1500, Tamado 400, svchost 100 -> total 10 000.
    std::vector<ProcessSample> t1 = {
        Proc(0, 0, 7000, 0, L""),
        Proc(4, 0, 100, 0, L"System"),
        Proc(120, 1, 0, 900, L"Memory Compression"),
        Proc(200, 5, 1100, 300, L"chrome.exe"),
        Proc(201, 6, 1100, 200, L"Chrome.exe"),
        Proc(300, 7, 1600, 400, L"Game.exe"),
        Proc(self, 8, 500, 30, L"Tamado.exe"),
        Proc(400, 9, 200, 50, L"svchost.exe"),
    };
    r = RankTopProcesses(t1, prev, self);
    Expect(r.hasCpuBaseline && r.topCpu.size() == 3, "Top CPU: three winners after the baseline");
    Expect(r.topCpu[0].name == L"chrome" && std::abs(r.topCpu[0].cpuPercent - 20.0) < 1e-6,
           "Top CPU: chrome 2000 / 10000 cycles = 20%");
    Expect(r.topCpu[1].name == L"Game" && std::abs(r.topCpu[1].cpuPercent - 15.0) < 1e-6, "Top CPU: game 15%");
    Expect(r.topCpu[2].name == L"svchost" && std::abs(r.topCpu[2].cpuPercent - 1.0) < 1e-6,
           "Top CPU: Tamado itself is never ranked (observer effect)");

    // PID reuse: the same PID with a new CreateTime must not produce a huge delta.
    std::vector<ProcessSample> t2 = {
        Proc(0, 0, 8000, 0, L""),
        Proc(300, 99, 50, 10, L"Other.exe"),
    };
    r = RankTopProcesses(t2, prev, self);
    Expect(r.topCpu.empty(), "Top CPU: a reused PID is a new process without a delta");
}

// ---------------------------------------------------------------------------
// Audio device names
// ---------------------------------------------------------------------------

std::wstring Short(const wchar_t* desc, const wchar_t* iface, const wchar_t* friendly, AudioBus bus,
                   AudioFormFactor ff = AudioFormFactor::Unknown) {
    AudioNameSource src;
    src.deviceDesc = desc;
    src.interfaceName = iface;
    src.friendlyName = friendly;
    src.bus = bus;
    src.formFactor = ff;
    return FormatShortAudioDeviceName(src);
}

void TestAudioShortNames() {
    // The friend's screenshot: "Наушники гар..." -> "G435".
    Expect(Short(L"Наушники гарнитуры", L"G435 Wireless Gaming Headset", L"Наушники гарнитуры (G435 Wireless Gaming Headset)",
                 AudioBus::Usb, AudioFormFactor::Headphones) == L"G435",
           "Audio: G435 Wireless Gaming Headset -> G435");
    Expect(Short(L"Микрофон гарнитуры", L"G435 Wireless Gaming Headset", L"", AudioBus::Usb, AudioFormFactor::Headset) == L"G435",
           "Audio: G435 microphone -> G435");

    // The PC's own codec keeps the clear category.
    Expect(Short(L"Динамики", L"Realtek(R) Audio", L"Динамики (Realtek(R) Audio)", AudioBus::Internal) == L"Динамики",
           "Audio: internal Realtek speakers stay Динамики");
    Expect(Short(L"Динамики", L"Senary Audio", L"Динамики (Senary Audio)", AudioBus::Internal) == L"Динамики",
           "Audio: internal Senary speakers stay Динамики");
    Expect(Short(L"Microphone Array", L"AMD Audio Device", L"Microphone Array (AMD Audio Device)", AudioBus::Internal) ==
               L"Микрофон",
           "Audio: built-in Microphone Array is shortened cleanly without clipping");
    Expect(Short(L"Internal Microphone", L"Intel(R) Smart Sound Technology", L"", AudioBus::Internal) == L"Микрофон",
           "Audio: Internal Microphone -> Микрофон");
    Expect(Short(L"Микрофонный массив", L"Realtek(R) Audio", L"", AudioBus::Internal) == L"Микрофон",
           "Audio: Микрофонный массив -> Микрофон");
    Expect(Short(L"Digital Audio (S/PDIF)", L"Realtek(R) Audio", L"", AudioBus::Internal) == L"S/PDIF",
           "Audio: Digital Audio (S/PDIF) -> S/PDIF");
    Expect(Short(L"Динамики (2)", L"Realtek(R) Audio", L"", AudioBus::Internal) == L"Динамики",
           "Audio: Windows duplicate counter (2) is removed");
    // An external card with a Realtek chip (unknown bus): product name.
    Expect(Short(L"Динамики", L"Realtek(R) Audio", L"", AudioBus::Other) == L"Realtek",
           "Audio: Realtek(R) Audio -> Realtek outside the internal bus");

    Expect(Short(L"Динамики", L"2- USB PnP Sound Device", L"", AudioBus::Usb) == L"USB PnP",
           "Audio: 2- USB PnP Sound Device -> USB PnP");
    Expect(Short(L"Наушники", L"", L"Наушники (Arctis 7 Game)", AudioBus::Usb) == L"Arctis 7 Game",
           "Audio: product taken from the friendly name when the interface name is missing");
    Expect(Short(L"Головной телефон", L"UGREEN HiTune Max5c Hands-Free AG Audio", L"", AudioBus::Bluetooth,
                 AudioFormFactor::Headset) == L"UGREEN HiTune Max5c",
           "Audio: Bluetooth Hands-Free AG Audio tail is removed");
    Expect(Short(L"Динамики", L"Audio Device", L"", AudioBus::Usb) == L"Динамики",
           "Audio: a bare generic product word falls back to the category");

    // Names that must be kept exactly.
    Expect(Short(L"Мои колонки", L"Realtek(R) Audio", L"Мои колонки (Realtek(R) Audio)", AudioBus::Internal) == L"Мои колонки",
           "Audio: a user rename is kept");
    Expect(Short(L"Desk Audio", L"USB Audio Device", L"", AudioBus::Usb) == L"Desk Audio",
           "Audio: a user rename is not 'cleaned' of the word Audio");
    Expect(Short(L"Q24V4W1G5", L"AMD High Definition Audio Device", L"Q24V4W1G5 (AMD High Definition Audio Device)",
                 AudioBus::Internal, AudioFormFactor::DigitalAudioDisplay) == L"Q24V4W1G5",
           "Audio: HDMI monitor keeps its name");
    Expect(Short(L"2 - Q24V4W1G5", L"AMD High Definition Audio Device", L"", AudioBus::Internal) == L"Q24V4W1G5",
           "Audio: numbered HDMI monitor loses only the counter");
    Expect(Short(L"SteelSeries Sonar - Gaming", L"SteelSeries Sonar Virtual Audio Device",
                 L"SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)", AudioBus::Virtual) ==
               L"SteelSeries Sonar - Gaming",
           "Audio: SteelSeries Sonar channel is kept");
    Expect(Short(L"", L"", L"", AudioBus::Other) == L"Устройство", "Audio: nothing known -> Устройство");

    Expect(CleanAudioName(L"Intel\u00AE Smart Sound Technology (SST)") == L"Intel Smart Sound Technology",
           "Audio clean: ® and (SST) removed");
    Expect(CleanAudioName(L"3-D Sound") == L"3-D Sound", "Audio clean: 3-D is not a Windows counter");
    Expect(CleanAudioName(L"Audio") == L"Audio", "Audio clean: safeguard never empties a name");
    Expect(IsTemplateAudioCategory(L"НАУШНИКИ") && IsTemplateAudioCategory(L"Headset Earphone") &&
               !IsTemplateAudioCategory(L"Мои колонки"),
           "Audio: template categories are case-insensitive, Cyrillic included");

    Expect(ClassifyAudioBus(L"HDAUDIO") == AudioBus::Internal && ClassifyAudioBus(L"ACP") == AudioBus::Internal &&
               ClassifyAudioBus(L"USB") == AudioBus::Usb && ClassifyAudioBus(L"BTHENUM") == AudioBus::Bluetooth &&
               ClassifyAudioBus(L"BTHHFENUM") == AudioBus::Bluetooth && ClassifyAudioBus(L"SWD") == AudioBus::Virtual &&
               ClassifyAudioBus(L"PCI") == AudioBus::Other && ClassifyAudioBus(L"") == AudioBus::Other,
           "Audio: bus classification by enumerator");
    Expect(ToAudioFormFactor(3) == AudioFormFactor::Headphones && ToAudioFormFactor(99) == AudioFormFactor::Unknown,
           "Audio: form factor conversion");
    Expect(IsHeadWornAudio(AudioFormFactor::Headset) && !IsHeadWornAudio(AudioFormFactor::Speakers),
           "Audio: head-worn classification");
}

void TestAudioCollisions() {
    std::vector<AudioShortNameItem> outs = {
        {L"Динамики", AudioBus::Internal, AudioFormFactor::Speakers},
        {L"Динамики", AudioBus::Usb, AudioFormFactor::Speakers},
        {L"G435", AudioBus::Usb, AudioFormFactor::Headphones},
    };
    ResolveAudioShortNameCollisions(outs);
    Expect(outs[0].shortName == L"Динамики" && outs[1].shortName == L"Динамики · USB" && outs[2].shortName == L"G435",
           "Audio collisions: the bus tells apart internal and USB speakers");

    std::vector<AudioShortNameItem> bt = {
        {L"UGREEN HiTune Max5c", AudioBus::Bluetooth, AudioFormFactor::Headphones},
        {L"UGREEN HiTune Max5c", AudioBus::Bluetooth, AudioFormFactor::Headset},
    };
    ResolveAudioShortNameCollisions(bt);
    Expect(bt[0].shortName == L"UGREEN HiTune Max5c · Наушн." && bt[1].shortName == L"UGREEN HiTune Max5c · Гарн.",
           "Audio collisions: Bluetooth stereo vs hands-free by form factor");

    std::vector<AudioShortNameItem> realtek = {
        {L"Realtek", AudioBus::Other, AudioFormFactor::Speakers},
        {L"realtek", AudioBus::Other, AudioFormFactor::Headphones},
    };
    ResolveAudioShortNameCollisions(realtek);
    Expect(realtek[0].shortName == L"Realtek · Динам." && realtek[1].shortName == L"realtek · Наушн.",
           "Audio collisions: two Realtek outputs, case-insensitive");

    std::vector<AudioShortNameItem> twins = {
        {L"USB PnP", AudioBus::Usb, AudioFormFactor::Speakers},
        {L"USB PnP", AudioBus::Usb, AudioFormFactor::Speakers},
    };
    ResolveAudioShortNameCollisions(twins);
    Expect(twins[0].shortName == L"USB PnP" && twins[1].shortName == L"USB PnP 2", "Audio collisions: identical twins are numbered");
}

// ---------------------------------------------------------------------------
// AI limits block on a clean PC (decision 2A)
// ---------------------------------------------------------------------------

void TestAiBlockAutoHide() {
    AiQuotaSnapshot clean;
    AiProviderSnapshot codex;
    codex.providerId = "codex";
    codex.status = AiQuotaStatus::Unavailable;  // default provider without a CLI: "не настроен"
    AiProviderSnapshot gemini;
    gemini.providerId = "antigravity";
    gemini.status = AiQuotaStatus::Unavailable;
    clean.providers = {codex, gemini};

    Expect(!ShouldShowAiQuotaBlock(clean, false, false), "AI block: hidden on a clean PC (no CLI, no data, no opt-in)");
    Expect(!ShouldShowAiQuotaBlock(AiQuotaSnapshot{}, false, false), "AI block: hidden with no providers at all");
    Expect(ShouldShowAiQuotaBlock(clean, true, false), "AI block: shown once a supported CLI is installed");
    Expect(ShouldShowAiQuotaBlock(clean, false, true), "AI block: shown when the user turned a source on");

    AiQuotaSnapshot cached = clean;
    AiQuotaWindow w{};
    w.kind = AiWindowKind::Weekly;
    cached.providers[0].windows.push_back(w);
    cached.providers[0].stale = true;
    Expect(ShouldShowAiQuotaBlock(cached, false, false), "AI block: cached quota data keeps it visible");

    UserConfig cfg;
    Expect(!cfg.aiQuotasManualOptIn, "AI opt-in: off by default");
    cfg.aiQuotasManualOptIn = true;
    UserConfig loaded;
    Expect(ParseConfigJson(SerializeConfigJson(cfg), loaded) && loaded.aiQuotasManualOptIn, "AI opt-in: survives a config round-trip");
    UserConfig old;
    Expect(ParseConfigJson(SerializeConfigJson(UserConfig{}), old) && !old.aiQuotasManualOptIn,
           "AI opt-in: a config without the flag reads as off");
}

} // namespace

int main() {
    TestGpuInstanceParser();
    TestGpuTaskManagerFormula();
    TestGpuThermalColor();
    TestDiskActiveTime();
    TestNetworkUnderlayFirst();
    TestNetworkDelta();
    TestTopProcesses();
    TestAudioShortNames();
    TestAudioCollisions();
    TestAiBlockAutoHide();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All V11Stage1Tests passed.\n";
    return 0;
}
