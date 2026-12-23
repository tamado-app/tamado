#pragma once

#include <cstdint>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include "app/AppConfig.h"
#include "ui/UiFonts.h"
#include "ui/VectorIcons.h"

namespace tamado {

inline D2D1_COLOR_F D2DColor(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>(r) / 255.0f,
        static_cast<float>(g) / 255.0f,
        static_cast<float>(b) / 255.0f,
        a);
}

inline D2D1_COLOR_F D2DFromColorRef(COLORREF c, float a = 1.0f) {
    return D2DColor(GetRValue(c), GetGValue(c), GetBValue(c), a);
}

class SoftD2DCanvas {
public:
    SoftD2DCanvas() = default;
    ~SoftD2DCanvas();

    SoftD2DCanvas(const SoftD2DCanvas&) = delete;
    SoftD2DCanvas& operator=(const SoftD2DCanvas&) = delete;

    bool BeginDraw(int width, int height);
    bool ResumeDraw();
    bool EndDraw();
    void BlurRect(int x, int y, int w, int h, int radius);
    void FadeFrom(D2D1_COLOR_F background, float opacity);
    void FillVerticalGradient(float x, float y, float w, float h, D2D1_COLOR_F topColor, D2D1_COLOR_F bottomColor);
    void Release();
    void UseCapsuleFonts() { capsuleFontsOnly_ = true; }
    void UseGeometryOnly() { geometryOnly_ = true; }
    void SetFontFamily(UiFontFamily family) { fontFamily_ = family; }
    UiFontFamily FontFamily() const { return fontFamily_; }
    const wchar_t* CurrentFontFace() const { return UiFontFaceName(fontFamily_); }

    void Clear(D2D1_COLOR_F color = D2D1::ColorF(0, 0, 0, 0));
    void PushClip(float x, float y, float w, float h);
    void PopClip();
    void FillGlassShell(float x, float y, float w, float h, float radius, bool dark, float tint,
                        ThemeStyle style = ThemeStyle::LiquidGlassLite);

    void FillRoundedRect(
        float x,
        float y,
        float w,
        float h,
        float radius,
        D2D1_COLOR_F fill,
        D2D1_COLOR_F border = D2D1::ColorF(0, 0, 0, 0),
        float borderWidth = 1.0f);

    void FillGlassPanel(
        float x,
        float y,
        float w,
        float h,
        float radius,
        D2D1_COLOR_F topFill,
        D2D1_COLOR_F bottomFill,
        D2D1_COLOR_F topEdgeHighlight,
        D2D1_COLOR_F border);

    // Captures a screen rectangle into 32bpp BGRA (returns false on protected/blank black content).
    static bool CaptureScreenRegionBgra(
        const RECT& screenRect,
        std::vector<uint8_t>& outBgra,
        int& outW,
        int& outH);

    // Clean neutral frosted blur (~1.2 ms) for Quiet Glass and PopoverWindow (no lens warp, no Microsoft grey film).
    static bool BuildQuietGlassBackdrop(
        const uint8_t* srcBgra,
        int w,
        int h,
        int blurRadiusPx,
        std::vector<uint8_t>& outPbgra,
        bool dark = true);

    // Fast Liquid Glass lens processor (~2 ms): 2x downsampled 3-pass Gaussian blur + vibrancy boost
    // + rounded-edge optical lens refraction & subtle Fresnel caustic. Outputs 32bpp PBGRA.
    static bool BuildLiquidGlassBackdrop(
        const uint8_t* srcBgra,
        int w,
        int h,
        float cornerRadiusPx,
        float refractionPx,
        float vibrancyBoost,
        bool dark,
        std::vector<uint8_t>& outPbgra);

    void FillMediaGlow(
        float x,
        float y,
        float w,
        float h,
        float radius,
        D2D1_COLOR_F glowColor);

    void DrawRoundedImage(
        const uint8_t* pbgra,
        int imgW,
        int imgH,
        float x,
        float y,
        float w,
        float h,
        float radius,
        float opacity = 1.0f);

    void FillCircle(
        float cx,
        float cy,
        float radius,
        D2D1_COLOR_F fill,
        D2D1_COLOR_F border = D2D1::ColorF(0, 0, 0, 0),
        float borderWidth = 1.0f);

    void FillProgressBar(
        float x,
        float y,
        float w,
        float h,
        float fraction,
        D2D1_COLOR_F track,
        D2D1_COLOR_F fill);

    void DrawProgressRing(
        float cx,
        float cy,
        float radius,
        float strokeWidth,
        float fraction,
        D2D1_COLOR_F track,
        D2D1_COLOR_F fill);

