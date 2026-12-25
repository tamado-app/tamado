#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <vector>

#include "app/I18n.h"
#include "app/WinTheme.h"
#include "ui/CapsuleWindow.h"
#include "ui/DesignTokens.h"
#include "ui/FocusToastWindow.h"
#include "ui/PopupWindow.h"
#include "ui/UiFonts.h"
#include "ui/VectorIcons.h"
#include "ui/SettingsWindow.h"
#include "ui/TooltipWindow.h"

using namespace tamado;
namespace {
int failures = 0;
void Expect(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
void Drain() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message); DispatchMessageW(&message);
    }
}
LPARAM Point(int x, int y, int dpi) { return MAKELPARAM(DipToPx(x, dpi), DipToPx(y, dpi)); }
void Click(HWND hwnd, int x, int y, int dpi) {
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, Point(x,y,dpi));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, Point(x,y,dpi));
}
CapsuleMetrics FixtureMetrics() {
    CapsuleMetrics metrics;
    metrics.cpuPercent = 15; metrics.ramPercent = 85; metrics.vramPercent = 36;
    metrics.gpuTempC = 43;
    const DeviceCategory categories[]{DeviceCategory::Mouse, DeviceCategory::Keyboard,
        DeviceCategory::Headset, DeviceCategory::Controller};
    const int percentages[]{9,10,100,67};
    const wchar_t* names[]{L"MX Master 3S", L"MX Keys Mini", L"Наушники", L"Контроллер"};
    for (int i=0;i<4;++i) metrics.batteries.push_back({categories[i],percentages[i],i==2,i<2,
        L"fixture-"+std::to_wstring(i), names[i]});
    metrics.aiQuota.visible = true; metrics.aiQuota.shortLabel = L"Gemini";
    metrics.aiQuota.remainingPercent = 2; metrics.aiQuota.isCritical = true;
    metrics.aiWindowLabel = L"5ч"; metrics.aiProviderTarget = L"antigravity:default:0";
    return metrics;
}
void TestCapsuleTargets() {
    const auto instance = GetModuleHandleW(nullptr);
    auto find = [](const CapsuleWindow& capsule, const PanelTarget& target, RECT& out) {
        for (const auto& [rect, t] : capsule.TargetAreas()) if (t == target) { out = rect; return true; }
        return false;
    };
    auto clickPx = [](HWND hwnd, int x, int y) {
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    };
    for (int dpi : {96,120,144,192}) {
        for (const auto density : {CapsuleDensity::Full, CapsuleDensity::Compact, CapsuleDensity::UltraCompact}) {
            CapsuleWindow capsule;
            PanelTarget clicked; int clicks = 0;
            Expect(capsule.Create(instance, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                [&](const PanelTarget& target){clicked=target;++clicks;}, []{}), "Capsule creation");
            UserConfig config; config.appearance.animate=false; config.capsule.batteryCount=4;
            capsule.ApplySettings(config);
            auto metrics=FixtureMetrics(); capsule.UpdateMetrics(metrics);
            const int width=density==CapsuleDensity::Full?240:density==CapsuleDensity::Compact?175:120;
            const int w=DipToPx(width,dpi), h=DipToPx(40,dpi);
            capsule.ApplyLayout({true,density,false,{20,20,20+w,20+h},width},dpi);
            const RECT pill=capsule.PillRect();
            RECT winRc{}; GetWindowRect(capsule.Hwnd(), &winRc);
            Expect(pill.left==0 && pill.right>0 && pill.right<=w &&
                   winRc.right==20+w && (winRc.right-winRc.left)==pill.right,
                   "Pill hugs its content at the tray side with exact HWND width and zero left overhang");
            const int expected=density==CapsuleDensity::Full?4:density==CapsuleDensity::Compact?3:2;
            int devices=0; std::vector<RECT> cells;
            for(int i=0;i<4;++i) {
                RECT r{};
                if(!find(capsule,{PanelSection::Devices,L"fixture-"+std::to_wstring(i)},r)) continue;
                ++devices; cells.push_back(r);
                clickPx(capsule.Hwnd(),r.left+DipToPx(6,dpi),(r.top+r.bottom)/2);
                Expect(clicked==PanelTarget{PanelSection::Devices,L"fixture-"+std::to_wstring(i)},"Device icon exact stable target");
                clickPx(capsule.Hwnd(),r.right-DipToPx(6,dpi),(r.top+r.bottom)/2);
                Expect(clicked==PanelTarget{PanelSection::Devices,L"fixture-"+std::to_wstring(i)},"Device value exact stable target");
            }
            Expect(devices<=expected && devices>=1,"Capsule keeps as many devices as fit, never more than the density allows");
            for(size_t i=1;i<cells.size();++i)
                Expect(cells[i].left-cells[i-1].left==cells[1].left-cells[0].left,"Device cells share one fixed column pitch");
            RECT cpu{};
            if(density!=CapsuleDensity::UltraCompact && find(capsule,{PanelSection::System,L"cpu"},cpu))
                Expect(cpu.left==cells.front().left,"System row aligns to the same columns as the devices");
            // Changing 9% to 100% must not move anything.
            const auto before=capsule.TargetAreas();
            auto wide=metrics; wide.batteries[0].percent=100; capsule.UpdateMetrics(wide);
            const auto after=capsule.TargetAreas();
            bool stable=before.size()==after.size();
            for(size_t i=0;stable&&i<before.size();++i) stable=EqualRect(&before[i].first,&after[i].first)!=FALSE;
            Expect(stable,"Cells keep their positions when a value grows to 100%");
            capsule.UpdateMetrics(metrics);
            const int before2=clicks; RECT first{};
            find(capsule,{PanelSection::Devices,L"fixture-0"},first);
            SendMessageW(capsule.Hwnd(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(first.left+2,(first.top+first.bottom)/2));
            std::swap(metrics.batteries[0],metrics.batteries[1]); capsule.UpdateMetrics(metrics);
            SendMessageW(capsule.Hwnd(),WM_LBUTTONUP,0,MAKELPARAM(first.left+2,(first.top+first.bottom)/2));
            Expect(clicks==before2,"Reordered data between down/up never opens wrong device");
            const int before3=clicks;
            clickPx(capsule.Hwnd(),pill.left/2,h/2);
            Expect(pill.left<2||clicks==before3,"Transparent space outside the pill does not open the panel");
            if (dpi == 96 && density == CapsuleDensity::Full) {
                int micToggles = 0;
                int camToggles = 0;
                int quickSlot = -1;
                capsule.SetMicToggleCallback([&]{ ++micToggles; });
                capsule.SetCameraToggleCallback([&]{ ++camToggles; });
                capsule.SetQuickActionCallback([&](int s){ quickSlot = s; });
                auto withDock = metrics;
                withDock.hasMic = true; withDock.micMuted = false;
                withDock.hasCamera = true; withDock.cameraAccessAllowed = true; withDock.cameraInUse = false;
                withDock.quickActionAvailable[0] = true;
                capsule.UpdateMetrics(withDock);
                const RECT hiddenCam = capsule.CameraButtonRect();
                Expect(IsRectEmpty(&hiddenCam), "Camera button auto-hides in default WhenActiveOrBlocked mode when idle");

                withDock.cameraInUse = true;
                capsule.UpdateMetrics(withDock);
                const RECT micBtn = capsule.MicButtonRect();
                const RECT camBtn = capsule.CameraButtonRect();
                const RECT handyBtn = capsule.QuickActionRect(0);
                Expect(!IsRectEmpty(&micBtn), "Corner mic button is laid out when micToggleButton is enabled");
                Expect(!IsRectEmpty(&camBtn) && camBtn.left >= micBtn.right &&
                       (camBtn.bottom - camBtn.top) == (micBtn.bottom - micBtn.top),
                       "Camera button sits beside mic at full height when active");
                Expect(!IsRectEmpty(&handyBtn) && handyBtn.left >= camBtn.right,
                       "Handy quick action sits beside camera in the same full-height row");
                const int clicksBeforeDock = clicks;
                clickPx(capsule.Hwnd(), (micBtn.left + micBtn.right) / 2, (micBtn.top + micBtn.bottom) / 2);
                clickPx(capsule.Hwnd(), (camBtn.left + camBtn.right) / 2, (camBtn.top + camBtn.bottom) / 2);
                clickPx(capsule.Hwnd(), (handyBtn.left + handyBtn.right) / 2, (handyBtn.top + handyBtn.bottom) / 2);
                Expect(micToggles == 1 && camToggles == 1 && quickSlot == 0 && clicks == clicksBeforeDock,
                       "Clicking capsule mic, camera, and Handy buttons fires callbacks without opening popup");
            }
            capsule.Destroy(); Drain();
        }
    }
}
// All values below are test fixtures. Only the test executable can publish them.
void PublishFixture(PopupWindow& popup) {
    const auto metrics=FixtureMetrics();
    SystemSensorsSnapshot sensors;
    sensors.cpuPercent=15;sensors.ramPercent=85;sensors.ramUsedGb=27.2;sensors.ramTotalGb=32;
    sensors.vramPercent=36;sensors.vramUsedGb=4.3;sensors.vramTotalGb=12;
    sensors.gpuPercent=3;sensors.gpuTempC=43;sensors.gpuName=L"Видеокарта";
    sensors.netDownBytesPerSec=7168;sensors.netUpBytesPerSec=1536;sensors.hasData=true;
    AudioSnapshot audio;
    audio.defaultOutputId=L"speakers";audio.defaultOutputName=L"Динамики";audio.masterVolume=.38f;
    audio.outputs={{L"speakers",L"Динамики",true,false},{L"headphones",L"Беспроводные наушники",false,false}};
    audio.hasMic=true;audio.defaultInputName=L"Микрофон";audio.defaultInputId=L"mic";
    audio.inputs={{L"mic",L"Микрофон",true,true}};
    MediaSnapshot media{true,true,L"однополярности",L"mzlff, STED.DD"};
    BatterySnapshot battery;
    for(const auto& item:metrics.batteries) {
        BatteryDeviceView device;
        device.id=item.id;device.name=item.name;device.shortName=item.name;device.percent=item.percent;
        device.category=item.category;device.isConnected=true;device.isCharging=item.isCharging;device.isLow=item.isLow;
        device.freshness=BatteryFreshness::Fresh;device.source=BatterySource::BluetoothLe;
        device.updatedAtUnixSec=1806858000;battery.devices.push_back(device);
    }
    AiQuotaSnapshot ai;
    for(const auto& id:{std::string("codex"),std::string("antigravity")}) {
        AiProviderSnapshot provider;
        provider.providerId=id;provider.label=id=="codex"?L"Codex":L"Gemini";
        provider.status=AiQuotaStatus::Ok;provider.plan=id=="codex"?L"Plus":L"Antigravity";
        provider.windows={{AiWindowKind::Session5h,L"5 часов",id=="codex"?37.:98.,1806865200,300,L""},
            {AiWindowKind::Weekly,L"Неделя",id=="codex"?6.:59.,1807376400,10080,L""}};
        ai.providers.push_back(provider);
    }
    CameraSnapshot cam{true, true, true, L"Chrome"};
    popup.UpdateState(sensors,audio,media,battery,true,ai,true,KeepAwakeMode::Off,cam);
}

void TestEmbeddedFonts() {
    Microsoft::WRL::ComPtr<IDWriteFactory> factory;
    Expect(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(factory.GetAddressOf()))),"DirectWrite factory for private fonts");
    UiFontCollection fonts;
    Expect(fonts.Initialize(factory.Get()),"Embedded font collection loads without system installation");
    if(!fonts.Get()) return;
    for (const wchar_t* familyName : {L"Inter", L"Golos Text", L"Onest", L"IBM Plex Sans"}) {
        UINT32 index=0;BOOL found=FALSE;
        fonts.Get()->FindFamilyName(familyName,&index,&found);
        Expect(found!=FALSE,"Embedded font family is present in app-private collection");
        if(!found) continue;
        Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
        fonts.Get()->GetFontFamily(index,&family);
        bool regular=false,medium=false,semibold=false;
        for(UINT32 i=0;i<family->GetFontCount();++i) {
            Microsoft::WRL::ComPtr<IDWriteFont> font;family->GetFont(i,&font);
            regular|=font->GetWeight()==DWRITE_FONT_WEIGHT_NORMAL;
            medium|=font->GetWeight()==DWRITE_FONT_WEIGHT_MEDIUM;
            semibold|=font->GetWeight()==DWRITE_FONT_WEIGHT_SEMI_BOLD;
        }
        Expect(regular&&medium&&semibold,"Embedded font provides actual 400/500/600 weights");
    }
    // Verify system Segoe UI Variable Text (or Segoe UI) resolves cleanly via DirectWrite system collection.
    Microsoft::WRL::ComPtr<IDWriteTextFormat> segoeFmt;
    Expect(SUCCEEDED(factory->CreateTextFormat(kFontSegoeUiVariable, nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"ru-ru", &segoeFmt)) && segoeFmt,
        "System Segoe UI Variable text format initializes cleanly");
}

void TestVectorIconsAndExeExtraction() {
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    Expect(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) && d2d,
           "D2D factory created for vector icon validation");
    if (!d2d) return;

    const size_t totalIcons = static_cast<size_t>(icons::IconId::Count);
    Expect(totalIcons >= 68, "Unified icon registry contains full curated icon catalog");
    for (size_t i = 0; i < totalIcons; ++i) {
        const auto id = static_cast<icons::IconId>(i);
        const auto& spec = icons::GetIconSpec(id);
        const std::wstring iconLabel = icons::GetIconLabel(id);
        Expect(spec.key && *spec.key && !iconLabel.empty() && spec.fluentGlyph != 0,
               "Icon entry has non-empty key, label, and Fluent glyph");
        Expect(icons::IconIdFromKey(spec.key) == id, "IconIdFromKey round-trips every icon key");

        ID2D1PathGeometry* gReg = icons::BuildSvgPathGeometry(d2d.Get(), spec.phosphorRegular, true);
        ID2D1PathGeometry* gFill = icons::BuildSvgPathGeometry(d2d.Get(), spec.phosphorFill, true);
        ID2D1PathGeometry* gLuc = icons::BuildSvgPathGeometry(d2d.Get(), spec.lucideStroke, false);
        Expect(gReg != nullptr && gFill != nullptr && gLuc != nullptr,
               "Every icon parses into valid D2D path geometries for Phosphor Regular/Fill and Lucide");
        if (gReg) gReg->Release();
        if (gFill) gFill->Release();
        if (gLuc) gLuc->Release();
    }

    const auto userIcons = icons::UserSelectableIcons();
    Expect(userIcons.size() >= 16 && userIcons.size() <= 20, "16..20 curated custom app icons available");

    // Verify native .exe icon extraction works cleanly without leaking GDI/USER handles.
    // Warm up one-time Shell/WIC subsystem handles first, then extract across 12 distinct uncached sizes.
    const icons::DecodedExeIcon* notepadIcon = icons::ExtractExeIconPbgra(L"%SystemRoot%\\System32\\notepad.exe", 24);
    Expect(notepadIcon != nullptr && notepadIcon->width == 24 && notepadIcon->height == 24 &&
               notepadIcon->pbgra.size() == 24 * 24 * 4,
           "ExtractExeIconPbgra decodes native executable icon to 32bpp PBGRA");
    const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userBefore = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (int sz = 16; sz < 28; ++sz) {
        const auto* ic = icons::ExtractExeIconPbgra(L"%SystemRoot%\\System32\\notepad.exe", sz);
        Expect(ic != nullptr && ic->width == sz && ic->height == sz, "ExtractExeIconPbgra scales cleanly to requested size");
    }
    const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userAfter = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Expect(gdiAfter <= gdiBefore + 2 && userAfter <= userBefore + 2,
           "ExtractExeIconPbgra does not leak GDI or USER icon handles");
}

