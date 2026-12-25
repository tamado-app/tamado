#include "ui/VectorIcons.h"

#include "app/I18n.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <shellapi.h>
#include <wincodec.h>

namespace tamado::icons {

namespace {

constexpr IconId kUserIcons[] = {
    IconId::AppTerminal,
    IconId::AppCode,
    IconId::AppBrowser,
    IconId::AppChat,
    IconId::AppMail,
    IconId::AppNotes,
    IconId::Music,
    IconId::AppVideo,
    IconId::AppPhoto,
    IconId::Gamepad,
    IconId::AppFolder,
    IconId::AppStar,
    IconId::PowerMax,
    IconId::AppRocket,
    IconId::AppShield,
    IconId::AppWrench,
    IconId::AppDictation,
    IconId::AppSparkle
};

class SvgPathReader {
public:
    explicit SvgPathReader(const char* s) : p_(s ? s : "") {}

    void SkipSep() {
        while (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n' || *p_ == ',') ++p_;
    }

    bool AtEnd() {
        SkipSep();
        return *p_ == '\0';
    }

    bool PeekPipe() {
        SkipSep();
        return *p_ == '|';
    }

    void ConsumePipe() {
        SkipSep();
        if (*p_ == '|') ++p_;
    }

    bool PeekCommand(char& cmd) {
        SkipSep();
        if (std::isalpha(static_cast<unsigned char>(*p_))) {
            cmd = *p_;
            return true;
        }
        return false;
    }

    char ReadCommand() {
        SkipSep();
        if (std::isalpha(static_cast<unsigned char>(*p_))) {
            return *p_++;
        }
        return '\0';
    }

    bool ReadNumber(float& out) {
        SkipSep();
        if (*p_ == '\0') return false;
        char* end = nullptr;
        const float val = std::strtof(p_, &end);
        if (end == p_ || !std::isfinite(val)) return false;
        p_ = end;
        out = val;
        return true;
    }

    bool ReadFlag(int& out) {
        SkipSep();
        if (*p_ == '0' || *p_ == '1') {
            out = (*p_++ == '1') ? 1 : 0;
            return true;
        }
        return false;
    }

private:
    const char* p_;
};

// Correct SVG arc radii when chord distance exceeds 2*r (SVG 1.1 Appendix F.6.6).
void NormalizeArcRadii(float x1, float y1, float x2, float y2, float angleDeg, float& rx, float& ry) {
    rx = std::fabs(rx);
    ry = std::fabs(ry);
    if (rx < 1e-4f || ry < 1e-4f) return;
    const float rad = angleDeg * 3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad);
    const float s = std::sin(rad);
    const float dx2 = (x1 - x2) * 0.5f;
    const float dy2 = (y1 - y2) * 0.5f;
    const float x1p = c * dx2 + s * dy2;
    const float y1p = -s * dx2 + c * dy2;
    const float lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1.0f) {
        const float scale = std::sqrt(lambda);
        rx *= scale;
        ry *= scale;
    }
}

std::wstring CleanExecutablePath(const std::wstring& raw) {
    if (raw.empty()) return {};
    std::wstring s = raw;
    // Trim leading whitespace
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    s.erase(0, start);
    if (s.empty()) return {};

    // Extract quoted executable path if present
    if (s.front() == L'"') {
        const size_t endQ = s.find(L'"', 1);
        if (endQ != std::wstring::npos) {
            s = s.substr(1, endQ - 1);
        }
    } else {
        // Trim trailing whitespace
        while (!s.empty() && iswspace(s.back())) s.pop_back();
        // If path doesn't exist as-is and has spaces, try trimming arguments after .exe
        if (GetFileAttributesW(s.c_str()) == INVALID_FILE_ATTRIBUTES) {
            const size_t exePos = s.find(L".exe");
            const size_t exePosU = s.find(L".EXE");
            const size_t pos = std::min(exePos, exePosU);
            if (pos != std::wstring::npos) {
                s = s.substr(0, pos + 4);
            }
        }
    }

    // Expand environment variables like %SystemRoot%\system32\notepad.exe
    wchar_t expanded[MAX_PATH * 2]{};
    const DWORD n = ExpandEnvironmentStringsW(s.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
    if (n > 0 && n < std::size(expanded)) {
        s.assign(expanded);
    }

    // Resolve bare executable names (e.g. "notepad.exe") via PATH
    if (GetFileAttributesW(s.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wchar_t found[MAX_PATH * 2]{};
        if (SearchPathW(nullptr, s.c_str(), L".exe", static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
            s.assign(found);
        }
    }
    return s;
}

} // namespace

const IconSpec& GetIconSpec(IconId id) {
    const size_t idx = static_cast<size_t>(id);
    if (idx < kIconTable.size()) {
        return kIconTable[idx];
    }
    return kIconTable[static_cast<size_t>(IconId::PowerMax)];
}

std::wstring GetIconLabel(IconId id) {
    const auto& spec = GetIconSpec(id);
    return Tr(std::string("icon.") + spec.key);
}

IconId IconIdFromKey(const std::string& key, IconId fallback) {
    if (key.empty()) return fallback;
    for (size_t i = 0; i < kIconTable.size(); ++i) {
        if (std::strcmp(kIconTable[i].key, key.c_str()) == 0) {
            return static_cast<IconId>(i);
        }
    }
    return fallback;
}

std::span<const IconId> UserSelectableIcons() {
    return std::span<const IconId>(kUserIcons, std::size(kUserIcons));
}

IconId IconForDeviceCategory(DeviceCategory category) {
    switch (category) {
    case DeviceCategory::Mouse:      return IconId::Mouse;
    case DeviceCategory::Keyboard:   return IconId::Keyboard;
    case DeviceCategory::Headset:    return IconId::Headphones;
    case DeviceCategory::Controller: return IconId::Gamepad;
    case DeviceCategory::Other:
    default:                         return IconId::Bluetooth;
    }
}

IconId IconForBatterySource(BatterySource source) {
    switch (source) {
    case BatterySource::BluetoothLe:
    case BatterySource::BluetoothClassic:
    case BatterySource::AppleBle:
    case BatterySource::LogitechBle:
    case BatterySource::TwsRfcomm:
        return IconId::Bluetooth;
    case BatterySource::LogitechHidpp:
    case BatterySource::Receiver24:
        return IconId::Wireless24;
    case BatterySource::HidStandard:
        return IconId::Usb;
    case BatterySource::Gamepad:
        return IconId::Gamepad;
    case BatterySource::Unknown:
    default:
        return IconId::Wireless24;
    }
}

IconId IconForSystemMetric(const wchar_t* metricId) {
    if (!metricId) return IconId::Activity;
    if (wcscmp(metricId, L"cpu") == 0)     return IconId::Cpu;
    if (wcscmp(metricId, L"cputemp") == 0) return IconId::Thermometer;
    if (wcscmp(metricId, L"ram") == 0)     return IconId::Ram;
    if (wcscmp(metricId, L"vram") == 0) return IconId::Gpu;
    if (wcscmp(metricId, L"gpu") == 0)  return IconId::Thermometer;
    if (wcscmp(metricId, L"disk") == 0) return IconId::HardDrive;
    if (wcscmp(metricId, L"net") == 0)  return IconId::Network;
    return IconId::Activity;
}

ID2D1PathGeometry* BuildSvgPathGeometry(ID2D1Factory* factory, const char* svgPath, bool filled) {
    if (!factory || !svgPath || !*svgPath) return nullptr;

    ID2D1PathGeometry* geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return nullptr;

    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(geo->Open(&sink)) || !sink) {
        geo->Release();
        return nullptr;
    }

    if (filled) {
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    }

    SvgPathReader r(svgPath);
    bool figureOpen = false;
    bool hasAnyFigure = false;
    float curX = 0.0f, curY = 0.0f;
    float startX = 0.0f, startY = 0.0f;
    float lastCtrlX = 0.0f, lastCtrlY = 0.0f;
    char lastCmd = '\0';
    char cmd = '\0';

    auto beginFig = [&](float x, float y) {
        if (figureOpen) {
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        }
        sink->BeginFigure(
            D2D1::Point2F(x, y),
            filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        figureOpen = true;
        hasAnyFigure = true;
        curX = startX = x;
        curY = startY = y;
    };

    while (!r.AtEnd()) {
        if (r.PeekPipe()) {
            r.ConsumePipe();
            if (figureOpen) {
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                figureOpen = false;
            }
            curX = curY = startX = startY = lastCtrlX = lastCtrlY = 0.0f;
            lastCmd = cmd = '\0';
            continue;
        }
        char peek = '\0';
        if (r.PeekCommand(peek)) {
            cmd = r.ReadCommand();
        } else {
            if (cmd == '\0') break;
            if (cmd == 'M') cmd = 'L';
            else if (cmd == 'm') cmd = 'l';
        }

        const bool rel = (cmd >= 'a' && cmd <= 'z');
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

        if (upper == 'M') {
            float x = 0.0f, y = 0.0f;
            if (!r.ReadNumber(x) || !r.ReadNumber(y)) break;
            if (rel) { x += curX; y += curY; }
            beginFig(x, y);
            lastCtrlX = curX;
            lastCtrlY = curY;
            lastCmd = upper;
        } else if (upper == 'L') {
            float x = 0.0f, y = 0.0f;
            if (!r.ReadNumber(x) || !r.ReadNumber(y)) break;
            if (rel) { x += curX; y += curY; }
            if (!figureOpen) beginFig(curX, curY);
            sink->AddLine(D2D1::Point2F(x, y));
            curX = x; curY = y;
            lastCtrlX = curX; lastCtrlY = curY;
            lastCmd = upper;
        } else if (upper == 'H') {
            float x = 0.0f;
            if (!r.ReadNumber(x)) break;
            if (rel) x += curX;
            if (!figureOpen) beginFig(curX, curY);
            sink->AddLine(D2D1::Point2F(x, curY));
            curX = x;
            lastCtrlX = curX; lastCtrlY = curY;
            lastCmd = upper;
        } else if (upper == 'V') {
            float y = 0.0f;
            if (!r.ReadNumber(y)) break;
            if (rel) y += curY;
            if (!figureOpen) beginFig(curX, curY);
            sink->AddLine(D2D1::Point2F(curX, y));
            curY = y;
            lastCtrlX = curX; lastCtrlY = curY;
            lastCmd = upper;
        } else if (upper == 'C') {
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
            if (!r.ReadNumber(x1) || !r.ReadNumber(y1) ||
                !r.ReadNumber(x2) || !r.ReadNumber(y2) ||
                !r.ReadNumber(x)  || !r.ReadNumber(y)) break;
            if (rel) {
                x1 += curX; y1 += curY;
                x2 += curX; y2 += curY;
                x  += curX; y  += curY;
            }
            if (!figureOpen) beginFig(curX, curY);
            sink->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x2, y2),
                D2D1::Point2F(x, y)));
            lastCtrlX = x2; lastCtrlY = y2;
            curX = x; curY = y;
            lastCmd = upper;
        } else if (upper == 'S') {
            float x2 = 0, y2 = 0, x = 0, y = 0;
            if (!r.ReadNumber(x2) || !r.ReadNumber(y2) ||
                !r.ReadNumber(x)  || !r.ReadNumber(y)) break;
            float x1 = curX, y1 = curY;
            if (lastCmd == 'C' || lastCmd == 'S') {
                x1 = 2.0f * curX - lastCtrlX;
                y1 = 2.0f * curY - lastCtrlY;
            }
            if (rel) {
                x2 += curX; y2 += curY;
                x  += curX; y  += curY;
            }
            if (!figureOpen) beginFig(curX, curY);
            sink->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x2, y2),
                D2D1::Point2F(x, y)));
            lastCtrlX = x2; lastCtrlY = y2;
            curX = x; curY = y;
            lastCmd = upper;
        } else if (upper == 'Q') {
            float x1 = 0, y1 = 0, x = 0, y = 0;
            if (!r.ReadNumber(x1) || !r.ReadNumber(y1) ||
                !r.ReadNumber(x)  || !r.ReadNumber(y)) break;
            if (rel) {
                x1 += curX; y1 += curY;
                x  += curX; y  += curY;
            }
            if (!figureOpen) beginFig(curX, curY);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x, y)));
            lastCtrlX = x1; lastCtrlY = y1;
            curX = x; curY = y;
            lastCmd = upper;
        } else if (upper == 'T') {
            float x = 0, y = 0;
            if (!r.ReadNumber(x) || !r.ReadNumber(y)) break;
            float x1 = curX, y1 = curY;
            if (lastCmd == 'Q' || lastCmd == 'T') {
                x1 = 2.0f * curX - lastCtrlX;
                y1 = 2.0f * curY - lastCtrlY;
            }
            if (rel) { x += curX; y += curY; }
            if (!figureOpen) beginFig(curX, curY);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x, y)));
            lastCtrlX = x1; lastCtrlY = y1;
            curX = x; curY = y;
            lastCmd = upper;
        } else if (upper == 'A') {
            float rx = 0, ry = 0, angle = 0, x = 0, y = 0;
            int largeArc = 0, sweep = 0;
            if (!r.ReadNumber(rx) || !r.ReadNumber(ry) || !r.ReadNumber(angle) ||
                !r.ReadFlag(largeArc) || !r.ReadFlag(sweep) ||
                !r.ReadNumber(x) || !r.ReadNumber(y)) break;
            if (rel) { x += curX; y += curY; }
            if (!figureOpen) beginFig(curX, curY);
            if (std::fabs(x - curX) > 1e-4f || std::fabs(y - curY) > 1e-4f) {
                NormalizeArcRadii(curX, curY, x, y, angle, rx, ry);
                if (rx < 1e-4f || ry < 1e-4f) {
                    sink->AddLine(D2D1::Point2F(x, y));
                } else {
                    sink->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(x, y),
                        D2D1::SizeF(rx, ry),
                        angle,
                        sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                        largeArc ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                }
            }
            curX = x; curY = y;
            lastCtrlX = curX; lastCtrlY = curY;
            lastCmd = upper;
        } else if (upper == 'Z') {
            if (figureOpen) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                figureOpen = false;
            }
            curX = startX;
            curY = startY;
            lastCtrlX = curX; lastCtrlY = curY;
            lastCmd = upper;
            cmd = '\0';
        } else {
            break;
        }
    }

    if (figureOpen) {
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }

    const HRESULT closeHr = sink->Close();
    sink->Release();
    if (FAILED(closeHr) || !hasAnyFigure) {
        geo->Release();
        return nullptr;
    }
    return geo;
}

