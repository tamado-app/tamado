#pragma once

#include <cstdint>
#include <windows.h>

namespace tamado {

struct BgraColor {
    uint8_t b = 0;
    uint8_t g = 0;
    uint8_t r = 0;
    uint8_t a = 0;
};

inline BgraColor FromColorRef(COLORREF c, uint8_t alpha = 255) {
    return BgraColor{GetBValue(c), GetGValue(c), GetRValue(c), alpha};
}

class GdiCanvas {
public:
    GdiCanvas() = default;
    ~GdiCanvas();

    GdiCanvas(const GdiCanvas&) = delete;
    GdiCanvas& operator=(const GdiCanvas&) = delete;

    bool Resize(int width, int height);
    void Clear(BgraColor color = {0, 0, 0, 0});

    void FillRoundedRect(
        int x,
        int y,
        int w,
        int h,
        int radius,
        BgraColor fill,
        BgraColor border,
        bool topHighlight);

    void FillCircle(
        int cx,
        int cy,
        int radius,
        BgraColor fill,
        BgraColor border = {0, 0, 0, 0});

    void FillProgressBar(
        int x,
        int y,
        int w,
        int h,
        float fraction,
        BgraColor track,
        BgraColor fill);

    void DrawTextBlock(
        HWND themeOwnerHwnd,
        const wchar_t* text,
        RECT rect,
        COLORREF color,
        int fontPx,
        int fontWeight,
        UINT formatFlags,
        const wchar_t* fontFace = L"Golos Text");

    void DrawIconGlyph(
        HWND themeOwnerHwnd,
        wchar_t glyph,
        RECT rect,
        COLORREF color,
        int fontPx);

    HDC MemoryDc() const { return memDc_; }
    int Width() const { return width_; }
    int Height() const { return height_; }
    void Release();

private:
    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP oldBmp_ = nullptr;
    uint8_t* pixels_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};

} // namespace tamado