void TestLayoutNoOverlapOrClipping() {
    auto intersects = [](const RECT& a, const RECT& b) {
        if (IsRectEmpty(&a) || IsRectEmpty(&b)) return false;
        const int ix0 = std::max(a.left, b.left);
        const int iy0 = std::max(a.top, b.top);
        const int ix1 = std::min(a.right, b.right);
        const int iy1 = std::min(a.bottom, b.bottom);
        // Allow 1px shared seam tolerance between adjacent cells.
        return (ix1 - ix0) > 1 && (iy1 - iy0) > 1;
    };

    for (UiFontFamily font : {UiFontFamily::Inter, UiFontFamily::SegoeUiVariable, UiFontFamily::GolosText,
                              UiFontFamily::Onest, UiFontFamily::IbmPlexSans}) {
        for (CapsuleIconPack pack : {CapsuleIconPack::Phosphor, CapsuleIconPack::Lucide, CapsuleIconPack::Fluent}) {
            for (int dpi : {96, 144}) {
                CapsuleWindow cap;
                Expect(cap.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                                  [](const PanelTarget&){}, []{}), "Layout audit capsule creation");
                UserConfig cfg;
                cfg.appearance.animate = false;
                cfg.appearance.fontFamily = font;
                cfg.capsule.iconPack = pack;
                cfg.capsule.batteryCount = 4;
                cap.ApplySettings(cfg);
                auto m = FixtureMetrics();
                m.hasMic = true; m.hasCamera = true; m.cameraInUse = true; m.quickActionAvailable[0] = true;
                cap.UpdateMetrics(m);
                const int wPx = DipToPx(310, dpi), hPx = DipToPx(40, dpi);
                cap.ApplyLayout({true, CapsuleDensity::Full, false, {0, 0, wPx, hPx}, 310}, dpi);
                const RECT pill = cap.PillRect();
                Expect(!IsRectEmpty(&pill) && pill.left >= 0 && pill.right <= wPx,
                       "Capsule pill stays strictly inside allocated taskbar bounds");

                std::vector<RECT> allBoxes;
                for (const auto& [r, _] : cap.TargetAreas()) {
                    Expect(r.right > r.left && r.bottom > r.top, "Every capsule cell has positive area");
                    Expect(r.left >= pill.left - 2 && r.right <= pill.right + 2 && r.top >= 0 && r.bottom <= hPx,
                           "Every capsule cell stays inside pill without clipping");
                    allBoxes.push_back(r);
                }
                const RECT dockRects[] = {cap.MicButtonRect(), cap.CameraButtonRect(), cap.QuickActionRect(0), cap.MediaButtonRect()};
                for (const RECT& dr : dockRects) {
                    if (!IsRectEmpty(&dr)) {
                        Expect(dr.left >= pill.left && dr.right <= pill.right && dr.top >= 0 && dr.bottom <= hPx,
                               "Dock button stays strictly inside capsule pill");
                        allBoxes.push_back(dr);
                    }
                }
                bool anyOverlap = false;
                for (size_t i = 0; i < allBoxes.size() && !anyOverlap; ++i) {
                    for (size_t j = i + 1; j < allBoxes.size(); ++j) {
                        if (intersects(allBoxes[i], allBoxes[j])) {
                            anyOverlap = true;
                            break;
                        }
                    }
                }
                Expect(!anyOverlap, "No capsule cells or dock buttons overlap each other");
                cap.Destroy();
                Drain();
            }
        }
    }
}
// devicesMode: 0 = Bluetooth devices from SheetMetrics, 1 = no devices (diagnostics hint), 2 = Stage 2 receivers,
// 3 = Stage 3 (AirPods with L / R / case, Wave 2 headsets, mouse and keyboard).
void PublishSheet(PopupWindow& popup, bool playing, int devices, bool laptopMode = false, int devicesMode = 0);

void TestPopupInteractions() {
    PopupWindow popup;
    int volumeCalls=0,outputCalls=0;float volume=-1;
    PopupActions actions;
    actions.onSetVolume=[&](float value){volume=value;++volumeCalls;};
    actions.onSelectOutput=[&](const std::wstring&){++outputCalls;};
    Expect(popup.Create(GetModuleHandleW(nullptr),RendererMode::GdiOnly,ThemeStyle::LiquidGlassLite,true,actions),"Interaction popup creation");
    UserConfig config;config.appearance.animate=false;
    config.popup.media=false;config.popup.sensors=false;config.popup.quickActions=false;
    popup.ApplySettings(config);
    AudioSnapshot audio;
    audio.defaultOutputId=L"one";audio.defaultOutputName=L"Первый выход";audio.masterVolume=.38f;
    audio.outputs={{L"one",L"Первый выход",true,false},{L"two",L"Второй выход",false,false}};
    popup.UpdateState({},audio,{},{},false,{},false,KeepAwakeMode::Off);
    popup.ShowAt({700,2100,940,2140},{0,0,1800,2200},96,false);
    Drain();
    auto wheel=[&](int x,int y) {
        POINT pt{x,y};ClientToScreen(popup.Hwnd(),&pt);
        SendMessageW(popup.Hwnd(),WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),MAKELPARAM(pt.x,pt.y));
    };
    // Minimalist top brand label shifts Audio card down; query real target coordinates.
    RECT volRect{};
    Expect(popup.FindTargetRect(L"volume_slider", volRect), "Volume slider target exists in popup");
    const int sliderY = (volRect.top + volRect.bottom) / 2;
    RECT outRectInit{};
    Expect(popup.FindTargetRect(L"output", outRectInit), "Output chooser target exists in popup");
    wheel(10,4);
    Expect(volumeCalls==0,"Wheel outside volume slider never changes volume");
    wheel((volRect.left + volRect.right) / 2, sliderY);
    Expect(volumeCalls==1&&std::abs(volume-.42f)<.001f,"Wheel over actual volume slider changes exactly four percent");
    // Dragging the volume slider must track continuously and resist stale external updates during drag.
    SendMessageW(popup.Hwnd(),WM_LBUTTONDOWN,MK_LBUTTON,Point(volRect.left + 30, sliderY, 96));
    const float afterDown=volume;
    Sleep(45);
    SendMessageW(popup.Hwnd(),WM_MOUSEMOVE,MK_LBUTTON,Point(volRect.right - 25, sliderY, 96));
    const float afterDrag=volume;
    AudioSnapshot staleAudio=audio; staleAudio.masterVolume=.10f;
    popup.UpdateState({},staleAudio,{},{},false,{},false,KeepAwakeMode::Off);
    SendMessageW(popup.Hwnd(),WM_LBUTTONUP,0,Point(volRect.right - 10, sliderY, 96));
    Expect(afterDrag>afterDown+.25f && volume>=afterDrag,"Dragging volume slider moves smoothly and commits final position");
    RECT before{},expanded{},collapsed{};GetWindowRect(popup.Hwnd(),&before);
    Click(popup.Hwnd(),(outRectInit.left + outRectInit.right) / 2, (outRectInit.top + outRectInit.bottom) / 2, 96);GetWindowRect(popup.Hwnd(),&expanded);
    Expect(popup.HasOpenOverlay(),"Output chooser opens floating overlay menu");
    Expect(expanded.bottom-expanded.top==before.bottom-before.top,"Floating output menu keeps popup height stable without jumping upward");
    SendMessageW(popup.Hwnd(),WM_KEYDOWN,VK_ESCAPE,0);
    Expect(!popup.HasOpenOverlay() && popup.IsVisible(),"Escape dismisses floating overlay before closing popup");
    GetWindowRect(popup.Hwnd(),&collapsed);
    Expect(collapsed.bottom-collapsed.top==before.bottom-before.top,"Closing output overlay preserves popup height");

    // Expanded bottom status bar adds the quiet status strip cleanly and updates popup height accordingly.
    config.popup.headerMode = PopupHeaderMode::SmartCompact;
    popup.ApplySettings(config);
    RECT withHeader{}; GetWindowRect(popup.Hwnd(), &withHeader);
    Expect((withHeader.bottom - withHeader.top) != (before.bottom - before.top),
           "Switching bottom status bar mode updates popup height cleanly");
    config.popup.headerMode = PopupHeaderMode::Hidden;
    popup.ApplySettings(config);
    config.popup.sensors=true;popup.ApplySettings(config);
    PublishFixture(popup);GetWindowRect(popup.Hwnd(),&before);
    const PanelTarget quota{PanelSection::AiQuotas,L"antigravity:default:0"};
    popup.NavigateTo(quota);
    Expect(popup.ActiveTarget()==quota,"Composite provider/account/window navigation retains exact identity");
    popup.NavigateTo({PanelSection::System,L"vram"});GetWindowRect(popup.Hwnd(),&expanded);
    Expect(popup.ActiveTarget()==PanelTarget{PanelSection::System,L"vram"},"System navigation identifies VRAM");
    Expect(!popup.HasOpenOverlay() && (expanded.bottom - expanded.top) == (before.bottom - before.top),
           "Clicking capsule system metric opens popup cleanly without auto-opening SystemDetail popover");
    // Clicking system card inside the popup DOES open SystemDetail popover cleanly.
    RECT sysInner{};
    Expect(popup.FindTargetRect(L"system", sysInner), "System card target exists inside popup");
    Click(popup.Hwnd(), (sysInner.left + sysInner.right) / 2, (sysInner.top + sysInner.bottom) / 2, 96);
    Drain();
    Expect(popup.HasOpenOverlay() && popup.ActivePopoverKind() == PopoverKind::SystemDetail,
           "Clicking System card inside popup opens SystemDetail PopoverWindow");
    SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
    Drain();
    // Verify clicking every interactive trigger opens its native PopoverWindow and Escape dismisses it cleanly.
    config.popup.quickActions = true;
    config.popup.media = true;
    popup.ApplySettings(config);
    PublishSheet(popup, true, 3, false);
    Drain();
    const wchar_t* overlayTriggers[] = {L"output", L"mic", L"mixer", L"device", L"ai", L"keep_awake", L"system"};
    const DWORD gdiPopBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userPopBefore = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (const wchar_t* tag : overlayTriggers) {
        RECT tr{};
        const bool found = popup.FindTargetRect(tag, tr);
        Expect(found, "Interactive popover trigger exists in popup layout");
        if (!found) continue;
        const int cx = (tr.left + tr.right) / 2;
        const int cy = (tr.top + tr.bottom) / 2;
        SendMessageW(popup.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
        SendMessageW(popup.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
        Drain();
        Expect(popup.HasOpenOverlay() && popup.PopoverHwnd() != nullptr && IsWindowVisible(popup.PopoverHwnd()),
               "Clicking interactive trigger opens native floating PopoverWindow");
        SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
        Drain();
        Expect(!popup.HasOpenOverlay() && popup.IsVisible(), "Escape closes PopoverWindow without closing popup");
    }
    // Clicking a regular popup control while a popover is open dismisses the popover cleanly.
    RECT outBtn{};
    if (popup.FindTargetRect(L"output", outBtn)) {
        Click(popup.Hwnd(), (outBtn.left + outBtn.right) / 2, (outBtn.top + outBtn.bottom) / 2, 96);
        Drain();
        Expect(popup.HasOpenOverlay(), "Output popover opens before clicking regular control");
        // Click top-left mute circle inside audio card.
        Click(popup.Hwnd(), 34, 38, 96);
        Drain();
        Expect(!popup.HasOpenOverlay() && popup.IsVisible(),
               "Clicking a regular popup control automatically dismisses any open PopoverWindow");
    }
    const DWORD gdiPopAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userPopAfter = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Expect(gdiPopAfter <= gdiPopBefore + 4 && userPopAfter <= userPopBefore + 4,
           "Repeated native PopoverWindow show/hide cycles do not leak GDI or USER handles");

    popup.Hide();Drain();
}

bool SaveWindow(HWND hwnd,const std::filesystem::path& path,bool layered=false) {
    (void)layered;
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    Drain(); Sleep(80); Drain();
    GdiFlush();
    RECT rect{};GetWindowRect(hwnd,&rect);
    const int w=rect.right-rect.left,h=rect.bottom-rect.top;
    HDC screen=GetDC(nullptr),dc=CreateCompatibleDC(screen);
    HBITMAP image=CreateCompatibleBitmap(screen,w,h);
    const auto old=SelectObject(dc,image);
    const bool captured=PrintWindow(hwnd,dc,PW_RENDERFULLCONTENT)!=FALSE;
    SelectObject(dc,old);
    bool saved=false;
    if(captured) {
        Gdiplus::Bitmap bitmap(image,nullptr);
        const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
        saved=bitmap.Save(path.c_str(),&png,nullptr)==Gdiplus::Ok;
    }
    DeleteObject(image);DeleteDC(dc);ReleaseDC(nullptr,screen);return saved;
}

void TestSettingsLifetime() {
    SettingsWindow settings;
    UserConfig config;
    config.appearance.animate = false;
    config.appearance.theme = ThemeMode::Dark;
    BatterySnapshot bats;
    BatteryDeviceView dev;
    dev.id = L"test-mouse";
    dev.name = L"MX Master 3S";
    dev.category = DeviceCategory::Mouse;
    dev.percent = 45;
    bats.devices.push_back(dev);

    bool callbackFired = false;
    UserConfig lastSaved = config;
    SetLastError(ERROR_SUCCESS);
    const bool created = settings.Show(GetModuleHandleW(nullptr), nullptr, config, bats,
        [&](const UserConfig& saved) {
            callbackFired = true;
            lastSaved = saved;
            return true;
        }, false, {}, nullptr, {}, {}, true);
    Expect(created, "Native settings create on demand");
    const HWND handle = settings.Hwnd();
    Expect(handle && IsWindow(handle), "Opened settings have a real native window");

    // 1. Standalone Windows 11 window invariants (no TOPMOST, no owner, has Minimize & taskbar button).
    const LONG_PTR style = GetWindowLongPtrW(handle, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(handle, GWL_EXSTYLE);
    wchar_t titleBuf[128]{};
    GetWindowTextW(handle, titleBuf, static_cast<int>(std::size(titleBuf)));
    Expect(std::wstring(titleBuf) == L"Tamado · Настройки",
           "Settings window preserves native Windows title text via DefWindowProc in WM_NCCREATE");
    Expect((style & WS_MINIMIZEBOX) != 0, "Settings window has standard Windows 11 minimize button");
    Expect((exStyle & WS_EX_TOPMOST) == 0, "Settings window is not forced TOPMOST");
    Expect((exStyle & WS_EX_APPWINDOW) != 0, "Settings window appears on taskbar and Alt+Tab");
    Expect(GetWindow(handle, GW_OWNER) == nullptr, "Settings window has no popup/capsule owner");

    // 2. Single SoftD2DCanvas architecture: zero resting Win32 child controls.
    int childCount = 0;
    EnumChildWindows(handle, [](HWND, LPARAM data) -> BOOL {
        ++(*reinterpret_cast<int*>(data));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&childCount));
    Expect(childCount == 0, "Redesigned settings canvas uses zero resting child Win32 controls");

    // 3. Layout integrity across all 6 tabs (normal and Large 110% text scale).
    for (int tab = 0; tab < 6; ++tab) {
        settings.SelectPage(tab);
        Drain();
        Expect(settings.CurrentPage() == tab, "Settings switches cleanly between all 6 tabs");
        Expect(settings.VerifyLayoutIntegrity(), "Settings layout has zero overflow or card overlap on tab");
    }
    config.appearance.textScale = UiTextScale::Large;
    settings.Refresh(config);
    for (int tab = 0; tab < 6; ++tab) {
        settings.SelectPage(tab);
        Drain();
        Expect(settings.VerifyLayoutIntegrity(), "Settings layout stays overflow-free at 110% Large text scale");
    }

    // 4. Live search across all 6 tabs (RU) + live language switch to EN and EN search.
    settings.SetSearchQuery(L"микрофон");
    Drain();
    Expect(settings.SearchResultCount() >= 2, "Live search finds settings across multiple tabs");
    Expect(settings.VerifyLayoutIntegrity(), "Live search results layout has zero overflow");
    settings.SetSearchQuery(L"несуществующая_настройка_xyz");
    Drain();
    Expect(settings.SearchResultCount() == 0, "Unmatched search query yields zero results cleanly");
    settings.SetSearchQuery(L"");
    Drain();

    // 4b. Live language switching (RU -> EN -> RU) without recreating SettingsWindow.
    const DWORD gdiLang0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userLang0 = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    SetLanguage("en");
    config.language = "en";
    settings.Refresh(config);
    Drain();
    GetWindowTextW(handle, titleBuf, static_cast<int>(std::size(titleBuf)));
    Expect(std::wstring(titleBuf) == L"Tamado · Settings",
           "Live switch to EN updates Settings window title immediately without restart");
    for (int tab = 0; tab < 6; ++tab) {
        settings.SelectPage(tab);
        Drain();
        Expect(settings.VerifyLayoutIntegrity(), "Settings layout stays overflow-free in EN on every tab");
    }
    settings.SetSearchQuery(L"microphone");
    Drain();
    Expect(settings.SearchResultCount() >= 2, "Live search works in EN across multiple tabs");
    settings.SetSearchQuery(L"language");
    Drain();
    Expect(settings.SearchResultCount() >= 1, "Live search finds Language setting in EN");
    settings.SetSearchQuery(L"");
    SetLanguage("ru");
    config.language = "ru";
    settings.Refresh(config);
    Drain();
    GetWindowTextW(handle, titleBuf, static_cast<int>(std::size(titleBuf)));
    Expect(std::wstring(titleBuf) == L"Tamado · Настройки",
           "Live switch back to RU restores Settings window title cleanly");
    const DWORD gdiLang1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userLang1 = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Expect(gdiLang1 <= gdiLang0 + 2 && userLang1 <= userLang0 + 2,
           "Live language switch does not leak GDI or USER handles");

    // 5. Real mouse click in sidebar switches tab + wheel scrolling works cleanly.
    const int dpi = GetDpiForWindow(handle);
    const int navX = DipToPx(90, dpi);
    const int navTab1Y = DipToPx(120, dpi); // Tab 1: Капсула
    SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(navX, navTab1Y));
    SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(navX, navTab1Y));
    Drain();
    Expect(settings.CurrentPage() == 1, "Clicking sidebar navigation switches directly to Капсула tab");
    SendMessageW(handle, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA * 2), 0);
    Drain();
    SendMessageW(handle, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA * 4), 0);
    Drain();

    // 6. Clicking "Сбросить раздел" in top-right header triggers commit callback cleanly.
    RECT cr{};
    GetClientRect(handle, &cr);
    const int sidebarPx = DipToPx(216, dpi);
    const int bodyW = std::max(DipToPx(400, dpi), static_cast<int>(cr.right) - sidebarPx);
    const int cardW = std::min(DipToPx(680, dpi), std::max(DipToPx(320, dpi), bodyW - DipToPx(48, dpi)));
    const int cardRight = sidebarPx + (bodyW + cardW) / 2;
    const int resetX = cardRight - DipToPx(40, dpi);
    const int resetY = DipToPx(26, dpi);
    SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(resetX, resetY));
    SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(resetX, resetY));
    Drain();
    Expect(callbackFired, "Clicking Reset Section in tab header applies and persists section defaults");

    SendMessageW(handle, WM_CLOSE, 0, 0);
    Drain();
    Expect(!IsWindow(handle) && !settings.Hwnd(), "Closing settings destroys native window and clears handle");
    (void)lastSaved;
}
void CaptureSettings(const std::filesystem::path& directory,const RectI& monitor) {
    for(bool dark:{true,false}) {
        UserConfig config;config.appearance.animate=false;
        config.appearance.theme=dark?ThemeMode::Dark:ThemeMode::Light;
        config.appearance.capsuleStyle=CapsuleStyle::Glass;config.themeStyle=ThemeStyle::LiquidGlassLite;
        config.capsule.batteryCount=4;
        BatterySnapshot battery;
        for(const auto& item:FixtureMetrics().batteries) {
            BatteryDeviceView device;device.id=item.id;device.name=item.name;device.shortName=item.name;
            device.category=item.category;device.percent=item.percent;device.isConnected=true;battery.devices.push_back(device);
        }
        const int dpi=GetDpiForSystem(),center=(monitor.left+monitor.right)/2;
        RectI anchor{center-DipToPx(120,dpi),monitor.bottom-DipToPx(48,dpi),
            center+DipToPx(120,dpi),monitor.bottom-DipToPx(8,dpi)};
        CapsuleWindow capsule;
        capsule.Create(GetModuleHandleW(nullptr),RendererMode::GdiOnly,config.themeStyle,[](const PanelTarget&){},[]{});
        capsule.ApplySettings(config);capsule.UpdateMetrics(FixtureMetrics());
        capsule.ApplyLayout({true,CapsuleDensity::Full,false,anchor,240},dpi);
        SettingsWindow settings;
        Expect(settings.Show(GetModuleHandleW(nullptr),capsule.Hwnd(),config,battery,
            [](const UserConfig&){return true;},false,{},&capsule),"Settings capture window creation");
        if(!settings.Hwnd()) { capsule.Destroy(); Drain(); continue; }
        Drain();
        const wchar_t* slugs[]{L"appearance",L"capsule",L"popup",L"devices",L"quotas",L"general"};
        const int count=dark?6:2;
        for(int i=0;i<count;++i) {
            settings.SelectPage(i);
            Drain();Sleep(20);Drain();
            Expect(settings.VerifyLayoutIntegrity(),"Captured settings tab layout valid");
            const auto file=L"settings-"+std::wstring(dark?L"dark-":L"light-")+slugs[i]+L"-"+
                std::to_wstring(GetDpiForWindow(settings.Hwnd()))+L".png";
            Expect(SaveWindow(settings.Hwnd(),directory/file),"Actual native settings page capture");
        }
        const HWND handle=settings.Hwnd();settings.Close();Drain();
        Expect(!IsWindow(handle)&&!settings.Hwnd(),"Captured settings destroy on close");
        capsule.Destroy();Drain();
    }
}
void CaptureMatrix(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
    Expect(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok,"Capture encoder initialization");
    MONITORINFO info{sizeof(info)};GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&info);
    RectI monitor{info.rcMonitor.left,info.rcMonitor.top,info.rcMonitor.right,info.rcMonitor.bottom};
    for(int dpi:{96,120,144,192}) for(bool dark:{true,false}) {
        UserConfig config;config.appearance.animate=false;config.appearance.theme=dark?ThemeMode::Dark:ThemeMode::Light;
        config.appearance.capsuleStyle=CapsuleStyle::Glass;config.themeStyle=ThemeStyle::LiquidGlassLite;
        config.appearance.tintPercent=-1;config.capsule.batteryCount=4;
        const std::wstring name=(dark?L"dark-":L"light-")+std::to_wstring(dpi);
        const int center=(monitor.left+monitor.right)/2;
        RectI anchor{center-DipToPx(120,dpi),monitor.bottom-DipToPx(48,dpi),center+DipToPx(120,dpi),monitor.bottom-DipToPx(8,dpi)};
        CapsuleWindow capsule;capsule.Create(GetModuleHandleW(nullptr),RendererMode::GdiOnly,config.themeStyle,[](const PanelTarget&){},[]{});
        capsule.ApplySettings(config);capsule.UpdateMetrics(FixtureMetrics());
        capsule.ApplyLayout({true,CapsuleDensity::Full,false,anchor,240},dpi);
        PopupWindow popup;popup.Create(GetModuleHandleW(nullptr),RendererMode::GdiOnly,config.themeStyle,true);
        popup.ApplySettings(config);PublishFixture(popup);popup.SetCapsuleHwnd(capsule.Hwnd());
        popup.ShowAt(anchor,monitor,dpi,false);Drain();Sleep(100);Drain();
        Expect(SaveWindow(capsule.Hwnd(),directory/(L"capsule-"+name+L".png"),true),"Capsule capture");
        Expect(SaveWindow(popup.Hwnd(),directory/(L"summary-"+name+L".png")),"Summary capture");
        popup.NavigateTo({PanelSection::System,L"vram"});Drain();
        Expect(SaveWindow(popup.Hwnd(),directory/(L"system-"+name+L".png")),"Expanded system capture");
        popup.Hide();capsule.Destroy();Drain();
    }
    CaptureSettings(directory,monitor);
    Gdiplus::GdiplusShutdown(token);
}