void VectorIconCache::Release() {
    for (auto& [k, geo] : geometries_) {
        if (geo) geo->Release();
    }
    geometries_.clear();
    if (roundStroke_) {
        roundStroke_->Release();
        roundStroke_ = nullptr;
    }
    boundFactory_ = nullptr;
}

ID2D1StrokeStyle* VectorIconCache::EnsureRoundStroke(ID2D1Factory* factory) {
    if (boundFactory_ != factory) {
        Release();
        boundFactory_ = factory;
    }
    if (!roundStroke_ && factory) {
        const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(props, nullptr, 0, &roundStroke_);
    }
    return roundStroke_;
}

ID2D1PathGeometry* VectorIconCache::GetOrBuild(ID2D1Factory* factory, IconId id, int variant) {
    if (!factory) return nullptr;
    if (boundFactory_ != factory) {
        Release();
        boundFactory_ = factory;
    }
    const uint32_t cacheKey = (static_cast<uint32_t>(id) << 2) | static_cast<uint32_t>(variant & 3);
    if (auto it = geometries_.find(cacheKey); it != geometries_.end()) {
        return it->second;
    }
    const IconSpec& spec = GetIconSpec(id);
    const char* pathStr = (variant == 0) ? spec.phosphorRegular
                        : (variant == 1) ? spec.phosphorFill
                                         : spec.lucideStroke;
    const bool filled = (variant != 2);
    ID2D1PathGeometry* geo = BuildSvgPathGeometry(factory, pathStr, filled);
    geometries_.emplace(cacheKey, geo);
    return geo;
}

