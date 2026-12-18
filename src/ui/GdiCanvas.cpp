#include "ui/GdiCanvas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <uxtheme.h>

namespace tamado {

namespace {

uint8_t Premul(uint8_t channel, uint8_t alpha) {
    return static_cast<uint8_t>((static_cast<unsigned>(channel) * alpha + 127) / 255);
}

void BlendPixel(uint8_t* dst, BgraColor src, uint8_t coverage) {
    if (coverage == 0 || src.a == 0) return;
    const unsigned effectiveA = (static_cast<unsigned>(src.a) * coverage + 127) / 255;
    if (effectiveA == 0) return;

    const unsigned sr = Premul(src.r, static_cast<uint8_t>(effectiveA));
    const unsigned sg = Premul(src.g, static_cast<uint8_t>(effectiveA));
    const unsigned sb = Premul(src.b, static_cast<uint8_t>(effectiveA));
    const unsigned invA = 255 - effectiveA;

    dst[0] = static_cast<uint8_t>(std::min<unsigned>(255, sb + (dst[0] * invA + 127) / 255));
    dst[1] = static_cast<uint8_t>(std::min<unsigned>(255, sg + (dst[1] * invA + 127) / 255));
    dst[2] = static_cast<uint8_t>(std::min<unsigned>(255, sr + (dst[2] * invA + 127) / 255));
    dst[3] = static_cast<uint8_t>(std::min<unsigned>(255, effectiveA + (dst[3] * invA + 127) / 255));
}

float RoundedRectSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::fabs(px - cx) - (hx - r);
    const float qy = std::fabs(py - cy) - (hy - r);
    const float mx = std::max(qx, 0.0f);
    const float my = std::max(qy, 0.0f);
    return std::sqrt(mx * mx + my * my) + std::min(std::max(qx, qy), 0.0f) - r;
}

} // namespace

GdiCanvas::~GdiCanvas() {
    Release();
}

void GdiCanvas::Release() {
    if (memDc_ && oldBmp_) {
        SelectObject(memDc_, oldBmp_);
        oldBmp_ = nullptr;
    }
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    if (memDc_) {
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    pixels_ = nullptr;
    width_ = 0;
    height_ = 0;
}

bool GdiCanvas::Resize(int width, int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (width == width_ && height == height_ && memDc_ && dib_) {
        return true;
    }

    Release();

    HDC screenDc = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screenDc);
    ReleaseDC(nullptr, screenDc);
    if (!memDc_) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dib_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib_ || !bits) {
        Release();
        return false;
    }

    oldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, dib_));
    pixels_ = static_cast<uint8_t*>(bits);
    width_ = width;
    height_ = height;
    Clear();
    return true;
}

void GdiCanvas::Clear(BgraColor color) {
    if (!pixels_ || width_ <= 0 || height_ <= 0) return;
    if (color.a == 0 && color.r == 0 && color.g == 0 && color.b == 0) {
        std::memset(pixels_, 0, static_cast<size_t>(width_) * height_ * 4);
        return;
    }
    const uint8_t pb = Premul(color.b, color.a);
    const uint8_t pg = Premul(color.g, color.a);
    const uint8_t pr = Premul(color.r, color.a);
    for (int i = 0; i < width_ * height_; ++i) {
        uint8_t* p = pixels_ + i * 4;
        p[0] = pb;
        p[1] = pg;
        p[2] = pr;
        p[3] = color.a;
    }
}

void GdiCanvas::FillRoundedRect(
    int x,
    int y,
    int w,
    int h,
    int radius,
    BgraColor fill,
    BgraColor border,
    bool topHighlight) {
    if (!pixels_ || w <= 0 || h <= 0) return;

    const int rInt = std::clamp(radius, 0, std::min(w, h) / 2);
    const float r = static_cast<float>(rInt);
    const float cx = static_cast<float>(x) + static_cast<float>(w) * 0.5f;
    const float cy = static_cast<float>(y) + static_cast<float>(h) * 0.5f;
    const float hx = static_cast<float>(w) * 0.5f;
    const float hy = static_cast<float>(h) * 0.5f;

    const int x0 = std::max(0, x - 1);
    const int y0 = std::max(0, y - 1);
    const int x1 = std::min(width_, x + w + 1);
    const int y1 = std::min(height_, y + h + 1);

    const int innerX0 = std::max(x0, x + rInt + 2);
    const int innerX1 = std::min(x1, x + w - rInt - 2);
    const int innerY0 = std::max(y0, y + 2);
    const int innerY1 = std::min(y1, y + h - 2);

    for (int py = y0; py < y1; ++py) {
        const bool inInnerY = (py >= innerY0 && py < innerY1);
        for (int px = x0; px < x1; ++px) {
            if (inInnerY && px >= innerX0 && px < innerX1) {
                uint8_t* dst = pixels_ + (py * width_ + px) * 4;
                BlendPixel(dst, fill, 255);
                continue;
            }

            const float d = RoundedRectSdf(
                static_cast<float>(px) + 0.5f,
                static_cast<float>(py) + 0.5f,
                cx,
                cy,
                hx,
                hy,
                r);
            const float covF = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (covF <= 0.0f) continue;

            uint8_t* dst = pixels_ + (py * width_ + px) * 4;
            const uint8_t cov = static_cast<uint8_t>(covF * 255.0f + 0.5f);
            BlendPixel(dst, fill, cov);

            if (border.a > 0 && d > -1.25f) {
                const float borderCovF = std::clamp((d + 1.25f), 0.0f, 1.0f) * covF;
                BgraColor bCol = border;
                if (topHighlight && py <= y + 2) {
                    bCol.a = static_cast<uint8_t>(std::min<int>(255, bCol.a + 85));
                }
                BlendPixel(dst, bCol, static_cast<uint8_t>(borderCovF * 255.0f + 0.5f));
            }
        }
    }
}