// ---- Review sheet: realistic data rendered offscreen (no screen capture, hidden-desktop safe).
bool SavePixels(const std::vector<uint8_t>& pixels,int w,int h,const std::filesystem::path& path) {
    if(pixels.empty()||w<=0||h<=0) return false;
    Gdiplus::Bitmap bitmap(w,h,w*4,PixelFormat32bppPARGB,const_cast<BYTE*>(pixels.data()));
    const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
    return bitmap.Save(path.c_str(),&png,nullptr)==Gdiplus::Ok;
}
CapsuleMetrics SheetMetrics(int devices) {
    const bool en = (ActiveLanguageCode() == "en");
    CapsuleMetrics m; m.cpuPercent=14; m.ramPercent=58; m.vramPercent=36; m.gpuTempC=43;
    m.hasMic=true; m.micMuted=false;
    m.hasCamera=true; m.cameraAccessAllowed=true; m.cameraInUse=true; m.cameraActiveApp=L"Chrome";
    m.quickActionAvailable[0]=true;
    m.mediaHasSession=true; m.mediaPlaying=true;
    m.mediaTitle = en ? L"Midnight City" : L"однополярности";
    m.mediaArtist = en ? L"M83" : L"mzlff, STED.D";
    const DeviceCategory cats[]{DeviceCategory::Mouse,DeviceCategory::Keyboard,DeviceCategory::Headset,DeviceCategory::Controller};
    const int values[]{45,30,72,18};
    const wchar_t* namesRu[]{L"MX Master 3S",L"MX Keys Mini",L"Наушники",L"Геймпад"};
    const wchar_t* namesEn[]{L"MX Master 3S",L"MX Keys Mini",L"Headphones",L"Gamepad"};
    const wchar_t* const* names = en ? namesEn : namesRu;
    for(int i=0;i<devices;++i) m.batteries.push_back({cats[i],values[i],i==2,values[i]<=20,L"sheet-"+std::to_wstring(i),names[i]});
    const std::wstring w5 = en ? L"5h" : L"5ч";
    m.aiItems = {
        {"codex", L"Codex", 63, -1, w5, L"", AiQuotaStatus::Ok, false, false, false, L"codex:default:0"},
        {"antigravity", L"Gemini", 12, -1, w5, L"", AiQuotaStatus::Ok, false, true, false, L"antigravity:default:0"}
    };
    m.aiQuota.visible=true;m.aiQuota.providerId="antigravity";m.aiQuota.shortLabel=L"Gemini";m.aiQuota.remainingPercent=12;m.aiQuota.isWarning=true;
    m.aiWindowLabel=w5;m.aiProviderTarget=L"antigravity:default:0";
    return m;
}
void PublishSheet(PopupWindow& popup,bool playing,int devices,bool laptopMode,int devicesMode) {
    const bool en = (ActiveLanguageCode() == "en");
    const auto now=static_cast<int64_t>(std::time(nullptr));
    SystemSensorsSnapshot sensors;
    sensors.cpuPercent=14;sensors.cpuTempC=47;sensors.cpuTempSource=CpuTempSource::AcpiThermalZone;sensors.cpuTempIsAcpi=true;
    sensors.ramPercent=58;sensors.ramUsedGb=18.6;sensors.ramTotalGb=32;
    sensors.vramPercent=36;sensors.vramUsedGb=4.3;sensors.vramTotalGb=12;
    sensors.gpuPercent=3;sensors.gpuTempC=43;sensors.gpuName=L"NVIDIA GeForce RTX 4070";sensors.diskPercent=2;
    sensors.netDownBytesPerSec=7168;sensors.netUpBytesPerSec=1536;sensors.hasData=true;
    sensors.topCpu = {{L"Chrome", 7, 1840.0}, {L"Code", 4, 1420.0}, {en ? L"Spotify" : L"Яндекс Музыка", 2, 410.0}};
    sensors.topRam = {{L"Chrome", 7, 3680.0}, {L"Code", 4, 2150.0}, {L"Telegram", 1, 620.0}};
    AudioSnapshot audio;
    // Real Windows names (v1.1): the tile and the device list show short labels ("G435"), tooltips the full name.
    audio.defaultOutputId=L"headphones";
    audio.defaultOutputName = en ? L"Headset Earphone (G435 Wireless Gaming Headset)" : L"Наушники гарнитуры (G435 Wireless Gaming Headset)";
    audio.defaultOutputShortName=L"G435";audio.defaultOutputFormFactor=AudioFormFactor::Headphones;audio.masterVolume=.38f;
    audio.outputs={{L"speakers", en ? L"Speakers (Realtek(R) Audio)" : L"Динамики (Realtek(R) Audio)", false, false, en ? L"Speakers" : L"Динамики", AudioFormFactor::Speakers, AudioBus::Internal},
                   {L"monitor", L"LG ULTRAGEAR (NVIDIA High Definition Audio)", false, false, L"LG ULTRAGEAR", AudioFormFactor::DigitalAudioDisplay, AudioBus::Internal},
                   {L"headphones", audio.defaultOutputName, true, false, L"G435", AudioFormFactor::Headphones, AudioBus::Usb}};
    audio.hasMic=true;audio.defaultInputName=L"Microphone Array (AMD Audio Device)";audio.defaultInputShortName = en ? L"Microphone" : L"Микрофон";
    audio.defaultInputId=L"mic";
    audio.inputs={{L"mic", L"Microphone Array (AMD Audio Device)", true, true, en ? L"Microphone" : L"Микрофон", AudioFormFactor::Microphone, AudioBus::Internal},
                  {L"headset-mic", en ? L"Headset Microphone (G435 Wireless Gaming Headset)" : L"Микрофон гарнитуры (G435 Wireless Gaming Headset)", false, false, L"G435", AudioFormFactor::Headset, AudioBus::Usb}};
    audio.sessions = {
        {L"pid:101", en ? L"Spotify" : L"Яндекс Музыка", 101, 0.72f, false, true},
        {L"pid:202", L"Chrome", 202, 0.55f, false, true},
        {L"pid:303", L"Telegram", 303, 0.85f, true, false}
    };
    MediaSnapshot media{playing, playing, en ? L"Midnight City" : L"однополярности", en ? L"M83" : L"mzlff, STED.D"};
    if (playing) {
        // Synthesize a crisp gradient album cover (48x48 PBGRA) + warm violet-magenta glow for the review sheet.
        media.hasArt = true;
        media.artWidth = 48;
        media.artHeight = 48;
        media.artGlowRgb = 0x9B5DE5u;
        media.artPbgra.resize(48 * 48 * 4);
        for (int py = 0; py < 48; ++py) {
            for (int px2 = 0; px2 < 48; ++px2) {
                const float u = static_cast<float>(px2) / 47.0f;
                const float v = static_cast<float>(py) / 47.0f;
                const uint8_t r = static_cast<uint8_t>(55 + u * 165);
                const uint8_t g = static_cast<uint8_t>(30 + (1.0f - v) * 90);
                const uint8_t b = static_cast<uint8_t>(110 + v * 130);
                const size_t idx = (static_cast<size_t>(py) * 48 + px2) * 4;
                media.artPbgra[idx + 0] = b;
                media.artPbgra[idx + 1] = g;
                media.artPbgra[idx + 2] = r;
                media.artPbgra[idx + 3] = 255;
            }
        }
    }
    BatterySnapshot battery;
    if (devicesMode == 2) {
        // v1.2 Stage 1: 2.4 GHz receiver, passive DualSense and an unsupported G435 (hidden from main panel, explained in Settings).
        BatteryDeviceView x6; x6.id=L"beken:47"; x6.name=L"Attack Shark X6"; x6.shortName=x6.name;
        x6.category=DeviceCategory::Mouse; x6.percent=76; x6.isConnected=true; x6.freshness=BatteryFreshness::Fresh;
        x6.source=BatterySource::Receiver24; x6.updatedAtUnixSec=now-90; x6.forecastText = en ? L"4d" : L"4 дн."; x6.forecastSamples=6;
        BatteryDeviceView ds; ds.id=L"ds"; ds.name=L"DualSense"; ds.shortName=ds.name; ds.category=DeviceCategory::Controller;
        ds.percent=45; ds.isCharging=true; ds.isConnected=true; ds.freshness=BatteryFreshness::Fresh;
        ds.source=BatterySource::Gamepad; ds.updatedAtUnixSec=now-30;
        BatteryDeviceView g4; g4.id=L"g435"; g4.name=L"Logitech G435"; g4.shortName=g4.name; g4.category=DeviceCategory::Headset;
        g4.percent=-1; g4.isConnected=true; g4.freshness=BatteryFreshness::NoData; g4.source=BatterySource::Receiver24;
        g4.note = Tr("battery.note.g435_dongle");
        battery.devices = {x6, ds, g4};
    }
    if (devicesMode == 3) {
        // v1.2 Stage 1: AirPods mini-chips (with charging case & low right pod), Wave 2 headsets, mouse and keyboard.
        BatteryDeviceView pods; pods.id=L"airpods"; pods.name=L"AirPods Pro"; pods.shortName=pods.name;
        pods.category=DeviceCategory::Headset; pods.percent=18; pods.isLow=true; pods.isConnected=true; pods.freshness=BatteryFreshness::Fresh;
        pods.source=BatterySource::AppleBle; pods.accuracy=BatteryAccuracy::Coarse; pods.updatedAtUnixSec=now-40;
        pods.parts = en ? L"L 80 · R 18 · Case 85" : L"Л 80 · П 18 · Кейс 85";
        pods.partList = en
            ? std::vector<BatteryPart>{{L"L", 80, false}, {L"R", 18, false}, {L"Case", 85, true}}
            : std::vector<BatteryPart>{{L"Л", 80, false}, {L"П", 18, false}, {L"Кейс", 85, true}};
        BatteryDeviceView nova; nova.id=L"nova7"; nova.name=L"SteelSeries Arctis Nova 7"; nova.shortName=L"Arctis Nova 7";
        nova.category=DeviceCategory::Headset; nova.percent=62; nova.isCharging=true; nova.isConnected=true;
        nova.freshness=BatteryFreshness::Fresh; nova.source=BatterySource::Receiver24; nova.updatedAtUnixSec=now-75;
        BatteryDeviceView haste; haste.id=L"haste2"; haste.name=L"HyperX Pulsefire Haste 2"; haste.shortName=L"Pulsefire Haste 2";
        haste.category=DeviceCategory::Mouse; haste.percent=48; haste.isConnected=true; haste.freshness=BatteryFreshness::Fresh;
        haste.source=BatterySource::Receiver24; haste.updatedAtUnixSec=now-110; haste.forecastText = en ? L"3d" : L"3 дн."; haste.forecastSamples=5;
        BatteryDeviceView azoth; azoth.id=L"azoth"; azoth.name=L"ROG Azoth"; azoth.shortName=azoth.name;
        azoth.category=DeviceCategory::Keyboard; azoth.percent=77; azoth.isConnected=true; azoth.freshness=BatteryFreshness::Fresh;
        azoth.source=BatterySource::Receiver24; azoth.updatedAtUnixSec=now-150; azoth.forecastText = en ? L"9d" : L"9 дн."; azoth.forecastSamples=4;
        BatteryDeviceView voidH; voidH.id=L"void"; voidH.name=L"Corsair Void Elite Wireless"; voidH.shortName=L"Void Elite";
        voidH.category=DeviceCategory::Headset; voidH.percent=15; voidH.isLow=true; voidH.isConnected=true;
        voidH.freshness=BatteryFreshness::Fresh; voidH.source=BatterySource::Receiver24; voidH.updatedAtUnixSec=now-60;
        battery.devices = {pods, nova, haste, azoth, voidH};
    }
    for(const auto& item:SheetMetrics(devicesMode == 0 ? devices : 0).batteries) {
        BatteryDeviceView d;d.id=item.id;d.name=item.name;d.shortName=item.name;d.percent=item.percent;
        d.category=item.category;d.isConnected=true;d.isCharging=item.isCharging;d.isLow=item.isLow;
        d.freshness=BatteryFreshness::Fresh;d.source=BatterySource::BluetoothLe;d.updatedAtUnixSec=now-120;
        if (!d.isCharging && d.category == DeviceCategory::Mouse) { d.forecastText = en ? L"5d" : L"5 дн."; d.forecastSamples = 14; }
        if (!d.isCharging && d.category == DeviceCategory::Keyboard) { d.forecastText = en ? L"12d" : L"12 дн."; d.forecastSamples = 9; }
        battery.devices.push_back(d);
    }
    AiQuotaSnapshot ai;
    struct Q{const char* id;const wchar_t* label;const wchar_t* plan;double used5;int reset5;double usedWeek;int resetWeek;};
    for(const Q& q:{Q{"codex",L"Codex",L"Plus",37,2*3600+15*60,6,4*86400+3600},Q{"antigravity",L"Gemini",L"",88,3600+28*60,59,5*86400}}) {
        AiProviderSnapshot p;p.providerId=q.id;p.label=q.label;p.plan=q.plan;p.status=AiQuotaStatus::Ok;p.asOfUnixSec=now-20;
        p.windows={{AiWindowKind::Session5h, en ? L"5 hours" : L"5 часов", q.used5, now+q.reset5, 300, L""},
                   {AiWindowKind::Weekly, en ? L"Weekly" : L"Неделя", q.usedWeek, now+q.resetWeek, 10080, L""}};
        ai.providers.push_back(p);
    }
    CameraSnapshot cam{true, true, true, L"Chrome"};
    LaptopPowerInfo laptop{};
    if (laptopMode) {
        laptop.hasBattery = true;
        laptop.batteryPercent = 82;
        laptop.isCharging = false;
        laptop.powerMode = PowerModePreset::Balanced;
        laptop.brightnessPercent = 74;
    }
    const int64_t sleepExp = laptopMode ? (now + 42 * 60) : 0;
    popup.UpdateState(sensors,audio,media,battery,true,ai,true,laptopMode?KeepAwakeMode::SystemOnly:KeepAwakeMode::Off,cam,laptop,sleepExp);
}
void RenderSheet(const std::filesystem::path& directory, const std::string& lang = "ru") {
    const std::string prevLang = ActiveLanguageCode();
    SetLanguage(lang);
    const bool en = (ActiveLanguageCode() == "en");
    std::filesystem::create_directories(directory);
    Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
    Expect(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok,"Sheet encoder initialization");
    const int dpi=144; // 150 %: crisp enough to judge details on the sheet.
    const RectI monitor{0,0,DipToPx(1600,dpi),DipToPx(1000,dpi)};
    for(bool dark:{true,false}) {
        const std::wstring theme=dark?L"dark":L"light";
        UserConfig config;config.appearance.animate=false;config.appearance.theme=dark?ThemeMode::Dark:ThemeMode::Light;
        config.appearance.fontFamily = UiFontFamily::SegoeUiVariable;
        config.capsule.iconPack = CapsuleIconPack::Lucide;
        config.capsule.batteryCount=4;

        // 1. Modular capsule variants (icon packs, 5 fonts, widths, single-row, AI right-column, styles, toast)
        struct CapVariant {
            const wchar_t* slug;
            int widthDip;
            int devices;
            CapsuleIconPack pack;
            UiFontFamily font;
            bool singleRow;
            CapsuleAiLayout aiLayout;
            bool showToast;
            CapsuleStyle capStyle;
        };
        const CapVariant capVariants[] = {
            {L"phosphor-296", 326, 4, CapsuleIconPack::Phosphor, UiFontFamily::Inter,           false, CapsuleAiLayout::AutoBalance, false, CapsuleStyle::Glass},
            {L"lucide-296",   326, 4, CapsuleIconPack::Lucide,   UiFontFamily::Onest,           false, CapsuleAiLayout::AutoBalance, false, CapsuleStyle::Glass},
            {L"fluent-296",   326, 4, CapsuleIconPack::Fluent,   UiFontFamily::SegoeUiVariable, false, CapsuleAiLayout::AutoBalance, false, CapsuleStyle::Glass},
            {L"focus-only",   364, 3, CapsuleIconPack::Lucide,   UiFontFamily::SegoeUiVariable, false, CapsuleAiLayout::RightColumn, false, CapsuleStyle::Glass},
            {L"focus-360",    364, 3, CapsuleIconPack::Lucide,   UiFontFamily::SegoeUiVariable, false, CapsuleAiLayout::RightColumn, false, CapsuleStyle::Glass},
            {L"golos-240",    264, 2, CapsuleIconPack::Phosphor, UiFontFamily::GolosText,       false, CapsuleAiLayout::RightColumn, false, CapsuleStyle::Glass},
            {L"plex-240",     264, 2, CapsuleIconPack::Phosphor, UiFontFamily::IbmPlexSans,     false, CapsuleAiLayout::RightColumn, false, CapsuleStyle::Transparent},
            {L"compact-192",  192, 4, CapsuleIconPack::Phosphor, UiFontFamily::Inter,           false, CapsuleAiLayout::AutoBalance, false, CapsuleStyle::Glass},
            {L"single-340",   360, 2, CapsuleIconPack::Phosphor, UiFontFamily::Inter,           true,  CapsuleAiLayout::AutoBalance, false, CapsuleStyle::Glass},
            {L"toast",        264, 2, CapsuleIconPack::Phosphor, UiFontFamily::Inter,           false, CapsuleAiLayout::AutoBalance, true,  CapsuleStyle::Glass},
        };
        for (const auto& cv : capVariants) {
            auto ccfg = config;
            ccfg.appearance.fontFamily = cv.font;
            ccfg.appearance.capsuleStyle = cv.capStyle;
            ccfg.capsule.iconPack = cv.pack;
            ccfg.capsule.singleRow = cv.singleRow;
            ccfg.capsule.aiLayout = cv.aiLayout;
            CapsuleWindow capsule;
            capsule.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ccfg.themeStyle, [](const PanelTarget&){}, []{});
            capsule.ApplySettings(ccfg);
            auto sm = SheetMetrics(cv.devices);
            if (wcscmp(cv.slug, L"golos-240") == 0) {
                // Show paused sleeping equalizer state on sheet-capsule.png
                sm.mediaPlaying = false;
                sm.mediaHasSession = true;
            } else if (wcscmp(cv.slug, L"plex-240") == 0) {
                // Show idle dimmed sleeping equalizer state on sheet-capsule.png
                sm.mediaPlaying = false;
                sm.mediaHasSession = false;
            } else if (wcscmp(cv.slug, L"focus-only") == 0) {
                // Show solo Focus micro-pill (04:59 + subtle progress bar, no divider fence).
                sm.focusVisible = true;
                sm.focusIsBreak = false;
                sm.focusPaused = false;
                sm.focusProgress = 0.72f;
                sm.focusText = L"04:59";
                sm.mediaPlaying = false;
                sm.mediaHasSession = true;
            } else if (wcscmp(cv.slug, L"focus-360") == 0) {
                // Show live Focus ring + MM:SS and KeepAwake stacked cleanly to the left of the equalizer.
                sm.focusVisible = true;
                sm.focusIsBreak = false;
                sm.focusPaused = false;
                sm.focusProgress = 0.72f;
                sm.focusText = L"24:15";
                sm.keepAwakeVisible = true;
                sm.keepAwakeDisplay = true;
                sm.keepAwakeText = en ? L"1h 20m" : L"1ч 20м";
            }
            capsule.UpdateMetrics(sm);
            const auto density = cv.widthDip >= 240 ? CapsuleDensity::Full : CapsuleDensity::Compact;
            capsule.ApplyLayout({true, density, false, {0, 0, DipToPx(cv.widthDip, dpi), DipToPx(44, dpi)}, cv.widthDip}, dpi);
            if (cv.showToast) capsule.ShowVolumeToast(64, false);
            std::vector<uint8_t> px; int w = 0, h = 0;
            Expect(capsule.CaptureCanvas(px, w, h) &&
                   SavePixels(px, w, h, directory / (L"capsule-" + theme + L"-" + cv.slug + L".png")),
                   "Sheet capsule variant");
            capsule.Destroy(); Drain();
        }

        // 1b. Custom styled TooltipWindow preview (Dark & Light, 150% DPI)
        {
            TooltipWindow tip;
            tip.Create(GetModuleHandleW(nullptr));
            tip.Configure(ThemeStyle::LiquidGlassLite, dark, false,
                          ResolveAccent(AccentPreset::Graphite, dark), UiFontFamily::Inter, false);
            tip.ShowImmediate({200, 200, 240, 240},
                              en ? L"Microphone on\nClick to mute" : L"Микрофон включён\nНажмите, чтобы выключить", dpi, true);
            std::vector<uint8_t> tpx; int tw = 0, th = 0;
            Expect(tip.CaptureCanvas(tpx, tw, th) &&
                   SavePixels(tpx, tw, th, directory / (L"tooltip-" + theme + L".png")),
                   "Sheet tooltip preview");
            tip.Destroy(); Drain();
        }

        // 2. Modular popup variants (all 4 styles, 5 fonts, 3 text scales, icon packs, widths, DPI)
        const RectI anchor{monitor.right-DipToPx(260,dpi),monitor.bottom-DipToPx(46,dpi),monitor.right-DipToPx(20,dpi),monitor.bottom-DipToPx(2,dpi)};
        struct View {
            const wchar_t* name;
            PanelTarget target;
            bool playing;
            int widthDip;
            int viewDpi;
            ThemeStyle style;
            AccentPreset accent;
            UiFontFamily font;
            UiTextScale textScale;
            CapsuleIconPack pack;
            PopupHeaderMode header;
            bool compactSys;
            int density;
            bool laptop;
            bool openMixer;
            bool darkOnly;
        };
        const View views[] = {
            {L"quiet",     {}, true,  400, 144, ThemeStyle::LiquidGlassLite, AccentPreset::Cobalt,   UiFontFamily::SegoeUiVariable, UiTextScale::Normal,  CapsuleIconPack::Lucide,   PopupHeaderMode::Hidden,       false, 1, false, false, false},
            {L"liquid",    {}, true,  400, 144, ThemeStyle::LiquidGlass,     AccentPreset::Indigo,   UiFontFamily::Onest,           UiTextScale::Normal,  CapsuleIconPack::Phosphor, PopupHeaderMode::Hidden,       false, 1, false, false, false},
            {L"win11",     {}, true,  400, 144, ThemeStyle::Win11Hybrid,     AccentPreset::Cobalt,   UiFontFamily::SegoeUiVariable, UiTextScale::Normal,  CapsuleIconPack::Fluent,   PopupHeaderMode::SmartCompact, false, 1, true,  false, false},
            {L"solid",     {}, true,  400, 144, ThemeStyle::CleanSolid,      AccentPreset::Emerald,  UiFontFamily::IbmPlexSans,     UiTextScale::Normal,  CapsuleIconPack::Lucide,   PopupHeaderMode::SmartCompact, false, 1, false, true,  false},
            {L"system",    {}, false, 400, 144, ThemeStyle::LiquidGlassLite, AccentPreset::Graphite, UiFontFamily::SegoeUiVariable, UiTextScale::Normal,  CapsuleIconPack::Phosphor, PopupHeaderMode::Hidden,       false, 0, false, false, true},
            {L"large",     {}, true,  400, 144, ThemeStyle::LiquidGlassLite, AccentPreset::Cobalt,   UiFontFamily::Onest,           UiTextScale::Large,   CapsuleIconPack::Phosphor, PopupHeaderMode::SmartCompact, false, 1, true,  false, true},
            {L"narrow340", {}, true,  340, 144, ThemeStyle::LiquidGlassLite, AccentPreset::Cobalt,   UiFontFamily::SegoeUiVariable, UiTextScale::Large,   CapsuleIconPack::Lucide,   PopupHeaderMode::Hidden,       false, 1, false, false, true},
            {L"dpi96",     {}, true,  400,  96, ThemeStyle::LiquidGlassLite, AccentPreset::Graphite, UiFontFamily::IbmPlexSans,     UiTextScale::Normal,  CapsuleIconPack::Phosphor, PopupHeaderMode::Hidden,       false, 1, false, false, true},
        };
        for (const auto& view : views) {
            if (!dark && view.darkOnly) continue;
            PopupWindow popup;
            popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, view.style, true);
            auto viewConfig = config;
            viewConfig.themeStyle = view.style;
            viewConfig.appearance.backdrop = (view.style == ThemeStyle::CleanSolid) ? BackdropType::Solid : BackdropType::Acrylic;
            viewConfig.appearance.accent = view.accent;
            viewConfig.appearance.fontFamily = view.font;
            viewConfig.appearance.textScale = view.textScale;
            viewConfig.capsule.iconPack = view.pack;
            viewConfig.popup.widthDip = view.widthDip;
            viewConfig.popup.headerMode = view.header;
            viewConfig.popup.compactSystem = view.compactSys;
            viewConfig.popup.density = view.density;
            popup.ApplySettings(viewConfig);
            PublishSheet(popup, view.playing, 3, view.laptop);
            // Show the quiet update badge dot on liquid (compact footer), win11 (expanded footer) and solid.
            if (wcscmp(view.name, L"liquid") == 0 || wcscmp(view.name, L"win11") == 0 || wcscmp(view.name, L"solid") == 0) {
                popup.SetAvailableUpdateVersion(L"1.3.0");
            }
            const RectI vMon{0, 0, DipToPx(1600, view.viewDpi), DipToPx(1000, view.viewDpi)};
            const RectI vAnc{vMon.right - DipToPx(260, view.viewDpi), vMon.bottom - DipToPx(44, view.viewDpi),
                             vMon.right - DipToPx(20, view.viewDpi),  vMon.bottom - DipToPx(4, view.viewDpi)};
            popup.ShowAt(vAnc, vMon, view.viewDpi, false);
            popup.NavigateTo(view.target);
            if (view.openMixer) popup.SetMixerExpanded(true);
            Drain();
            std::vector<uint8_t> px; int w = 0, h = 0;
            Expect(popup.CaptureCanvas(px, w, h) &&
                   SavePixels(px, w, h, directory / (L"popup-" + theme + L"-" + view.name + L".png")),
                   "Sheet popup variant");
            popup.Hide(); popup.Destroy(); Drain();
        }

        // 2a. v1.1 Stage 2 device states: empty block with the diagnostics button, 2.4 GHz receivers + hint.
        for (int mode : {1, 2}) {
            PopupActions stageActions;
            stageActions.onExportDiagnostics = []{};
            PopupWindow popup;
            popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true, stageActions);
            auto viewConfig = config;
            viewConfig.themeStyle = ThemeStyle::LiquidGlassLite;
            viewConfig.appearance.accent = AccentPreset::Cobalt;
            viewConfig.popup.media = false;
            popup.ApplySettings(viewConfig);
            PublishSheet(popup, false, 0, false, mode);
            popup.ShowAt(anchor, monitor, dpi, false);
            Drain();
            std::vector<uint8_t> px; int w = 0, h = 0;
            Expect(popup.CaptureCanvas(px, w, h) &&
                   SavePixels(px, w, h, directory / (L"popup-" + theme + (mode == 1 ? L"-nodevices.png" : L"-receivers.png"))),
                   "Sheet popup Stage 2 devices state");
            popup.Hide(); popup.Destroy(); Drain();
        }

        // 2a'. v1.1 Stage 3 devices: AirPods card (L / R / case), Wave 2 headsets, mouse and keyboard;
        // the dark theme also in the "rich" and "compact" card densities.
        for (int stageDensity : {1, 2, 0}) {
            if (!dark && stageDensity != 1) continue;
            PopupWindow popup;
            popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true);
            auto viewConfig = config;
            viewConfig.themeStyle = ThemeStyle::LiquidGlassLite;
            viewConfig.appearance.accent = AccentPreset::Cobalt;
            viewConfig.popup.media = false;
            viewConfig.popup.density = stageDensity;
            popup.ApplySettings(viewConfig);
            PublishSheet(popup, false, 0, false, 3);
            popup.ShowAt(anchor, monitor, dpi, false);
            Drain();
            std::vector<uint8_t> px; int w = 0, h = 0;
            const std::wstring suffix = stageDensity == 2 ? L"-wave2-rich.png" : (stageDensity == 0 ? L"-wave2-compact.png" : L"-wave2.png");
            Expect(popup.CaptureCanvas(px, w, h) && SavePixels(px, w, h, directory / (L"popup-" + theme + suffix)),
                   "Sheet popup Stage 3 devices state");
            popup.Hide(); popup.Destroy(); Drain();
        }

        // 2b. Interactive click overlays (real clicks on output, mic, mixer, device, AI card, keep-awake timer)
        {
            PopupWindow popup;
            popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true);
            auto ovCfg = config;
            ovCfg.themeStyle = ThemeStyle::LiquidGlassLite;
            ovCfg.appearance.backdrop = BackdropType::Acrylic;
            ovCfg.appearance.accent = AccentPreset::Cobalt;
            ovCfg.appearance.fontFamily = UiFontFamily::SegoeUiVariable;
            ovCfg.capsule.iconPack = CapsuleIconPack::Lucide;
            ovCfg.popup.widthDip = 400;
            ovCfg.popup.headerMode = PopupHeaderMode::Hidden;
            popup.ApplySettings(ovCfg);
            PublishSheet(popup, true, 3, false);
            popup.ShowAt(anchor, monitor, dpi, false);
            Drain();
            const wchar_t* ovTags[] = {L"output", L"mic", L"mixer", L"device", L"ai", L"keep_awake", L"focus", L"system"};
            for (const wchar_t* tag : ovTags) {
                RECT tr{};
                if (popup.FindTargetRect(tag, tr)) {
                    const int cx = (tr.left + tr.right) / 2;
                    const int cy = (tr.top + tr.bottom) / 2;
                    SendMessageW(popup.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
                    SendMessageW(popup.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
                    Drain();
                    std::vector<uint8_t> px; int w = 0, h = 0;
                    Expect(popup.HasOpenOverlay() && popup.CaptureCanvas(px, w, h) &&
                           SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-" + tag + L".png")),
                           "Sheet clicked overlay capture");
                    SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
                    Drain();
                } else {
                    Expect(false, "Sheet clicked overlay trigger found");
                }
            }
            // Capture active Focus countdown popover too.
            {
                FocusSnapshot activeFoc{};
                activeFoc.phase = FocusPhase::Work;
                activeFoc.paused = false;
                activeFoc.totalSeconds = 25 * 60;
                activeFoc.remainingSeconds = 24 * 60 + 15;
                activeFoc.lastWorkMinutes = 25;
                SystemSensorsSnapshot ss{}; AudioSnapshot aa{}; MediaSnapshot mm{}; BatterySnapshot bb{}; AiQuotaSnapshot qq{};
                popup.UpdateState(ss, aa, mm, bb, false, qq, false, KeepAwakeMode::Off, {}, {}, 0, {}, activeFoc);
                popup.NavigateTo({PanelSection::Focus, L""});
                Drain();
                std::vector<uint8_t> px; int w = 0, h = 0;
                Expect(popup.HasOpenOverlay() && popup.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-focus_active.png")),
                       "Sheet active Focus popover capture");
                SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
                Drain();
            }
            // Capture native glass Focus completion toast.
            {
                FocusToastWindow toast;
                const COLORREF acc = ResolveAccent(AccentPreset::Graphite, dark);
                Expect(toast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                  CapsuleIconPack::Phosphor, dark, false, acc, FocusPhase::Work, 25, 25,
                                  anchor, monitor, dpi, {}, 0),
                       "Sheet FocusToastWindow show");
                Drain();
                std::vector<uint8_t> px; int w = 0, h = 0;
                Expect(toast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-focus_toast.png")),
                       "Sheet FocusToastWindow capture");
                toast.Destroy();
                Drain();
            }
            // Capture unified ToastWindow for new version notification (Quiet Glass + CleanSolid).
            {
                ToastWindow updToast;
                const COLORREF acc = ResolveAccent(AccentPreset::Cobalt, dark);
                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildUpdateToastContent(L"1.2.0", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet update ToastWindow glass show");
                Drain();
                std::vector<uint8_t> px; int w = 0, h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-update_toast.png")),
                       "Sheet update ToastWindow glass capture");
                updToast.Destroy();
                Drain();

                AppearanceSettings solidApp = ovCfg.appearance;
                solidApp.backdrop = BackdropType::Solid;
                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::CleanSolid, solidApp,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildUpdateToastContent(L"1.2.0", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet update ToastWindow CleanSolid show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-update_toast_solid.png")),
                       "Sheet update ToastWindow CleanSolid capture");
                updToast.Destroy();
                Drain();

                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildCrashToastContent({}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet crash ToastWindow glass show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-crash_toast.png")),
                       "Sheet crash ToastWindow glass capture");
                updToast.Destroy();
                Drain();

                // Unified notification toasts (Step 4): low battery, critical battery, charged 100%, AI low, AI restored.
                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildBatteryLowToastContent(L"MX Master 3S", 15, false, en ? L"2d" : L"2 дн.", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet battery low ToastWindow show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-battery_low_toast.png")),
                       "Sheet battery low ToastWindow capture");
                updToast.Destroy();
                Drain();

                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildBatteryLowToastContent(L"MX Master 3S", 5, true, en ? L"3h" : L"3 ч", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet battery critical ToastWindow show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-battery_crit_toast.png")),
                       "Sheet battery critical ToastWindow capture");
                updToast.Destroy();
                Drain();

                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildBatteryFullToastContent(L"MX Keys Mini", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet battery full ToastWindow show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-battery_full_toast.png")),
                       "Sheet battery full ToastWindow capture");
                updToast.Destroy();
                Drain();

                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildAiQuotaToastContent(false, L"Codex", en ? L"5h" : L"5ч", 8, en ? L"1h 20m" : L"1ч 20м", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet AI low ToastWindow show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-ai_low_toast.png")),
                       "Sheet AI low ToastWindow capture");
                updToast.Destroy();
                Drain();

                Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, ovCfg.appearance,
                                     CapsuleIconPack::Lucide, dark, false, acc,
                                     BuildAiQuotaToastContent(true, L"Codex", en ? L"5h" : L"5ч", 100, L"", {}, {}, 0),
                                     anchor, monitor, dpi),
                       "Sheet AI restored ToastWindow show");
                Drain();
                px.clear(); w = 0; h = 0;
                Expect(updToast.CaptureCanvas(px, w, h) &&
                       SavePixels(px, w, h, directory / (L"overlay-" + theme + L"-ai_recovered_toast.png")),
                       "Sheet AI restored ToastWindow capture");
                updToast.Destroy();
                Drain();
            }
            popup.Hide(); popup.Destroy(); Drain();
        }

        // 3. Settings: capture ALL 6 tabs in BOTH Dark and Light themes without clipping.
        SettingsWindow settings; BatterySnapshot battery;
        for (const auto& item : SheetMetrics(4).batteries) {
            BatteryDeviceView d; d.id = item.id; d.name = item.name; d.shortName = item.name;
            d.category = item.category; d.percent = item.percent; d.isConnected = true;
            battery.devices.push_back(d);
        }
        {
            BatteryDeviceView g4; g4.id = L"g435"; g4.name = L"Logitech G435"; g4.shortName = g4.name;
            g4.category = DeviceCategory::Headset; g4.percent = -1; g4.isConnected = true;
            g4.note = Tr("battery.note.g435_dongle");
            battery.devices.push_back(g4);
        }
        {
            BatteryDeviceView guest; guest.id = L"guest-mouse"; guest.name = en ? L"Guest mouse" : L"Чужая мышь"; guest.shortName = guest.name;
            guest.category = DeviceCategory::Mouse; guest.percent = 64; guest.isConnected = false;
            battery.devices.push_back(guest);
        }
        CapsuleWindow capsule;
        capsule.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, config.themeStyle, [](const PanelTarget&){}, []{});
        capsule.ApplySettings(config); capsule.UpdateMetrics(SheetMetrics(4));
        capsule.ApplyLayout({true, CapsuleDensity::Full, false, {0, 0, DipToPx(240, dpi), DipToPx(40, dpi)}, 240}, dpi);
        SettingsUpdateHooks sheetUpd;
        sheetUpd.onCheckNow = []{};
        sheetUpd.onInstallUpdate = []{};
        sheetUpd.onExportDiagnostics = []{};
        SettingsHotkeyHooks sheetHk;
        sheetHk.initialStatuses = {
            HotkeyRegStatus::Registered,
            HotkeyRegStatus::ConflictOther,
            HotkeyRegStatus::Unbound,
            HotkeyRegStatus::Registered
        };
        UserConfig settingsCfg = config;
        settingsCfg.language = lang;
        settingsCfg.hotkeys.togglePopup = "Ctrl+Alt+T";
        settingsCfg.hotkeys.toggleMic = "Ctrl+Alt+M";
        settingsCfg.hotkeys.toggleFocus = "Ctrl+Shift+F";
        SettingsHwReportHooks sheetHw;
        sheetHw.onRequestCandidates = []() {};
        sheetHw.onSendReports = [](const std::vector<diag::HwReportPayload>&) {};
        SettingsWindowHooks sheetWin;
        sheetWin.initialCpuTemp = dark
            ? CpuTempReading{47, CpuTempSource::AcpiThermalZone, true}
            : CpuTempReading{52, CpuTempSource::MsiAfterburner, false};
        if (settings.Show(GetModuleHandleW(nullptr), capsule.Hwnd(), settingsCfg, battery,
                          [](const UserConfig&){ return true; }, false, {}, &capsule, {}, {}, true,
                          std::move(sheetUpd), {}, std::move(sheetHk), std::move(sheetHw), std::move(sheetWin))) {
            Drain();
            const wchar_t* slugs[] = {L"appearance", L"capsule", L"popup",  L"devices",    L"quotas",    L"general"};
            for (int i = 0; i < 6; ++i) {
                settings.SelectPage(i);
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings page layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / (L"settings-" + theme + L"-" + slugs[i] + L".png")),
                       "Sheet settings page");
            }
            // Capture scrolled General tab showing the Hotkeys card (with bound, conflict, and empty rows).
            settings.SelectPage(5);
            Drain();
            SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_NEXT, 0);
            Drain(); Sleep(20); Drain();
            Expect(settings.VerifyLayoutIntegrity(), "Sheet settings hotkeys layout valid");
            Expect(SaveWindow(settings.Hwnd(), directory / (L"settings-" + theme + L"-hotkeys.png")),
                   "Sheet settings hotkeys");

            // Capture CPU temperature "sensor not detected" state with the two helper links.
            {
                settings.SetCpuTempReading(CpuTempReading{});
                settings.SelectPage(5);
                Drain();
                SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_HOME, 0);
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings cpu temp missing layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / (dark ? L"settings-extra-cputemp-missing.png"
                                                                     : L"settings-extra-cputemp-missing-light.png")),
                       "Sheet settings cpu temp missing");
                settings.SetCpuTempReading(dark
                    ? CpuTempReading{47, CpuTempSource::AcpiThermalZone, true}
                    : CpuTempReading{52, CpuTempSource::MsiAfterburner, false});
            }

            if (dark) {
                // Verify live search finds all 4 hotkey rows cleanly in both RU and EN.
                settings.SetSearchQuery(en ? L"hotkeys" : L"горячие клавиши");
                Drain(); Sleep(20); Drain();
                Expect(settings.SearchResultCount() >= 4, "Live search finds all 4 hotkey rows");
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings hotkeys search layout valid");

                // Edge-case audit shots: (1) live search, (2) scrolled custom quick slot with 18 icons, (3) 760x540 Large 110% + reset pills.
                settings.SetSearchQuery(en ? L"microphone" : L"микрофон");
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings live search layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-search.png"), "Sheet settings live search");

                settings.SetSearchQuery(L"");
                settings.SelectPage(3);
                Drain();
                SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_END, 0);
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings devices bottom layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-devices-bottom.png"), "Sheet settings devices bottom");

                {
                    auto makeSample = [](const wchar_t* label, const char* transport, const char* vid, const char* pid,
                                         bool known, bool sent) {
                        diag::HwReportCandidate sample;
                        sample.displayLabel = label;
                        sample.isKnownSupported = known;
                        sample.alreadySent = sent;
                        sample.payload.schemaVersion = 1;
                        sample.payload.appVersion = "1.3.0";
                        sample.payload.osBranch = "11-24H2";
                        sample.payload.osArch = "x64";
                        sample.payload.gpuPciVendor = "10de";
                        sample.payload.gpuPciDevice = "28e0";
                        sample.payload.device.transport = transport;
                        sample.payload.device.vid = vid;
                        sample.payload.device.pid = pid;
                        sample.payload.device.bcdDeviceMajor = "01";
                        sample.payload.device.interfaceNum = 2;
                        sample.payload.device.hidUsagePage = "0xff02";
                        sample.payload.device.hidUsage = "0x0002";
                        sample.payload.device.hidReportDescriptorHex = "01ff020002001100110000010801080000";
                        sample.sigHash = diag::ComputeHwReportSigHash(sample.payload);
                        return sample;
                    };
                    std::vector<diag::HwReportCandidate> cands = {
                        makeSample(L"Wireless Gaming Mouse 4K", "usb", "2999", "fa09", false, false),
                        makeSample(L"MX Master 3S", "ble", "046d", "b034", true, false),
                        makeSample(L"AULA-F75 5.0 KB", "ble", "05ac", "024f", true, true),
                    };
                    settings.OpenHwReportModal();
                    settings.SetHwReportCandidates(cands);
                    Drain(); Sleep(20); Drain();
                    Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-hwreport.png"), "Sheet settings hwreport modal");
                    settings.SetHwReportTechDetailsExpanded(true);
                    Drain(); Sleep(20); Drain();
                    Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-hwreport-tech.png"), "Sheet settings hwreport modal tech");
                    SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
                    Drain();
                }

                UserConfig customCfg = settingsCfg;
                customCfg.quickSlots = DefaultPopupQuickSlots();
                customCfg.quickSlots[4] = {QuickActionType::CustomApp, L"Telegram", L"C:\\Apps\\Telegram.exe", L"--minimized", "app_chat", false};
                settings.Refresh(customCfg);
                settings.SelectPage(2);
                Drain();
                SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_END, 0);
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings custom slot layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-customslot.png"), "Sheet settings custom slot");

                {
                    UpdateState availUpd;
                    availUpd.status = UpdateStatus::Available;
                    availUpd.release.version = "1.3.2";
                    availUpd.release.tagName = "v1.3.2";
                    availUpd.release.htmlUrl = L"https://github.com/tamado-app/tamado/releases/tag/v1.3.2";
                    availUpd.release.assetDownloadUrl = L"https://github.com/tamado-app/tamado/releases/download/v1.3.2/Tamado-1.3.2-win64-setup.exe";
                    availUpd.message = TrFmt("update.available_msg", {{"version", L"1.3.2"}});
                    settings.SetUpdateState(availUpd);
                    settings.FocusUpdatesSection();
                    Drain(); Sleep(20); Drain();
                    Expect(settings.VerifyLayoutIntegrity(), "Sheet settings available update layout valid");
                    Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-updates-avail.png"),
                           "Sheet settings available update");
                }

                UserConfig narrowCfg = settingsCfg;
                narrowCfg.appearance.textScale = UiTextScale::Large;
                narrowCfg.appearance.tintPercent = 45;
                narrowCfg.appearance.capsuleTintPercent = 55;
                settings.Refresh(narrowCfg);
                settings.SelectPage(0);
                SetWindowPos(settings.Hwnd(), nullptr, 0, 0, DipToPx(760, dpi), DipToPx(540, dpi),
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                Drain();
                SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_END, 0);
                Drain(); Sleep(20); Drain();
                Expect(settings.VerifyLayoutIntegrity(), "Sheet settings narrow 110% layout valid");
                Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-narrow110.png"), "Sheet settings narrow 110%");
            } else {
                auto makeSample = [](const wchar_t* label, const char* transport, const char* vid, const char* pid,
                                     bool known, bool sent) {
                    diag::HwReportCandidate sample;
                    sample.displayLabel = label;
                    sample.isKnownSupported = known;
                    sample.alreadySent = sent;
                    sample.payload.schemaVersion = 1;
                    sample.payload.appVersion = "1.3.0";
                    sample.payload.osBranch = "11-24H2";
                    sample.payload.osArch = "x64";
                    sample.payload.gpuPciVendor = "10de";
                    sample.payload.gpuPciDevice = "28e0";
                    sample.payload.device.transport = transport;
                    sample.payload.device.vid = vid;
                    sample.payload.device.pid = pid;
                    sample.payload.device.bcdDeviceMajor = "01";
                    sample.payload.device.interfaceNum = 2;
                    sample.payload.device.hidUsagePage = "0xff02";
                    sample.payload.device.hidUsage = "0x0002";
                    sample.payload.device.hidReportDescriptorHex = "01ff020002001100110000010801080000";
                    sample.sigHash = diag::ComputeHwReportSigHash(sample.payload);
                    return sample;
                };
                settings.SelectPage(3);
                Drain();
                settings.OpenHwReportModal();
                settings.SetHwReportCandidates({
                    makeSample(L"Wireless Gaming Mouse 4K", "usb", "2999", "fa09", false, false),
                    makeSample(L"MX Master 3S", "ble", "046d", "b034", true, false),
                });
                Drain(); Sleep(20); Drain();
                Expect(SaveWindow(settings.Hwnd(), directory / L"settings-extra-hwreport-light.png"), "Sheet settings hwreport light modal");
                SendMessageW(settings.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
                Drain();
            }
            settings.Close(); Drain();
        }
        capsule.Destroy(); Drain();
    }
    SetLanguage(prevLang);
    Gdiplus::GdiplusShutdown(token);
}
void TestPass4Features() {
    // 1. Capsule AI right-column stacking saves horizontal width compared to bottom-row layout.
    UserConfig cfgStacked;
    cfgStacked.appearance.animate = false;
    cfgStacked.capsule.aiLayout = CapsuleAiLayout::RightColumn;
    cfgStacked.capsule.batteryCount = 2;

    UserConfig cfgBottom = cfgStacked;
    cfgBottom.capsule.aiLayout = CapsuleAiLayout::BottomRow;

    CapsuleMetrics cm = SheetMetrics(2);
    const RectI slot{0, 0, 420, 40};

    CapsuleWindow capStacked;
    capStacked.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, cfgStacked.themeStyle, [](const PanelTarget&){}, []{});
    capStacked.ApplySettings(cfgStacked);
    capStacked.UpdateMetrics(cm);
    capStacked.ApplyLayout({true, CapsuleDensity::Full, false, slot, 420}, 96);
    const RECT pillStacked = capStacked.PillRect();
    const auto areasStacked = capStacked.TargetAreas();

    CapsuleWindow capBottom;
    capBottom.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, cfgBottom.themeStyle, [](const PanelTarget&){}, []{});
    capBottom.ApplySettings(cfgBottom);
    capBottom.UpdateMetrics(cm);
    capBottom.ApplyLayout({true, CapsuleDensity::Full, false, slot, 420}, 96);
    const RECT pillBottom = capBottom.PillRect();

    const int wStacked = pillStacked.right - pillStacked.left;
    const int wBottom = pillBottom.right - pillBottom.left;
    Expect(wStacked > 0 && wBottom > 0 && wStacked < wBottom,
           "Right-column 2-row AI layout produces a narrower capsule than bottom-row layout");

    int aiTopCount = 0, aiBotCount = 0;
    for (const auto& [rc, target] : areasStacked) {
        if (target.section == PanelSection::AiQuotas) {
            if (rc.top < 15) ++aiTopCount;
            else ++aiBotCount;
        }
    }
    Expect(aiTopCount == 1 && aiBotCount == 1, "Right-column layout places one AI quota on row 1 and one on row 2");

    // 2. Mouse wheel over capsule invokes volume callback when enabled.
    int wheelDeltaNotches = 0;
    capStacked.SetVolumeWheelCallback([&](int notches) { wheelDeltaNotches += notches; });
    SendMessageW(capStacked.Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(10, 10));
    Expect(wheelDeltaNotches == 1, "Capsule WM_MOUSEWHEEL fires volume wheel callback");
    capStacked.ShowVolumeToast(64, false);
    std::vector<uint8_t> toastPx; int tw = 0, th = 0;
    Expect(capStacked.CaptureCanvas(toastPx, tw, th) && !toastPx.empty(), "Capsule volume toast renders cleanly");
    capStacked.Destroy();
    capBottom.Destroy();

    // 3. Popup opens app mixer as a floating overlay without changing popup height, and respects brightnessSlider toggle.
    PopupWindow popup;
    popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true);
    UserConfig pcfg;
    pcfg.appearance.animate = false;
    pcfg.popup.headerMode = PopupHeaderMode::SmartCompact;
    pcfg.popup.brightnessSlider = true;
    popup.ApplySettings(pcfg);
    PublishSheet(popup, true, 3, true);
    const RectI mon{0, 0, 1920, 1080};
    const RectI anc{1400, 1036, 1640, 1076};
    popup.ShowAt(anc, mon, 96, false);
    RECT rWithBright{};
    GetWindowRect(popup.Hwnd(), &rWithBright);
    popup.SetMixerExpanded(true);
    Drain();
    RECT rWithMixerOverlay{};
    GetWindowRect(popup.Hwnd(), &rWithMixerOverlay);
    Expect(popup.HasOpenOverlay() && popup.IsMixerExpanded(), "Mixer opens as a floating overlay");
    Expect((rWithMixerOverlay.bottom - rWithMixerOverlay.top) == (rWithBright.bottom - rWithBright.top),
           "Opening floating app mixer overlay must NOT change popup window height");
    std::vector<uint8_t> popPx; int pw = 0, ph = 0;
    Expect(popup.CaptureCanvas(popPx, pw, ph) && !popPx.empty(),
           "Popup with album art, glow, floating app mixer, laptop brightness and forecast renders cleanly");
    popup.SetMixerExpanded(false);
    pcfg.popup.brightnessSlider = false;
    popup.ApplySettings(pcfg);
    Drain();
    RECT rNoBright{};
    GetWindowRect(popup.Hwnd(), &rNoBright);
    Expect((rNoBright.bottom - rNoBright.top) < (rWithBright.bottom - rWithBright.top),
           "Disabling brightnessSlider hides the brightness row cleanly");
    popup.Hide();
    popup.Destroy();
}