bool VectorIconCache::Draw(
    ID2D1Factory* factory,
    ID2D1RenderTarget* target,
    IconId id,
    CapsuleIconPack pack,
    float cx,
    float cy,
    float sizePx,
    D2D1_COLOR_F color,
    bool preferFilled) {
    if (pack == CapsuleIconPack::Fluent) return false;
    if (!factory || !target || sizePx <= 1.0f || color.a <= 0.001f) return true;

    const bool isLucide = (pack == CapsuleIconPack::Lucide);
    const int variant = isLucide ? 2 : (preferFilled ? 1 : 0);
    ID2D1PathGeometry* geo = GetOrBuild(factory, id, variant);
    if (!geo) return false;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(target->CreateSolidColorBrush(color, &br)) || !br) return true;

    const float viewBox = isLucide ? 24.0f : 256.0f;
    const float scale = sizePx / viewBox;
    const float ox = cx - sizePx * 0.5f;
    const float oy = cy - sizePx * 0.5f;

    D2D1_MATRIX_3X2_F prevTransform{};
    target->GetTransform(&prevTransform);
    target->SetTransform(
        D2D1::Matrix3x2F::Scale(scale, scale) *
        D2D1::Matrix3x2F::Translation(ox, oy) *
        prevTransform);

    if (isLucide) {
        // Lucide native stroke is 2.0 in 24x24 space; keep crisp at small capsule sizes (slightly firmer <= 14px).
        const float strokeInViewBox = (sizePx <= 14.5f) ? 2.15f : 1.95f;
        target->DrawGeometry(geo, br, strokeInViewBox, EnsureRoundStroke(factory));
    } else {
        target->FillGeometry(geo, br);
    }

    target->SetTransform(prevTransform);
    br->Release();
    return true;
}