    void DrawLine(
        float x1,
        float y1,
        float x2,
        float y2,
        D2D1_COLOR_F color,
        float width = 1.0f);

    void DrawPulseMark(
        float x,
        float y,
        float size,
        D2D1_COLOR_F color,
        float strokeWidth = 1.6f);

    void DrawEqualizer(
        float x,
        float y,
        float size,
        float phase,
        D2D1_COLOR_F color,
        bool resting = false);

    void DrawCameraIcon(
        float cx,
        float cy,
        float size,
        bool blocked,
        bool filled,
        D2D1_COLOR_F color,
        D2D1_COLOR_F cutout);

    void DrawHandyIcon(
        float cx,
        float cy,
        float size,
        D2D1_COLOR_F color);

    void DrawQuickActionIcon(
        float cx,
        float cy,
        float size,
        bool filled,
        D2D1_COLOR_F color);

    void DrawLetterBadge(char letter, float cx, float cy, float size, D2D1_COLOR_F color, bool filledDisc, bool dark);
    void DrawAiProviderIcon(
        const char* providerId,
        float cx,
        float cy,
        float size,
        D2D1_COLOR_F color,
        bool originalColor = true,
        bool filled = true,
        bool dark = true);

    void DrawTextBlock(
        const wchar_t* text,
        D2D1_RECT_F rect,
        D2D1_COLOR_F color,
        float fontPx,
        DWRITE_FONT_WEIGHT weight,
        DWRITE_TEXT_ALIGNMENT hAlign,
        DWRITE_PARAGRAPH_ALIGNMENT vAlign,
        const wchar_t* fontFace = nullptr,
        bool ellipsis = true,
        bool tabularNums = false);

    // Tabular-figure numeric text with per-digit ~30% micro-shift transition (rare popup numbers).
    void DrawRollingNumber(
        const wchar_t* prevText,
        const wchar_t* currText,
        float progress,
        int direction,
        D2D1_RECT_F rect,
        D2D1_COLOR_F color,
        float fontPx,
        DWRITE_FONT_WEIGHT weight,
        DWRITE_TEXT_ALIGNMENT hAlign);

    // Tabular-figure numeric text with per-digit crossfade transition (capsule & frequent sensors).
    void DrawCrossfadeText(
        const wchar_t* prevText,
        const wchar_t* currText,
        float progress,
        D2D1_RECT_F rect,
        D2D1_COLOR_F color,
        float fontPx,
        DWRITE_FONT_WEIGHT weight,
        DWRITE_TEXT_ALIGNMENT hAlign);

    void DrawIcon(
        wchar_t glyph,
        D2D1_RECT_F rect,
        D2D1_COLOR_F color,
        float fontPx);

    void DrawVectorIcon(
        icons::IconId id,
        CapsuleIconPack pack,
        float cx,
        float cy,
        float sizePx,
        D2D1_COLOR_F color,
        bool preferFilled = false);

    bool DrawExeIcon(
        const std::wstring& exePath,
        float cx,
        float cy,
        float sizePx);

    float MeasureText(const wchar_t* text, float fontPx, DWRITE_FONT_WEIGHT weight, bool tabularNums = false) const;
    bool EnsureTextMetricsReady() { return EnsureFactories(); }
    float MeasureWrappedTextHeight(const wchar_t* text, float maxWidth, float fontPx, DWRITE_FONT_WEIGHT weight) const;
    void DrawWrappedText(
        const wchar_t* text,
        D2D1_RECT_F rect,
        D2D1_COLOR_F color,
        float fontPx,
        DWRITE_FONT_WEIGHT weight,
        DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING);
    const uint8_t* Pixels() const { return pixels_; }
    HDC MemoryDc() const { return memDc_; }
    int Width() const { return width_; }
    int Height() const { return height_; }

private:
    bool EnsureSurface(int width, int height);
    bool EnsureFactories();
    bool EnsureRenderTarget();

    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP oldBmp_ = nullptr;
    uint8_t* pixels_ = nullptr;
    int width_ = 0;
    int height_ = 0;

    ID2D1Factory* d2dFactory_ = nullptr;
    ID2D1DCRenderTarget* target_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    UiFontCollection fonts_;
    icons::VectorIconCache vectorIcons_;
    UiFontFamily fontFamily_ = UiFontFamily::SegoeUiVariable;
    bool capsuleFontsOnly_ = false;
    bool geometryOnly_ = false;
};

} // namespace tamado