void TestStage8Pass2UiMechanics() {
    const HINSTANCE inst = GetModuleHandleW(nullptr);

    // 1. Custom TooltipWindow: styled layered rendering, WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, zero GDI/USER leaks.
    TooltipWindow tip;
    Expect(tip.Create(inst), "Create custom TooltipWindow");
    const LONG_PTR ex = GetWindowLongPtrW(tip.Hwnd(), GWL_EXSTYLE);
    Expect((ex & WS_EX_NOACTIVATE) != 0 && (ex & WS_EX_TRANSPARENT) != 0 && (ex & WS_EX_LAYERED) != 0,
           "TooltipWindow never steals focus or intercepts mouse input");
    tip.Configure(ThemeStyle::LiquidGlassLite, true, false, RGB(214, 220, 232), UiFontFamily::Inter, false);
    const RECT anchor{400, 400, 436, 436};
    tip.ShowImmediate(anchor, L"Микрофон включён\nНажмите, чтобы выключить", 96, true);
    Expect(tip.IsVisible() && tip.Text().find(L"Микрофон") != std::wstring::npos, "TooltipWindow displays immediately");
    std::vector<uint8_t> tipPx; int tw = 0, th = 0;
    Expect(tip.CaptureCanvas(tipPx, tw, th) && tw > 60 && th > 28 && !tipPx.empty(),
           "TooltipWindow renders non-empty multi-line canvas");
    tip.Hide();
    Expect(!tip.IsVisible(), "TooltipWindow hides cleanly");
    const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userBefore = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (int i = 0; i < 10; ++i) {
        tip.ShowImmediate({300 + i * 24, 300, 330 + i * 24, 330}, L"Подсказка #" + std::to_wstring(i), 96, true);
        Drain();
        tip.Hide();
    }
    const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userAfter = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Expect(gdiAfter <= gdiBefore + 2 && userAfter <= userBefore + 2,
           "Repeated TooltipWindow show/hide cycles do not leak GDI or USER handles");
    tip.Destroy();
    Drain();

    // 2. Media hold prevents popup height jump on brief track switch, and collapses cleanly after expiry.
    PopupWindow popup;
    int powerModeCalls = 0;
    PowerModePreset lastPowerMode = PowerModePreset::Balanced;
    PopupActions actions;
    actions.onSetPowerMode = [&](PowerModePreset m) { ++powerModeCalls; lastPowerMode = m; };
    Expect(popup.Create(inst, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true, std::move(actions)),
           "Create popup for Pass 2 tests");
    UserConfig cfg;
    cfg.appearance.animate = false;
    cfg.popup.headerMode = PopupHeaderMode::SmartCompact;
    cfg.popup.media = true;
    popup.ApplySettings(cfg);
    popup.SetMediaHoldDurationMs(140);

    MediaSnapshot track1{true, true, L"Track One", L"Artist A"};
    LaptopPowerInfo desktopPower{};
    desktopPower.hasBattery = false;
    desktopPower.powerMode = PowerModePreset::Balanced;
    popup.UpdateState({}, {}, track1, {}, false, {}, false, KeepAwakeMode::Off, {}, desktopPower);
    popup.ShowAt({1400, 1036, 1640, 1076}, {0, 0, 1920, 1080}, 96, false);
    Drain();

    // 3. Power mode pill defaults OFF on desktop PC, ON on laptop, and can be enabled manually on PC.
    RECT pmRect{};
    Expect(!popup.FindTargetRect(L"power_mode", pmRect),
           "Power mode pill is hidden by default on desktop PC (hasBattery=false, powerModeButton=-1)");

    LaptopPowerInfo laptopPower = desktopPower;
    laptopPower.hasBattery = true;
    laptopPower.batteryPercent = 82;
    popup.UpdateState({}, {}, track1, {}, false, {}, false, KeepAwakeMode::Off, {}, laptopPower);
    Drain();
    Expect(popup.FindTargetRect(L"power_mode", pmRect),
           "Power mode pill is shown by default on laptop (hasBattery=true, powerModeButton=-1)");

    cfg.popup.powerModeButton = 1;
    popup.ApplySettings(cfg);
    popup.UpdateState({}, {}, track1, {}, false, {}, false, KeepAwakeMode::Off, {}, desktopPower);
    Drain();
    Expect(popup.FindTargetRect(L"power_mode", pmRect),
           "Power mode pill appears on desktop PC when manually enabled in Settings");
    if (!IsRectEmpty(&pmRect)) {
        const int cx = (pmRect.left + pmRect.right) / 2;
        const int cy = (pmRect.top + pmRect.bottom) / 2;
        SendMessageW(popup.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
        SendMessageW(popup.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
        Drain();
        Expect(powerModeCalls == 1 && lastPowerMode == PowerModePreset::Performance,
               "Clicking desktop power mode pill switches Balanced -> Performance");
        SendMessageW(popup.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
        SendMessageW(popup.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
        Drain();
        Expect(powerModeCalls == 2 && lastPowerMode == PowerModePreset::Quiet,
               "Second click switches Performance -> Quiet");
    }

    RECT rTrack1{};
    GetWindowRect(popup.Hwnd(), &rTrack1);
    const int hTrack1 = rTrack1.bottom - rTrack1.top;

    // Transient session drop (track switching) must NOT collapse popup height immediately.
    MediaSnapshot gap{};
    gap.hasSession = false;
    popup.UpdateState({}, {}, gap, {}, false, {}, false, KeepAwakeMode::Off, {}, desktopPower);
    Drain();
    RECT rDuringHold{};
    GetWindowRect(popup.Hwnd(), &rDuringHold);
    Expect(popup.IsMediaHeld() && (rDuringHold.bottom - rDuringHold.top) == hTrack1,
           "Media hold keeps popup height completely stable during brief track-switch gap");

    // New track arriving before hold expires cancels hold seamlessly with zero height jump.
    MediaSnapshot track2{true, true, L"Track Two", L"Artist B"};
    popup.UpdateState({}, {}, track2, {}, false, {}, false, KeepAwakeMode::Off, {}, desktopPower);
    Drain();
    RECT rTrack2{};
    GetWindowRect(popup.Hwnd(), &rTrack2);
    Expect(!popup.IsMediaHeld() && (rTrack2.bottom - rTrack2.top) == hTrack1,
           "Next track arriving during hold cancels hold without height jump");

    // Genuine stop: after hold duration expires, media card collapses cleanly.
    popup.UpdateState({}, {}, gap, {}, false, {}, false, KeepAwakeMode::Off, {}, desktopPower);
    Expect(popup.IsMediaHeld(), "Media hold starts on genuine session end");
    Sleep(200);
    Drain();
    RECT rCollapsed{};
    GetWindowRect(popup.Hwnd(), &rCollapsed);
    Expect(!popup.IsMediaHeld() && (rCollapsed.bottom - rCollapsed.top) < hTrack1,
           "Media card collapses cleanly once hold period expires");

    // 4. Pass 3.5: UiTextScale monotonic layout heights + Acrylic capsule zero left-tail invariant.
    {
        int heights[3] = {0, 0, 0};
        const UiTextScale scales[3] = {UiTextScale::Compact, UiTextScale::Normal, UiTextScale::Large};
        for (int i = 0; i < 3; ++i) {
            PopupWindow pScale;
            pScale.Create(inst, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true);
            UserConfig scfg;
            scfg.appearance.animate = false;
            scfg.appearance.fontFamily = UiFontFamily::Onest;
            scfg.appearance.textScale = scales[i];
            scfg.popup.headerMode = PopupHeaderMode::SmartCompact;
            pScale.ApplySettings(scfg);
            PublishSheet(pScale, true, 3, true);
            pScale.ShowAt({1400, 1034, 1640, 1078}, {0, 0, 1920, 1080}, 96, false);
            Drain();
            RECT pr{}; GetWindowRect(pScale.Hwnd(), &pr);
            heights[i] = pr.bottom - pr.top;
            pScale.Hide(); pScale.Destroy(); Drain();
        }
        Expect(heights[0] > 0 && heights[0] <= heights[1] && heights[1] <= heights[2] && heights[0] < heights[2],
               "UiTextScale (Compact/Normal/Large) scales popup row heights cleanly without collapsing");

        // Capsule HWND matches exact pill width from x=0 across Acrylic, Glass, and Transparent (zero left-tail overhang).
        CapsuleWindow capAcr;
        capAcr.Create(inst, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, [](const PanelTarget&){}, []{});
        UserConfig acfg;
        acfg.appearance.animate = false;
        acfg.capsule.customFont = true;
        acfg.capsule.fontFamily = UiFontFamily::Onest;
        acfg.capsule.textScale = UiTextScale::Large;
        for (CapsuleStyle cs : {CapsuleStyle::Acrylic, CapsuleStyle::Glass, CapsuleStyle::Transparent}) {
            acfg.appearance.capsuleStyle = cs;
            capAcr.ApplySettings(acfg);
            capAcr.UpdateMetrics(SheetMetrics(2));
            capAcr.ApplyLayout({true, CapsuleDensity::Full, false, {100, 100, 440, 144}, 340}, 96);
            Drain();
            const RECT prAcr = capAcr.PillRect();
            RECT wrAcr{}; GetWindowRect(capAcr.Hwnd(), &wrAcr);
            const RectI curRect = capAcr.CurrentRect();
            Expect(prAcr.left == 0 && prAcr.right > 40 && (wrAcr.right - wrAcr.left) == prAcr.right &&
                   curRect.left == wrAcr.left && curRect.right == wrAcr.right,
                   "Capsule HWND and CurrentRect() match exact visible pill width with zero left-tail overhang");
        }
        // Compact vs Large capsule text scale produces monotonically wider pill cleanly.
        acfg.appearance.capsuleStyle = CapsuleStyle::Glass;
        acfg.capsule.textScale = UiTextScale::Compact;
        capAcr.ApplySettings(acfg);
        capAcr.ApplyLayout({true, CapsuleDensity::Full, false, {100, 100, 440, 144}, 340}, 96);
        const int wCompact = capAcr.PillRect().right;
        acfg.capsule.textScale = UiTextScale::Large;
        capAcr.ApplySettings(acfg);
        capAcr.ApplyLayout({true, CapsuleDensity::Full, false, {100, 100, 440, 144}, 340}, 96);
        const int wLarge = capAcr.PillRect().right;
        Expect(wCompact > 40 && wLarge > wCompact, "Capsule independent textScale scales pill width cleanly");

        // Pass 3.5c: Right media button AirPods 1/2/3-click gestures + idle click + zero width jump between states.
        int mediaPP = 0, mediaNext = 0, mediaPrev = 0, mediaOpenPanel = 0;
        CapsuleWindow capMed;
        capMed.Create(inst, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                      [&](const PanelTarget& t) { if (t.section == PanelSection::Media) ++mediaOpenPanel; }, []{});
        capMed.SetMediaPlayPauseCallback([&] { ++mediaPP; });
        capMed.SetMediaNextCallback([&] { ++mediaNext; });
        capMed.SetMediaPrevCallback([&] { ++mediaPrev; });
        capMed.SetMediaClickWindowMs(80);
        UserConfig mcfg;
        mcfg.appearance.animate = false;
        mcfg.capsule.player = true;
        mcfg.capsule.gpuTemp = true;
        capMed.ApplySettings(mcfg);
        auto mIdle = SheetMetrics(3);
        mIdle.mediaPlaying = false; mIdle.mediaHasSession = false;
        capMed.UpdateMetrics(mIdle);
        capMed.ApplyLayout({true, CapsuleDensity::Full, false, {100, 100, 480, 144}, 380}, 96);
        const int wIdle = capMed.PillRect().right;
        const RECT mBtn = capMed.MediaButtonRect();
        Expect(!IsRectEmpty(&mBtn), "Right media button is laid out when capsule.player is enabled");
        const int mx = (mBtn.left + mBtn.right) / 2, my = (mBtn.top + mBtn.bottom) / 2;
        auto tapMedia = [&] {
            SendMessageW(capMed.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(mx, my));
            SendMessageW(capMed.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(mx, my));
        };
        // Idle (no player session): click opens panel on Media immediately.
        tapMedia(); Drain();
        Expect(mediaOpenPanel == 1 && mediaPP == 0, "Idle right media button opens panel on Media immediately");

        // Playing vs Paused vs Idle keeps EXACT same capsule width (zero jumping!).
        auto mPlay = mIdle; mPlay.mediaHasSession = true; mPlay.mediaPlaying = true;
        capMed.UpdateMetrics(mPlay);
        const int wPlay = capMed.PillRect().right;
        auto mPause = mPlay; mPause.mediaPlaying = false;
        capMed.UpdateMetrics(mPause);
        const int wPause = capMed.PillRect().right;
        Expect(wIdle == wPlay && wPlay == wPause, "Capsule width never jumps between Idle, Playing, and Paused music");

        // 1 click -> Play/Pause after gesture window.
        capMed.UpdateMetrics(mPlay);
        tapMedia();
        Sleep(115); Drain();
        Expect(mediaPP == 1 && mediaNext == 0 && mediaPrev == 0, "1 click on active media button toggles Play/Pause");
        // 2 clicks -> Next track after gesture window.
        tapMedia(); tapMedia();
        Sleep(115); Drain();
        Expect(mediaPP == 1 && mediaNext == 1 && mediaPrev == 0, "2 clicks on active media button skips to Next track");
        // 3 clicks -> Previous track IMMEDIATELY without waiting for timer.
        tapMedia(); tapMedia(); tapMedia();
        Drain();
        Expect(mediaPP == 1 && mediaNext == 1 && mediaPrev == 1, "3 clicks on active media button triggers Previous track immediately");

        // Extreme overflow stress test: 4 devices + 4 sensors + 2 AI + 3 left dock buttons + media button across narrow/wide slots.
        auto mFull = SheetMetrics(4);
        mFull.vramPercent = 72; mFull.gpuTempC = 68;
        mcfg.capsule.cpu = true; mcfg.capsule.ram = true; mcfg.capsule.vram = true; mcfg.capsule.gpuTemp = true;
        mcfg.capsule.batteryCount = 4;
        for (UiTextScale sc : {UiTextScale::Compact, UiTextScale::Normal, UiTextScale::Large}) {
            mcfg.capsule.textScale = sc;
            capMed.ApplySettings(mcfg);
            capMed.UpdateMetrics(mFull);
            for (int slotW : {120, 165, 220, 290, 380}) {
                const auto dens = slotW >= 220 ? CapsuleDensity::Full : slotW >= 160 ? CapsuleDensity::Compact : CapsuleDensity::UltraCompact;
                capMed.ApplyLayout({true, dens, false, {50, 50, 50 + slotW, 94}, slotW}, 96);
                const RECT p = capMed.PillRect();
                RECT wr{}; GetWindowRect(capMed.Hwnd(), &wr);
                Expect(p.left == 0 && p.right > 20 && p.right <= slotW && (wr.right - wr.left) == p.right,
                       "Extreme capsule overflow never clips or exceeds allocated slot width");
                for (const auto& [r, _] : capMed.TargetAreas()) {
                    Expect(r.left >= p.left - 2 && r.right <= p.right + 2 && r.top >= 0 && r.bottom <= 44,
                           "Extreme capsule overflow keeps all hit targets inside pill");
                }
            }
        }
        capMed.Destroy(); Drain();
        capAcr.Destroy(); Drain();

        // Compact mode split-row (AI Quotas + System side-by-side) & quick slot capping + empty capsule tooltip.
        UserConfig compactCfg;
        compactCfg.appearance.animate = false;
        compactCfg.popup.density = 0;
        compactCfg.popup.widthDip = 400;
        compactCfg.popup.sensors = true;
        compactCfg.popup.quickActions = true;
        compactCfg.quickSlots = {
            {QuickActionType::KeepDisplay, L"Экран", L"", L"", "", false, true},
            {QuickActionType::KeepAwake, L"Сон", L"", L"", "", false, false},
            {QuickActionType::None, L"", L"", L"", "", false, false},
            {QuickActionType::WinBluetooth, L"BT", L"", L"", "", false, true},
            {QuickActionType::Screenshot, L"Скрин", L"", L"", "", false, false}
        };
        popup.ApplySettings(compactCfg);
        PublishSheet(popup, true, 3, false);
        popup.ShowAt({1500, 1020, 1760, 1064}, {0, 0, 1920, 1080}, 96, false);
        Drain();
        RECT aiR{}, sysR{}, qsR{};
        Expect(popup.FindTargetRect(L"ai", aiR) && popup.FindTargetRect(L"system", sysR),
               "Compact mode split-row exposes both AI and System interactive targets");
        Expect(std::abs(aiR.top - sysR.top) < 28 && aiR.right <= sysR.left,
               "Compact mode places AI Quotas (left) and System (right) side-by-side on the same row");
        Expect(popup.FindTargetRect(L"quick_slot", qsR) && (qsR.right - qsR.left) <= 72,
               "1-3 active quick slots stay capped to compact tile width instead of over-stretching");

        // All quick slots disabled -> no quick_slot hit target rendered at all.
        for (auto& s : compactCfg.quickSlots) s.enabled = false;
        popup.ApplySettings(compactCfg);
        Drain();
        Expect(!popup.FindTargetRect(L"quick_slot", qsR),
               "Disabling all quick slots removes quick_slot targets cleanly");

        // Bluetooth & Wi-Fi live toggles + unified KeepAwake popover + FocusTimer popover & toast.
        int btClicks = 0, wifiClicks = 0, focusStartMins = 0, focusCustomMins = 35;
        bool kaInCap = true, focusInCap = true;
        KeepAwakeMode kaSelected = KeepAwakeMode::Off;
        int kaMins = -1;
        PopupWindow radioPopup;
        PopupActions rAct;
        rAct.onToggleBluetooth = [&]() { ++btClicks; };
        rAct.onToggleWifi = [&]() { ++wifiClicks; };
        rAct.onSetKeepAwakeTimed = [&](KeepAwakeMode m, int mins) { kaSelected = m; kaMins = mins; };
        rAct.onToggleKeepAwakeInCapsule = [&](bool show) { kaInCap = show; };
        rAct.onStartFocusWork = [&](int mins) { focusStartMins = mins; };
        rAct.onChangeFocusCustomMinutes = [&](int mins) { focusCustomMins = mins; };
        rAct.onToggleFocusInCapsule = [&](bool show) { focusInCap = show; };
        radioPopup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true, std::move(rAct));
        UserConfig rCfg;
        rCfg.appearance.animate = false;
        rCfg.popup.quickActions = true;
        rCfg.quickSlots = {
            {QuickActionType::KeepAwake, L"Не спать", L"", L"", "", false, true},
            {QuickActionType::FocusTimer, L"Фокус", L"", L"", "", false, true},
            {QuickActionType::BluetoothToggle, L"Bluetooth вкл/выкл", L"", L"", "", false, true},
            {QuickActionType::WifiToggle, L"Wi-Fi вкл/выкл", L"", L"", "", false, true},
            {QuickActionType::ScreenRecord, L"Запись экрана", L"", L"", "", false, true}
        };
        radioPopup.ApplySettings(rCfg);
        RadioSnapshot rSnap{true, true, true, true, true, false};
        radioPopup.UpdateState({}, {}, {}, {}, false, {}, false, KeepAwakeMode::Off, {}, {}, 0, rSnap);
        radioPopup.ShowAt({1500, 1020, 1760, 1064}, {0, 0, 1920, 1080}, 96, false);
        Drain();
        RECT kaR{};
        Expect(radioPopup.FindTargetRect(L"keep_awake", kaR), "Unified KeepAwake quick slot exists");
        Click(radioPopup.Hwnd(), (kaR.left + kaR.right) / 2, (kaR.top + kaR.bottom) / 2, 96);
        Drain();
        Expect(radioPopup.HasOpenOverlay() && radioPopup.ActivePopoverKind() == PopoverKind::KeepAwakeMenu,
               "Clicking unified KeepAwake opens KeepAwakeMenu popover");
        // Inside updated KeepAwake popover: toggle "Не гасить экран" (y ~ 189) + "Показывать в капсуле" (y ~ 221),
        // then click "30 мин" preset pill at top-left (x ~ 60, y ~ 55).
        const HWND popH = radioPopup.PopoverHwnd();
        Click(popH, 80, 189, 96);
        Click(popH, 80, 221, 96);
        Drain();
        Expect(radioPopup.HasOpenOverlay() && !kaInCap, "Toggling KeepAwake options keeps popover open and updates capsule toggle");
        Click(popH, 60, 55, 96);
        Drain();
        Expect(kaSelected == KeepAwakeMode::DisplayAndSystem && kaMins == 30,
               "KeepAwake popover combines 'Не гасить экран' toggle with chosen duration");

        // Click Focus quick slot -> opens FocusMenu; click '+' stepper (35->40), then click '25м' preset.
        RECT focR{};
        Expect(radioPopup.FindTargetRect(L"focus", focR), "FocusTimer quick slot exists");
        Click(radioPopup.Hwnd(), (focR.left + focR.right) / 2, (focR.top + focR.bottom) / 2, 96);
        Drain();
        Expect(radioPopup.HasOpenOverlay() && radioPopup.ActivePopoverKind() == PopoverKind::FocusMenu,
               "Clicking FocusTimer opens FocusMenu popover");
        Click(popH, 160, 91, 96); // '+' stepper button in FocusMenu
        Click(popH, 80, 152, 96); // 'Показывать в капсуле' toggle
        Drain();
        Expect(focusCustomMins == 40 && !focusInCap, "FocusMenu stepper and capsule toggle update cleanly");
        Click(popH, 96, 55, 96); // '25м' preset pill
        Drain();
        Expect(focusStartMins == 25, "FocusMenu preset starts work session");

        // Click BluetoothToggle and WifiToggle tiles.
        const int slotW = focR.right - focR.left;
        Click(radioPopup.Hwnd(), focR.right + 6 + slotW / 2, (focR.top + focR.bottom) / 2, 96);
        Click(radioPopup.Hwnd(), focR.right + 6 + slotW + 6 + slotW / 2, (focR.top + focR.bottom) / 2, 96);
        Drain();
        Expect(btClicks == 1 && wifiClicks == 1, "BluetoothToggle and WifiToggle quick slots fire live toggle callbacks");
        radioPopup.Destroy();
        Drain();

        // FocusToastWindow & unified ToastWindow lifetime: 0 GDI/USER leaks after show + destroy.
        {
            const DWORD toastGdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
            const DWORD toastUser0 = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
            FocusToastWindow toast;
            Expect(toast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, rCfg.appearance,
                              CapsuleIconPack::Phosphor, true, false, RGB(148, 163, 184),
                              FocusPhase::Work, 25, 25, {1500, 1020, 1760, 1064}, {0, 0, 1920, 1080}, 96, {}, 0),
                   "FocusToastWindow creates and renders cleanly");
            Drain();
            toast.Destroy();
            Drain();

            ToastWindow updToast;
            Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::CleanSolid, rCfg.appearance,
                                 CapsuleIconPack::Lucide, false, false, RGB(64, 134, 245),
                                 BuildUpdateToastContent(L"v1.2.0", {}, {}, 0),
                                 {1500, 1020, 1760, 1064}, {0, 0, 1920, 1080}, 96),
                   "ToastWindow update card renders cleanly in CleanSolid");
            Drain();
            {
                RECT wr{}, cr{};
                Expect(GetWindowRect(updToast.Hwnd(), &wr) && GetClientRect(updToast.Hwnd(), &cr) &&
                       (cr.right - cr.left) == (wr.right - wr.left) &&
                       (cr.bottom - cr.top) == (wr.bottom - wr.top) &&
                       (cr.bottom - cr.top) >= 100,
                       "ToastWindow client area matches full window height so action buttons are never clipped");
            }
            updToast.Destroy();
            Drain();

            Expect(updToast.Show(GetModuleHandleW(nullptr), ThemeStyle::LiquidGlassLite, rCfg.appearance,
                                 CapsuleIconPack::Lucide, true, false, RGB(64, 134, 245),
                                 BuildCrashToastContent({}, {}, 0),
                                 {1500, 1020, 1760, 1064}, {0, 0, 1920, 1080}, 96),
                   "ToastWindow crash notice card renders cleanly");
            Drain();
            updToast.Destroy();
            Drain();
            const DWORD toastGdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
            const DWORD toastUser1 = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
            Expect(toastGdi1 <= toastGdi0 && toastUser1 <= toastUser0,
                   "FocusToastWindow and ToastWindow leave 0 leaked GDI/USER handles after Destroy");
        }

        // SettingsWindow + PopupWindow Z-order & side-by-side non-overlapping placement (v1.3 Block G).
        {
            PopupWindow zPopup;
            Expect(zPopup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly,
                                 ThemeStyle::LiquidGlassLite, true, {}),
                   "Z-order test PopupWindow creates");
            UserConfig zCfg;
            zCfg.appearance.animate = false;
            zCfg.popup.widthDip = 380;
            zPopup.ApplySettings(zCfg);
            zPopup.UpdateState({}, {}, {}, {}, false, {}, false, KeepAwakeMode::Off);
            zPopup.ShowAt({1500, 1036, 1760, 1076}, {0, 0, 1920, 1080}, 96, false);
            Drain();

            const bool topmostBefore = (GetWindowLongPtrW(zPopup.Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            Expect(topmostBefore, "PopupWindow is TOPMOST while SettingsWindow is closed");

            RECT pr{};
            GetWindowRect(zPopup.Hwnd(), &pr);
            SettingsWindowHooks sHooks;
            sHooks.popupRectPx = {pr.left, pr.top, pr.right, pr.bottom};
            sHooks.onCreated = [&](HWND sw) { zPopup.SetSettingsHwnd(sw); };
            sHooks.onZOrderSync = [&]() { zPopup.SyncZOrderForSettings(); };
            bool closedFired = false;
            sHooks.onClosed = [&]() {
                closedFired = true;
                zPopup.SetSettingsHwnd(nullptr);
            };

            SettingsWindow zSettings;
            BatterySnapshot emptyBat;
            Expect(zSettings.Show(GetModuleHandleW(nullptr), zPopup.Hwnd(), zCfg, emptyBat,
                                  [](const UserConfig&) { return true; }, false, {}, nullptr, {}, {}, false,
                                  {}, {}, {}, {}, std::move(sHooks)),
                   "SettingsWindow opens beside PopupWindow");
            Drain();

            const bool topmostWhileOpen = (GetWindowLongPtrW(zPopup.Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            const bool settingsTopmost = (GetWindowLongPtrW(zSettings.Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            Expect(!topmostWhileOpen, "PopupWindow temporarily drops TOPMOST while SettingsWindow is open");
            Expect(!settingsTopmost, "SettingsWindow remains a normal non-TOPMOST Windows window");

            // Walk Z-order downward from SettingsWindow to confirm PopupWindow sits below it.
            bool popupBelowSettings = false;
            for (HWND cur = GetWindow(zSettings.Hwnd(), GW_HWNDNEXT); cur; cur = GetWindow(cur, GW_HWNDNEXT)) {
                if (cur == zPopup.Hwnd()) {
                    popupBelowSettings = true;
                    break;
                }
            }
            Expect(popupBelowSettings, "PopupWindow stays strictly below SettingsWindow in Z-order");

            RECT sr{};
            GetWindowRect(zSettings.Hwnd(), &sr);
            const bool noOverlap = (sr.right <= pr.left) || (sr.left >= pr.right);
            Expect(noOverlap, "SettingsWindow opens cleanly beside PopupWindow without overlap");

            zSettings.Close();
            Drain();
            const bool topmostAfter = (GetWindowLongPtrW(zPopup.Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            Expect(closedFired && topmostAfter,
                   "Closing SettingsWindow fires onClosed and restores TOPMOST on PopupWindow");

            zPopup.Destroy();
            Drain();
        }

        // Capsule empty space must not show generic "Открыть панель Tamado" tooltip.
        CapsuleWindow capTip;
        capTip.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, [](const PanelTarget&){}, []{});
        UserConfig tipCfg;
        tipCfg.appearance.animate = false;
        tipCfg.capsule.micToggleButton = false;
        tipCfg.capsule.cameraMode = CapsuleCameraMode::Hidden;
        tipCfg.capsule.quickActions = {CapsuleActionSlot{}, CapsuleActionSlot{}};
        tipCfg.capsule.cpu = false; tipCfg.capsule.ram = false; tipCfg.capsule.vram = false; tipCfg.capsule.gpuTemp = false;
        tipCfg.capsule.batteryCount = 0; tipCfg.capsule.player = false;
        capTip.ApplySettings(tipCfg);
        capTip.UpdateMetrics(CapsuleMetrics{});
        capTip.ApplyLayout({true, CapsuleDensity::Full, false, {100, 100, 260, 144}, 160}, 96);
        SendMessageW(capTip.Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(4, 22));
        Drain();
        Expect(capTip.Tooltip().Text().empty() && !capTip.Tooltip().IsVisible(),
               "Hovering empty capsule space shows no generic fallback tooltip");
        capTip.Destroy(); Drain();
    }

    popup.Hide();
    popup.Destroy();
    Drain();
}

// Audit C11: CPU / RAM / VRAM switch at once, so an idle PC does not redraw the capsule all day.
void TestCapsuleNumberAnimationBudget() {
    if (!SystemAllowsAnimations()) return;  // Windows animations are off (or RDP): nothing fades at all
    CapsuleWindow capsule;
    Expect(capsule.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                          [](const PanelTarget&) {}, [] {}), "Capsule for the animation budget test");
    UserConfig cfg;
    cfg.appearance.animate = true;
    cfg.appearance.animateNumbers = true;
    cfg.appearance.musicEqualizer = false;
    cfg.capsule.vram = true;
    capsule.ApplySettings(cfg);
    auto metrics = FixtureMetrics();
    capsule.UpdateMetrics(metrics);
    capsule.ApplyLayout({true, CapsuleDensity::Full, false, {1400, 1034, 1680, 1078}, 280}, 96);
    for (int i = 0; i < 40 && capsule.IsFadeRunning(); ++i) { Drain(); Sleep(20); }
    Expect(!capsule.IsFadeRunning(), "Capsule settles after its first frame");
    metrics.cpuPercent = metrics.cpuPercent == 11 ? 12 : 11;
    metrics.ramPercent = metrics.ramPercent == 21 ? 22 : 21;
    metrics.vramPercent = metrics.vramPercent == 31 ? 32 : 31;
    capsule.UpdateMetrics(metrics);
    Expect(!capsule.IsFadeRunning(), "CPU / RAM / VRAM change without an animation");
    Expect(!metrics.batteries.empty(), "Fixture has a battery");
    if (!metrics.batteries.empty()) {
        metrics.batteries[0].percent = metrics.batteries[0].percent == 41 ? 42 : 41;
        capsule.UpdateMetrics(metrics);
        Expect(capsule.IsFadeRunning(), "Battery numbers keep their crossfade");
    }
    capsule.Destroy();
    Drain();
}

void TestMultiMonitorCapsulesLifetime() {
    const auto instance = GetModuleHandleW(nullptr);
    const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userBefore = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    {
        CapsuleWindow capPrimary;
        CapsuleWindow capSecondary;
        PopupWindow popup;
        int primaryClicks = 0;
        int secondaryClicks = 0;
        Expect(capPrimary.Create(instance, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                                 [&](const PanelTarget&) { ++primaryClicks; }, [] {}),
               "Primary capsule creates cleanly");
        Expect(capSecondary.Create(instance, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite,
                                   [&](const PanelTarget&) { ++secondaryClicks; }, [] {}),
               "Secondary capsule creates cleanly alongside primary");
        Expect(popup.Create(instance, RendererMode::GdiOnly, ThemeStyle::LiquidGlassLite, true, {}),
               "Popup creates cleanly for multi-monitor test");

        UserConfig cfg;
        cfg.appearance.animate = false;
        cfg.capsule.monitorsMode = CapsuleMonitorsMode::AllMonitors;
        capPrimary.ApplySettings(cfg);
        capSecondary.ApplySettings(cfg);
        popup.ApplySettings(cfg);
        popup.SetCapsuleHwnds({capPrimary.Hwnd(), capSecondary.Hwnd()});

        const auto metrics = FixtureMetrics();
        capPrimary.UpdateMetrics(metrics);
        capSecondary.UpdateMetrics(metrics);

        capPrimary.ApplyLayout({true, CapsuleDensity::Full, false, {1400, 1034, 1680, 1078}, 280}, 96);
        capSecondary.ApplyLayout({true, CapsuleDensity::Full, false, {1920 + 1400, 1380, 1920 + 1750, 1435}, 280}, 120);
        Expect(capPrimary.IsVisible() && capSecondary.IsVisible(),
               "Both primary and secondary capsules render concurrently at different DPIs");

        // Opening popup over secondary capsule positions it on the secondary monitor bounds.
        const RectI secMon{1920, 0, 4480, 1440};
        popup.ShowAt(capSecondary.CurrentRect(), secMon, 120, false);
        RECT popRc{};
        GetWindowRect(popup.Hwnd(), &popRc);
        Expect(popup.IsVisible() && popRc.left >= secMon.left && popRc.right <= secMon.right,
               "Popup opens cleanly on the secondary monitor above its capsule");

        popup.Hide();
        popup.Destroy();
        capSecondary.Destroy();
        capPrimary.Destroy();
        Drain();
    }
    const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD userAfter = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Expect(gdiAfter <= gdiBefore + 4 && userAfter <= userBefore + 4,
           "Multi-monitor capsules create and destroy with zero GDI/USER handle leaks");
}

}
int wmain(int argc,wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    {
        PrivateUiFonts fonts;
        TestEmbeddedFonts();
        TestVectorIconsAndExeExtraction();
        TestCapsuleTargets();
        TestLayoutNoOverlapOrClipping();
        TestPopupInteractions();
        TestSettingsLifetime();
        TestPass4Features();
        TestStage8Pass2UiMechanics();
        TestMultiMonitorCapsulesLifetime();
        TestCapsuleNumberAnimationBudget();
        if(argc==3&&std::wstring(argv[1])==L"--capture") CaptureMatrix(argv[2]);
        if(argc>=3&&std::wstring(argv[1])==L"--sheet") {
            std::string lang = "ru";
            if (argc>=5 && std::wstring(argv[3])==L"--lang") {
                lang = (std::wstring(argv[4]) == L"en") ? "en" : "ru";
            }
            RenderSheet(argv[2], lang);
        }
    }
    CoUninitialize();
    if(failures) return 1;
    std::cout<<"All Stage6UiTests passed.\n";return 0;
}