const DecodedExeIcon* ExtractExeIconPbgra(const std::wstring& commandOrPath, int targetPx) {
    const std::wstring resolved = CleanExecutablePath(commandOrPath);
    if (resolved.empty()) return nullptr;
    const int px = std::clamp(targetPx, 12, 64);

    static std::map<std::wstring, DecodedExeIcon> cache;
    const std::wstring cacheKey = resolved + L"#" + std::to_wstring(px);
    if (auto it = cache.find(cacheKey); it != cache.end()) {
        return it->second.pbgra.empty() ? nullptr : &it->second;
    }
    if (cache.size() >= 64) {
        cache.clear();
    }

    DecodedExeIcon entry;
    HICON hIcon = nullptr;
    UINT iconId = 0;
    if (PrivateExtractIconsW(resolved.c_str(), 0, px, px, &hIcon, &iconId, 1, 0) == 0 || !hIcon) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(resolved.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            hIcon = sfi.hIcon;
        }
    }

    if (hIcon) {
        IWICImagingFactory* wic = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
            IWICBitmap* wicBmp = nullptr;
            if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon, &wicBmp)) && wicBmp) {
                IWICBitmapSource* source = wicBmp;
                IWICBitmapScaler* scaler = nullptr;
                UINT srcW = 0, srcH = 0;
                if (SUCCEEDED(wicBmp->GetSize(&srcW, &srcH)) &&
                    (static_cast<int>(srcW) != px || static_cast<int>(srcH) != px)) {
                    if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
                        SUCCEEDED(scaler->Initialize(wicBmp, static_cast<UINT>(px), static_cast<UINT>(px),
                                                     WICBitmapInterpolationModeFant))) {
                        source = scaler;
                    }
                }
                IWICFormatConverter* conv = nullptr;
                if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(
                            source, GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        UINT outW = 0, outH = 0;
                        if (SUCCEEDED(conv->GetSize(&outW, &outH)) && outW > 0 && outH > 0) {
                            entry.width = static_cast<int>(outW);
                            entry.height = static_cast<int>(outH);
                            entry.pbgra.resize(static_cast<size_t>(outW) * outH * 4);
                            if (FAILED(conv->CopyPixels(nullptr, outW * 4,
                                    static_cast<UINT>(entry.pbgra.size()), entry.pbgra.data()))) {
                                entry.pbgra.clear();
                            }
                        }
                    }
                    conv->Release();
                }
                if (scaler) scaler->Release();
                wicBmp->Release();
            }
            wic->Release();
        }
        DestroyIcon(hIcon);
    }

    auto [it, _] = cache.emplace(cacheKey, std::move(entry));
    return it->second.pbgra.empty() ? nullptr : &it->second;
}

} // namespace tamado::icons