void GdiCanvas::FillCircle(
    int cx,
    int cy,
    int radius,
    BgraColor fill,
    BgraColor border) {
    if (!pixels_ || radius <= 0) return;
    const int r = radius;
    const int x0 = std::max(0, cx - r - 1);
    const int y0 = std::max(0, cy - r - 1);
    const int x1 = std::min(width_, cx + r + 2);
    const int y1 = std::min(height_, cy + r + 2);
    const float rf = static_cast<float>(r);

    for (int py = y0; py < y1; ++py) {
        const float dy = static_cast<float>(py) + 0.5f - static_cast<float>(cy);
        for (int px = x0; px < x1; ++px) {
            const float dx = static_cast<float>(px) + 0.5f - static_cast<float>(cx);
            const float d = std::sqrt(dx * dx + dy * dy) - rf;
            const float covF = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (covF <= 0.0f) continue;

            uint8_t* dst = pixels_ + (py * width_ + px) * 4;
            BlendPixel(dst, fill, static_cast<uint8_t>(covF * 255.0f + 0.5f));
            if (border.a > 0 && d > -1.25f) {
                const float borderCovF = std::clamp((d + 1.25f), 0.0f, 1.0f) * covF;
                BlendPixel(dst, border, static_cast<uint8_t>(borderCovF * 255.0f + 0.5f));
            }
        }
    }
}

void GdiCanvas::FillProgressBar(
    int x,
    int y,
    int w,
    int h,
    float fraction,
    BgraColor track,
    BgraColor fill) {
    if (w <= 0 || h <= 0) return;
    const int r = h / 2;
    FillRoundedRect(x, y, w, h, r, track, {0, 0, 0, 0}, false);
    const float f = std::clamp(fraction, 0.0f, 1.0f);
    const int fillW = static_cast<int>(static_cast<float>(w) * f + 0.5f);
    if (fillW >= std::max(2, h)) {
        FillRoundedRect(x, y, fillW, h, r, fill, {0, 0, 0, 0}, false);
    } else if (fillW > 0) {
        FillRoundedRect(x, y, std::min(w, h), h, r, fill, {0, 0, 0, 0}, false);
    }
}

void GdiCanvas::DrawTextBlock(
    HWND themeOwnerHwnd,
    const wchar_t* text,
    RECT rect,
    COLORREF color,
    int fontPx,
    int fontWeight,
    UINT formatFlags,
    const wchar_t* fontFace) {
    if (!memDc_ || !text || !*text) return;

    LOGFONTW lf{};
    lf.lfHeight = -fontPx;
    lf.lfWeight = fontWeight;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, fontFace ? fontFace : L"Segoe UI Variable Text");

    HFONT font = CreateFontIndirectW(&lf);
    if (!font) {
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
        font = CreateFontIndirectW(&lf);
    }

    HFONT oldFont = font ? static_cast<HFONT>(SelectObject(memDc_, font)) : nullptr;

    HTHEME theme = OpenThemeData(themeOwnerHwnd, L"CompositedWindow::Window");
    if (theme) {
        DTTOPTS opts{};
        opts.dwSize = sizeof(opts);
        opts.dwFlags = DTT_COMPOSITED | DTT_TEXTCOLOR;
        opts.crText = color;
        DrawThemeTextEx(theme, memDc_, 0, 0, text, -1, formatFlags, &rect, &opts);
        CloseThemeData(theme);
    } else {
        SetBkMode(memDc_, TRANSPARENT);
        SetTextColor(memDc_, color);
        DrawTextW(memDc_, text, -1, &rect, formatFlags);
    }

    if (oldFont) {
        SelectObject(memDc_, oldFont);
    }
    if (font) {
        DeleteObject(font);
    }
}

void GdiCanvas::DrawIconGlyph(
    HWND themeOwnerHwnd,
    wchar_t glyph,
    RECT rect,
    COLORREF color,
    int fontPx) {
    wchar_t str[2] = {glyph, L'\0'};
    DrawTextBlock(
        themeOwnerHwnd,
        str,
        rect,
        color,
        fontPx,
        FW_NORMAL,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
        L"Segoe Fluent Icons");
}

} // namespace tamado
