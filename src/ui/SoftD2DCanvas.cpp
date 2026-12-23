#include "ui/SoftD2DCanvas.h"

#include "app/I18n.h"
#include "ui/DesignTokens.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>
#include <wincodec.h>

namespace tamado {

namespace {

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

struct DecodedIconPng {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pbgra;
};

const DecodedIconPng* LoadEmbeddedIconPng(UINT resId) {
    static std::map<UINT, DecodedIconPng> cache;
    if (auto it = cache.find(resId); it != cache.end()) {
        return it->second.pbgra.empty() ? nullptr : &it->second;
    }

    DecodedIconPng entry;
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(mod, res) : nullptr;
    const void* data = mem ? LockResource(mem) : nullptr;
    const DWORD size = res ? SizeofResource(mod, res) : 0;

    if (data && size > 0) {
        IWICImagingFactory* wic = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
            IWICStream* stream = nullptr;
            if (SUCCEEDED(wic->CreateStream(&stream)) && stream) {
                if (SUCCEEDED(stream->InitializeFromMemory(
                        reinterpret_cast<BYTE*>(const_cast<void*>(data)), size))) {
                    IWICBitmapDecoder* decoder = nullptr;
                    if (SUCCEEDED(wic->CreateDecoderFromStream(
                            stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder) {
                        IWICBitmapFrameDecode* frame = nullptr;
                        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                            IWICFormatConverter* conv = nullptr;
                            if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                                if (SUCCEEDED(conv->Initialize(
                                        frame, GUID_WICPixelFormat32bppPBGRA,
                                        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                                    UINT w = 0, h = 0;
                                    if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0) {
                                        entry.width = static_cast<int>(w);
                                        entry.height = static_cast<int>(h);
                                        entry.pbgra.resize(static_cast<size_t>(w) * h * 4);
                                        if (FAILED(conv->CopyPixels(nullptr, w * 4,
                                                static_cast<UINT>(entry.pbgra.size()), entry.pbgra.data()))) {
                                            entry.pbgra.clear();
                                        }
                                    }
                                }
                                conv->Release();
                            }
                            frame->Release();
                        }
                        decoder->Release();
                    }
                }
                stream->Release();
            }
            wic->Release();
        }
    }

    auto [it, _] = cache.emplace(resId, std::move(entry));
    return it->second.pbgra.empty() ? nullptr : &it->second;
}

} // namespace

SoftD2DCanvas::~SoftD2DCanvas() {
    Release();
}

void SoftD2DCanvas::Release() {
    vectorIcons_.Release();
    SafeRelease(target_);
    fonts_.Release();
    SafeRelease(dwriteFactory_);
    SafeRelease(d2dFactory_);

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

bool SoftD2DCanvas::EnsureSurface(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width == width_ && height == height_ && memDc_ && dib_) {
        return true;
    }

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

    HDC screenDc = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screenDc);
    ReleaseDC(nullptr, screenDc);
    if (!memDc_) return false;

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
    return true;
}

bool SoftD2DCanvas::EnsureFactories() {
    if (!d2dFactory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) {
            return false;
        }
    }
    if (!geometryOnly_ && !dwriteFactory_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
            return false;
        }
    }
    if (!geometryOnly_) fonts_.Initialize(dwriteFactory_, capsuleFontsOnly_);
    return true;
}

bool SoftD2DCanvas::EnsureRenderTarget() {
    if (target_) return true;
    if (!EnsureFactories()) return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f);

    if (FAILED(d2dFactory_->CreateDCRenderTarget(&props, &target_)) || !target_) {
        target_ = nullptr;
        return false;
    }
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (dwriteFactory_) {
        IDWriteRenderingParams* params = nullptr;
        if (SUCCEEDED(dwriteFactory_->CreateCustomRenderingParams(
                1.8f, 0.55f, 0.0f,
                DWRITE_PIXEL_GEOMETRY_FLAT,
                DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                &params)) && params) {
            target_->SetTextRenderingParams(params);
            params->Release();
        }
    }
    return true;
}

bool SoftD2DCanvas::BeginDraw(int width, int height) {
    if (!EnsureSurface(width, height)) return false;
    if (!EnsureRenderTarget()) return false;

    std::memset(pixels_, 0, static_cast<size_t>(width_) * height_ * 4);
    RECT rc{0, 0, width_, height_};
    if (FAILED(target_->BindDC(memDc_, &rc))) {
        return false;
    }

    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(0, 0, 0, 0));
    return true;
}

bool SoftD2DCanvas::ResumeDraw() {
    if (!memDc_ || !target_ || width_ <= 0 || height_ <= 0) return false;
    RECT rc{0, 0, width_, height_};
    if (FAILED(target_->BindDC(memDc_, &rc))) return false;
    target_->BeginDraw();
    return true;
}

bool SoftD2DCanvas::EndDraw() {
    if (!target_) return false;
    const HRESULT hr = target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        SafeRelease(target_);
        return false;
    }
    return SUCCEEDED(hr);
}

void SoftD2DCanvas::BlurRect(int x, int y, int w, int h, int radius) {
    if (!pixels_ || width_ <= 0 || height_ <= 0 || radius <= 0) return;
    const int x0 = std::clamp(x, 0, width_);
    const int y0 = std::clamp(y, 0, height_);
    const int x1 = std::clamp(x + w, 0, width_);
    const int y1 = std::clamp(y + h, 0, height_);
    const int bw = x1 - x0;
    const int bh = y1 - y0;
    if (bw <= 2 || bh <= 2) return;

    const int r = std::clamp(radius, 1, 24);
    std::vector<uint8_t> tmp(static_cast<size_t>(bw) * bh * 4);
    const int stride = width_ * 4;
    const int bStride = bw * 4;

    // 3-pass separable box blur approximates a smooth Gaussian blur in ~0.3 ms.
    for (int pass = 0; pass < 3; ++pass) {
        // Horizontal pass: pixels_ -> tmp
        for (int row = 0; row < bh; ++row) {
            const uint8_t* srcRow = pixels_ + static_cast<size_t>(y0 + row) * stride + x0 * 4;
            uint8_t* dstRow = tmp.data() + static_cast<size_t>(row) * bStride;
            int sum[4] = {0, 0, 0, 0};
            const int win = 2 * r + 1;
            for (int k = -r; k <= r; ++k) {
                const int cx = std::clamp(k, 0, bw - 1);
                for (int c = 0; c < 4; ++c) sum[c] += srcRow[cx * 4 + c];
            }
            for (int col = 0; col < bw; ++col) {
                for (int c = 0; c < 4; ++c) dstRow[col * 4 + c] = static_cast<uint8_t>(sum[c] / win);
                const int outX = std::clamp(col - r, 0, bw - 1);
                const int inX = std::clamp(col + r + 1, 0, bw - 1);
                for (int c = 0; c < 4; ++c) sum[c] += srcRow[inX * 4 + c] - srcRow[outX * 4 + c];
            }
        }
        // Vertical pass: tmp -> pixels_
        for (int col = 0; col < bw; ++col) {
            int sum[4] = {0, 0, 0, 0};
            const int win = 2 * r + 1;
            for (int k = -r; k <= r; ++k) {
                const int cy = std::clamp(k, 0, bh - 1);
                const uint8_t* p = tmp.data() + static_cast<size_t>(cy) * bStride + col * 4;
                for (int c = 0; c < 4; ++c) sum[c] += p[c];
            }
            for (int row = 0; row < bh; ++row) {
                uint8_t* dst = pixels_ + static_cast<size_t>(y0 + row) * stride + (x0 + col) * 4;
                for (int c = 0; c < 4; ++c) dst[c] = static_cast<uint8_t>(sum[c] / win);
                const int outY = std::clamp(row - r, 0, bh - 1);
                const int inY = std::clamp(row + r + 1, 0, bh - 1);
                const uint8_t* pOut = tmp.data() + static_cast<size_t>(outY) * bStride + col * 4;
                const uint8_t* pIn = tmp.data() + static_cast<size_t>(inY) * bStride + col * 4;
                for (int c = 0; c < 4; ++c) sum[c] += pIn[c] - pOut[c];
            }
        }
    }
}

void SoftD2DCanvas::FadeFrom(D2D1_COLOR_F background, float opacity) {
    const auto scale = static_cast<unsigned>(std::clamp(opacity, 0.0f, 1.0f) * 256.0f);
    const float inverse = static_cast<float>(256 - scale) * 255.0f * background.a;
    const unsigned base[] = {
        static_cast<unsigned>(background.b * inverse + 0.5f),
        static_cast<unsigned>(background.g * inverse + 0.5f),
        static_cast<unsigned>(background.r * inverse + 0.5f),
        static_cast<unsigned>(inverse + 0.5f)
    };
    for (size_t i = 0, count = static_cast<size_t>(width_) * height_ * 4; i < count; i += 4) {
        for (size_t channel = 0; channel < 4; ++channel) {
            pixels_[i + channel] = static_cast<uint8_t>((pixels_[i + channel] * scale + base[channel]) >> 8);
        }
    }
}

void SoftD2DCanvas::FillVerticalGradient(float x, float y, float w, float h, D2D1_COLOR_F topColor, D2D1_COLOR_F bottomColor) {
    if (!target_ || w <= 0.0f || h <= 0.0f) return;
    const D2D1_GRADIENT_STOP stops[2] = {{0.0f, topColor}, {1.0f, bottomColor}};
    ID2D1GradientStopCollection* col = nullptr;
    if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 2, &col)) && col) {
        ID2D1LinearGradientBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h)),
                col, &br)) && br) {
            target_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), br);
            br->Release();
        }
        col->Release();
    }
}

bool SoftD2DCanvas::CaptureScreenRegionBgra(
    const RECT& screenRect,
    std::vector<uint8_t>& outBgra,
    int& outW,
    int& outH) {
    outBgra.clear();
    outW = 0;
    outH = 0;
    const int w = screenRect.right - screenRect.left;
    const int h = screenRect.bottom - screenRect.top;
    if (w <= 4 || h <= 4 || w > 2400 || h > 2400) return false;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(memDc, dib);
        if (BitBlt(memDc, 0, 0, w, h, screenDc, screenRect.left, screenRect.top, SRCCOPY)) {
            const uint8_t* src = static_cast<const uint8_t*>(bits);
            const size_t totalPx = static_cast<size_t>(w) * static_cast<size_t>(h);
            // Sample grid to reject protected DRM surfaces (all-black capture) or blank hidden desktops.
            size_t sampled = 0;
            size_t nonBlack = 0;
            const int stepX = std::max(1, w / 24);
            const int stepY = std::max(1, h / 24);
            for (int y = 0; y < h; y += stepY) {
                for (int x = 0; x < w; x += stepX) {
                    const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
                    ++sampled;
                    if (src[idx + 0] > 3 || src[idx + 1] > 3 || src[idx + 2] > 3) {
                        ++nonBlack;
                    }
                }
            }
            if (sampled > 0 && nonBlack * 100 >= sampled * 2) {
                outBgra.assign(src, src + totalPx * 4);
                outW = w;
                outH = h;
                ok = true;
            }
        }
        SelectObject(memDc, old);
        DeleteObject(dib);
    }
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok;
}

bool SoftD2DCanvas::BuildQuietGlassBackdrop(
    const uint8_t* srcBgra,
    int w,
    int h,
    int blurRadiusPx,
    std::vector<uint8_t>& outPbgra,
    bool dark) {
    outPbgra.clear();
    if (!srcBgra || w <= 4 || h <= 4) return false;

    const int dw = std::max(4, w / 2);
    const int dh = std::max(4, h / 2);
    std::vector<uint8_t> downBuf(static_cast<size_t>(dw) * dh * 4);
    for (int y = 0; y < dh; ++y) {
        const int sy0 = std::min(h - 1, y * 2);
        const int sy1 = std::min(h - 1, y * 2 + 1);
        for (int x = 0; x < dw; ++x) {
            const int sx0 = std::min(w - 1, x * 2);
            const int sx1 = std::min(w - 1, x * 2 + 1);
            const uint8_t* p00 = srcBgra + (static_cast<size_t>(sy0) * w + sx0) * 4;
            const uint8_t* p10 = srcBgra + (static_cast<size_t>(sy0) * w + sx1) * 4;
            const uint8_t* p01 = srcBgra + (static_cast<size_t>(sy1) * w + sx0) * 4;
            const uint8_t* p11 = srcBgra + (static_cast<size_t>(sy1) * w + sx1) * 4;
            uint8_t* dst = downBuf.data() + (static_cast<size_t>(y) * dw + x) * 4;
            for (int c = 0; c < 3; ++c) {
                dst[c] = static_cast<uint8_t>((p00[c] + p10[c] + p01[c] + p11[c] + 2) >> 2);
            }
            dst[3] = 255;
        }
    }

    const int r = std::clamp(blurRadiusPx > 0 ? blurRadiusPx : 7, 3, 14);
    const int win = 2 * r + 1;
    std::vector<uint8_t> tmp(downBuf.size());
    const int dStride = dw * 4;
    for (int pass = 0; pass < 3; ++pass) {
        for (int row = 0; row < dh; ++row) {
            const uint8_t* sRow = downBuf.data() + static_cast<size_t>(row) * dStride;
            uint8_t* dRow = tmp.data() + static_cast<size_t>(row) * dStride;
            int sum[3] = {0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int cx = std::clamp(k, 0, dw - 1);
                for (int c = 0; c < 3; ++c) sum[c] += sRow[cx * 4 + c];
            }
            for (int col = 0; col < dw; ++col) {
                for (int c = 0; c < 3; ++c) dRow[col * 4 + c] = static_cast<uint8_t>(sum[c] / win);
                dRow[col * 4 + 3] = 255;
                const int outX = std::clamp(col - r, 0, dw - 1);
                const int inX = std::clamp(col + r + 1, 0, dw - 1);
                for (int c = 0; c < 3; ++c) sum[c] += sRow[inX * 4 + c] - sRow[outX * 4 + c];
            }
        }
        for (int col = 0; col < dw; ++col) {
            int sum[3] = {0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int cy = std::clamp(k, 0, dh - 1);
                const uint8_t* p = tmp.data() + static_cast<size_t>(cy) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) sum[c] += p[c];
            }
            for (int row = 0; row < dh; ++row) {
                uint8_t* dst = downBuf.data() + static_cast<size_t>(row) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) dst[c] = static_cast<uint8_t>(sum[c] / win);
                dst[3] = 255;
                const int outY = std::clamp(row - r, 0, dh - 1);
                const int inY = std::clamp(row + r + 1, 0, dh - 1);
                const uint8_t* pOut = tmp.data() + static_cast<size_t>(outY) * dStride + col * 4;
                const uint8_t* pIn = tmp.data() + static_cast<size_t>(inY) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) sum[c] += pIn[c] - pOut[c];
            }
        }
    }

    // Adaptive optical luminance guard:
    // - Dark glass over bright white apps: compresses overly bright pixels while leaving dark wallpapers untouched.
    // - Light glass over dark wallpapers: lifts dark regions into luminous frosted ice while keeping wallpaper
    //   hue and silhouette cleanly visible (eliminating murky dark-grey light glass).
    for (size_t i = 0; i < downBuf.size(); i += 4) {
        const float b = static_cast<float>(downBuf[i + 0]);
        const float g = static_cast<float>(downBuf[i + 1]);
        const float rf = static_cast<float>(downBuf[i + 2]);
        const float luma = 0.114f * b + 0.587f * g + 0.299f * rf;
        if (dark) {
            if (luma > 118.0f) {
                const float targetLuma = 118.0f + (luma - 118.0f) * 0.42f;
                const float k = targetLuma / luma;
                downBuf[i + 0] = static_cast<uint8_t>(std::clamp(b * k, 0.0f, 255.0f));
                downBuf[i + 1] = static_cast<uint8_t>(std::clamp(g * k, 0.0f, 255.0f));
                downBuf[i + 2] = static_cast<uint8_t>(std::clamp(rf * k, 0.0f, 255.0f));
            }
        } else {
            const float targetLuma = 182.0f + (luma / 255.0f) * 70.0f;
            const float chromaKeep = 0.68f;
            const float ob = targetLuma + (b - luma) * chromaKeep;
            const float og = targetLuma + (g - luma) * chromaKeep;
            const float orf = targetLuma + (rf - luma) * chromaKeep;
            downBuf[i + 0] = static_cast<uint8_t>(std::clamp(ob, 0.0f, 255.0f));
            downBuf[i + 1] = static_cast<uint8_t>(std::clamp(og, 0.0f, 255.0f));
            downBuf[i + 2] = static_cast<uint8_t>(std::clamp(orf, 0.0f, 255.0f));
        }
    }

    outPbgra.resize(static_cast<size_t>(w) * h * 4);
    const float scaleX = static_cast<float>(dw - 1) / static_cast<float>(std::max(1, w - 1));
    const float scaleY = static_cast<float>(dh - 1) / static_cast<float>(std::max(1, h - 1));
    for (int y = 0; y < h; ++y) {
        const float sy = std::clamp(y * scaleY, 0.0f, static_cast<float>(dh - 1));
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(dh - 1, y0 + 1);
        const float ty = sy - y0;
        uint8_t* dstRow = outPbgra.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            const float sx = std::clamp(x * scaleX, 0.0f, static_cast<float>(dw - 1));
            const int x0 = static_cast<int>(sx);
            const int x1 = std::min(dw - 1, x0 + 1);
            const float tx = sx - x0;
            const uint8_t* p00 = downBuf.data() + (static_cast<size_t>(y0) * dw + x0) * 4;
            const uint8_t* p10 = downBuf.data() + (static_cast<size_t>(y0) * dw + x1) * 4;
            const uint8_t* p01 = downBuf.data() + (static_cast<size_t>(y1) * dw + x0) * 4;
            const uint8_t* p11 = downBuf.data() + (static_cast<size_t>(y1) * dw + x1) * 4;
            const float w00 = (1.0f - tx) * (1.0f - ty);
            const float w10 = tx * (1.0f - ty);
            const float w01 = (1.0f - tx) * ty;
            const float w11 = tx * ty;
            dstRow[x * 4 + 0] = static_cast<uint8_t>(std::clamp(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11, 0.0f, 255.0f));
            dstRow[x * 4 + 1] = static_cast<uint8_t>(std::clamp(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11, 0.0f, 255.0f));
            dstRow[x * 4 + 2] = static_cast<uint8_t>(std::clamp(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11, 0.0f, 255.0f));
            dstRow[x * 4 + 3] = 255;
        }
    }
    return true;
}

bool SoftD2DCanvas::BuildLiquidGlassBackdrop(
    const uint8_t* srcBgra,
    int w,
    int h,
    float cornerRadiusPx,
    float refractionPx,
    float vibrancyBoost,
    bool dark,
    std::vector<uint8_t>& outPbgra) {
    outPbgra.clear();
    if (!srcBgra || w <= 4 || h <= 4) return false;

    // 1. Fast 2x downsample for smooth ~16px-equivalent Gaussian blur in ~1.2 ms.
    const int dw = std::max(4, w / 2);
    const int dh = std::max(4, h / 2);
    std::vector<uint8_t> downBuf(static_cast<size_t>(dw) * dh * 4);
    for (int y = 0; y < dh; ++y) {
        const int sy0 = std::min(h - 1, y * 2);
        const int sy1 = std::min(h - 1, y * 2 + 1);
        for (int x = 0; x < dw; ++x) {
            const int sx0 = std::min(w - 1, x * 2);
            const int sx1 = std::min(w - 1, x * 2 + 1);
            const uint8_t* p00 = srcBgra + (static_cast<size_t>(sy0) * w + sx0) * 4;
            const uint8_t* p10 = srcBgra + (static_cast<size_t>(sy0) * w + sx1) * 4;
            const uint8_t* p01 = srcBgra + (static_cast<size_t>(sy1) * w + sx0) * 4;
            const uint8_t* p11 = srcBgra + (static_cast<size_t>(sy1) * w + sx1) * 4;
            uint8_t* dst = downBuf.data() + (static_cast<size_t>(y) * dw + x) * 4;
            for (int c = 0; c < 3; ++c) {
                dst[c] = static_cast<uint8_t>((p00[c] + p10[c] + p01[c] + p11[c] + 2) >> 2);
            }
            dst[3] = 255;
        }
    }

    // 2. 3-pass separable box blur on downsampled buffer (livelier optical clarity than heavy frosting).
    const int r = std::clamp(static_cast<int>(std::lround(std::min(dw, dh) * 0.028f)), 4, 7);
    const int win = 2 * r + 1;
    std::vector<uint8_t> tmp(downBuf.size());
    const int dStride = dw * 4;
    for (int pass = 0; pass < 3; ++pass) {
        for (int row = 0; row < dh; ++row) {
            const uint8_t* sRow = downBuf.data() + static_cast<size_t>(row) * dStride;
            uint8_t* dRow = tmp.data() + static_cast<size_t>(row) * dStride;
            int sum[3] = {0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int cx = std::clamp(k, 0, dw - 1);
                for (int c = 0; c < 3; ++c) sum[c] += sRow[cx * 4 + c];
            }
            for (int col = 0; col < dw; ++col) {
                for (int c = 0; c < 3; ++c) dRow[col * 4 + c] = static_cast<uint8_t>(sum[c] / win);
                dRow[col * 4 + 3] = 255;
                const int outX = std::clamp(col - r, 0, dw - 1);
                const int inX = std::clamp(col + r + 1, 0, dw - 1);
                for (int c = 0; c < 3; ++c) sum[c] += sRow[inX * 4 + c] - sRow[outX * 4 + c];
            }
        }
        for (int col = 0; col < dw; ++col) {
            int sum[3] = {0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int cy = std::clamp(k, 0, dh - 1);
                const uint8_t* p = tmp.data() + static_cast<size_t>(cy) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) sum[c] += p[c];
            }
            for (int row = 0; row < dh; ++row) {
                uint8_t* dst = downBuf.data() + static_cast<size_t>(row) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) dst[c] = static_cast<uint8_t>(sum[c] / win);
                dst[3] = 255;
                const int outY = std::clamp(row - r, 0, dh - 1);
                const int inY = std::clamp(row + r + 1, 0, dh - 1);
                const uint8_t* pOut = tmp.data() + static_cast<size_t>(outY) * dStride + col * 4;
                const uint8_t* pIn = tmp.data() + static_cast<size_t>(inY) * dStride + col * 4;
                for (int c = 0; c < 3; ++c) sum[c] += pIn[c] - pOut[c];
            }
        }
    }

    // 3. Vibrancy saturation boost + adaptive optical luminance guard (both dark & light themes).
    const float vib = std::clamp(vibrancyBoost, 1.0f, 1.6f);
    for (size_t i = 0; i < downBuf.size(); i += 4) {
        const float b = static_cast<float>(downBuf[i + 0]);
        const float g = static_cast<float>(downBuf[i + 1]);
        const float rf = static_cast<float>(downBuf[i + 2]);
        const float luma = 0.114f * b + 0.587f * g + 0.299f * rf;
        float ob = std::clamp(luma + (b - luma) * vib, 0.0f, 255.0f);
        float og = std::clamp(luma + (g - luma) * vib, 0.0f, 255.0f);
        float orf = std::clamp(luma + (rf - luma) * vib, 0.0f, 255.0f);
        if (dark) {
            if (luma > 118.0f) {
                const float targetLuma = 118.0f + (luma - 118.0f) * 0.42f;
                const float k = targetLuma / luma;
                ob *= k; og *= k; orf *= k;
            }
        } else {
            const float targetLuma = 178.0f + (luma / 255.0f) * 74.0f;
            const float chromaKeep = 0.72f;
            ob  = targetLuma + (ob  - luma) * chromaKeep;
            og  = targetLuma + (og  - luma) * chromaKeep;
            orf = targetLuma + (orf - luma) * chromaKeep;
        }
        downBuf[i + 0] = static_cast<uint8_t>(std::clamp(ob, 0.0f, 255.0f));
        downBuf[i + 1] = static_cast<uint8_t>(std::clamp(og, 0.0f, 255.0f));
        downBuf[i + 2] = static_cast<uint8_t>(std::clamp(orf, 0.0f, 255.0f));
    }

    // 4. Full-res upsample with rounded-rectangle edge-lens refraction & subtle caustic highlight.
    outPbgra.resize(static_cast<size_t>(w) * h * 4);
    const float rad = std::clamp(cornerRadiusPx, 2.0f, std::min(w, h) * 0.45f);
    const float refW = std::clamp(refractionPx, 4.0f, 20.0f);
    const float halfW = w * 0.5f;
    const float halfH = h * 0.5f;
    const float bx = halfW - rad;
    const float by = halfH - rad;
    const float scaleX = static_cast<float>(dw - 1) / static_cast<float>(std::max(1, w - 1));
    const float scaleY = static_cast<float>(dh - 1) / static_cast<float>(std::max(1, h - 1));

    auto sampleBilinear = [&](float fx, float fy, float& outB, float& outG, float& outR) {
        const float sx = std::clamp(fx * scaleX, 0.0f, static_cast<float>(dw - 1));
        const float sy = std::clamp(fy * scaleY, 0.0f, static_cast<float>(dh - 1));
        const int x0 = static_cast<int>(sx);
        const int y0 = static_cast<int>(sy);
        const int x1 = std::min(dw - 1, x0 + 1);
        const int y1 = std::min(dh - 1, y0 + 1);
        const float tx = sx - x0;
        const float ty = sy - y0;
        const uint8_t* p00 = downBuf.data() + (static_cast<size_t>(y0) * dw + x0) * 4;
        const uint8_t* p10 = downBuf.data() + (static_cast<size_t>(y0) * dw + x1) * 4;
        const uint8_t* p01 = downBuf.data() + (static_cast<size_t>(y1) * dw + x0) * 4;
        const uint8_t* p11 = downBuf.data() + (static_cast<size_t>(y1) * dw + x1) * 4;
        const float w00 = (1.0f - tx) * (1.0f - ty);
        const float w10 = tx * (1.0f - ty);
        const float w01 = (1.0f - tx) * ty;
        const float w11 = tx * ty;
        outB = p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11;
        outG = p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11;
        outR = p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11;
    };

    for (int y = 0; y < h; ++y) {
        const float py = (y + 0.5f) - halfH;
        const float ay = std::abs(py) - by;
        uint8_t* dstRow = outPbgra.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            const float px = (x + 0.5f) - halfW;
            const float ax = std::abs(px) - bx;
            float distInside = 0.0f;
            float nx = 0.0f, ny = 0.0f; // inward normal
            if (ax > 0.0f && ay > 0.0f) {
                const float len = std::sqrt(ax * ax + ay * ay);
                distInside = rad - len;
                if (len > 0.001f) {
                    nx = -(px >= 0.0f ? ax : -ax) / len;
                    ny = -(py >= 0.0f ? ay : -ay) / len;
                }
            } else {
                const float dxEdge = halfW - std::abs(px);
                const float dyEdge = halfH - std::abs(py);
                if (dxEdge < dyEdge) {
                    distInside = dxEdge;
                    nx = (px >= 0.0f) ? -1.0f : 1.0f;
                } else {
                    distInside = dyEdge;
                    ny = (py >= 0.0f) ? -1.0f : 1.0f;
                }
            }

            float sampleX = static_cast<float>(x);
            float sampleY = static_cast<float>(y);
            float caustic = 0.0f;
            if (distInside < refW) {
                const float u = std::clamp(1.0f - std::max(0.0f, distInside) / refW, 0.0f, 1.0f);
                const float bend = (u * u) * refW * 1.65f;
                sampleX += nx * bend;
                sampleY += ny * bend;
                // Subtle optical Fresnel caustic along curved edge (~20% calmer specular rim in dark mode).
                const float lightDir = (ny * 0.72f + nx * 0.32f);
                caustic = (u * u) * (lightDir > 0.0f ? (dark ? 11.5f : 15.0f) * lightDir
                                                     : (dark ? 4.8f : 7.0f) * (-lightDir));
            }
            float b = 0, g = 0, rf = 0;
            sampleBilinear(sampleX, sampleY, b, g, rf);
            dstRow[x * 4 + 0] = static_cast<uint8_t>(std::clamp(b + caustic * 1.08f, 0.0f, 255.0f));
            dstRow[x * 4 + 1] = static_cast<uint8_t>(std::clamp(g + caustic * 1.02f, 0.0f, 255.0f));
            dstRow[x * 4 + 2] = static_cast<uint8_t>(std::clamp(rf + caustic * 0.96f, 0.0f, 255.0f));
            dstRow[x * 4 + 3] = 255;
        }
    }
    return true;
}

void SoftD2DCanvas::Clear(D2D1_COLOR_F color) {
    if (target_) {
        target_->Clear(color);
    }
}

void SoftD2DCanvas::FillRoundedRect(
    float x,
    float y,
    float w,
    float h,
    float radius,
    D2D1_COLOR_F fill,
    D2D1_COLOR_F border,
    float borderWidth) {
    if (!target_ || w <= 0.0f || h <= 0.0f) return;
    const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    D2D1_ROUNDED_RECT rr{
        D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f),
        r,
        r};

    if (fill.a > 0.001f) {
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(fill, &br)) && br) {
            target_->FillRoundedRectangle(rr, br);
            br->Release();
        }
    }
    if (border.a > 0.001f && borderWidth > 0.0f) {
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(border, &br)) && br) {
            target_->DrawRoundedRectangle(rr, br, borderWidth);
            br->Release();
        }
    }
}

void SoftD2DCanvas::PushClip(float x, float y, float w, float h) {
    if (target_) target_->PushAxisAlignedClip(D2D1::RectF(x,y,x+w,y+h),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}
void SoftD2DCanvas::PopClip() { if (target_) target_->PopAxisAlignedClip(); }

void SoftD2DCanvas::FillGlassShell(float x,float y,float w,float h,float radius,bool dark,float tint,ThemeStyle style) {
    if (!target_ || w<=0 || h<=0) return;
    const float a=std::clamp(tint,0.f,1.f);
    const auto pal = design::ResolvePalette(style, dark, false, RGB(214, 220, 232));
    const auto& st = pal.surface;
    const bool solid = a >= .999f || style == ThemeStyle::CleanSolid;
    const auto outer=D2D1::RoundedRect(D2D1::RectF(x+.5f,y+.5f,x+w-.5f,y+h-.5f),radius,radius);
    if (solid) {
        // Clean Solid: matte OLED graphite (dark) / cool soft paper (light), zero glossy rims.
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(st.shellSolid, &br)) && br) {
            target_->FillRoundedRectangle(outer, br);
            br->Release();
        }
        return;
    }
    if (style == ThemeStyle::Win11Hybrid) {
        // Native Windows 11 Flyout: calm uniform translucent surface over DWM Acrylic, spanning 0..100%.
        // In light mode, maintain a crisp frosted-white veil floor so dark wallpapers never wash the shell grey.
        const float curve = a * a * .30f + a * .70f;
        const float layerA = dark ? (0.06f + 0.90f * curve) : (0.28f + 0.70f * curve);
        D2D1_COLOR_F bg = st.shellTop;
        bg.a = layerA;
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(bg, &br)) && br) {
            target_->FillRoundedRectangle(outer, br);
            br->Release();
        }
        return;
    }
    // Quiet Glass & Liquid Glass: clean optical density curve across 0..100% with unmistakable separation
    // between airy translucent glass (0..30%), balanced frosted glass (50..65%) and near-solid (90..100%).
    const float curve = (style == ThemeStyle::LiquidGlass)
        ? (0.04f + 0.96f * (a * 0.72f + a * a * 0.28f))
        : (0.06f + 0.94f * (a * 0.78f + a * a * 0.22f));
    if (curve > 0.002f) {
        auto scaled = [&](D2D1_COLOR_F c) { c.a = std::clamp(c.a * curve, 0.0f, 1.0f); return c; };
        const D2D1_GRADIENT_STOP body[] = {
            {0.00f, scaled(st.shellTop)},
            {0.48f, scaled(st.shellMid)},
            {1.00f, scaled(st.shellBottom)}};
        ID2D1GradientStopCollection* bodyStops = nullptr;
        if (SUCCEEDED(target_->CreateGradientStopCollection(body, 3, &bodyStops))) {
            ID2D1LinearGradientBrush* brush = nullptr;
            if (SUCCEEDED(target_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(x, y), D2D1::Point2F(x, y + h)), bodyStops, &brush))) {
                target_->FillRoundedRectangle(outer, brush);
                brush->Release();
            }
            bodyStops->Release();
        }
    }
    // Single whisper-thin optical outer rim (no double white border and no milky upper sheen).
    const D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, st.rimTop},
        {0.18f, st.rimMid},
        {0.68f, st.rimLow},
        {1.00f, st.rimBottom}};
    ID2D1GradientStopCollection* collection = nullptr;
    if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 4, &collection))) {
        ID2D1LinearGradientBrush* brush = nullptr;
        if (SUCCEEDED(target_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(x, y), D2D1::Point2F(x + w * .20f, y + h)), collection, &brush))) {
            target_->DrawRoundedRectangle(outer, brush, 1.f);
            brush->Release();
        }
        collection->Release();
    }
}

void SoftD2DCanvas::FillGlassPanel(
    float x,
    float y,
    float w,
    float h,
    float radius,
    D2D1_COLOR_F topFill,
    D2D1_COLOR_F bottomFill,
    D2D1_COLOR_F topEdgeHighlight,
    D2D1_COLOR_F border) {
    if (!target_ || w <= 0.0f || h <= 0.0f) return;
    const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    D2D1_ROUNDED_RECT rr{
        D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f),
        r,
        r};

    D2D1_COLOR_F shoulder=topFill;
    shoulder.a*=.72f;
    D2D1_GRADIENT_STOP stops[4] = {
        {0.0f, topFill},
        {0.20f, shoulder},
        {0.82f, bottomFill},
        {1.0f, bottomFill}
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 4, &stopCol)) && stopCol) {
        ID2D1LinearGradientBrush* gradBr = nullptr;
        if (SUCCEEDED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(x, y),
                    D2D1::Point2F(x, y + h)),
                stopCol,
                &gradBr)) && gradBr) {
            target_->FillRoundedRectangle(rr, gradBr);
            gradBr->Release();
        }
        stopCol->Release();
    }

    // Double specular edge on cards: crisp top reflection fading down to a whisper at bottom,
    // replacing dull uniform grey borders.
    if (border.a > 0.001f) {
        D2D1_COLOR_F bTop = border;
        bTop.a = std::min(1.0f, border.a * 1.15f);
        D2D1_COLOR_F bMid = border;
        bMid.a = border.a * 0.72f;
        D2D1_COLOR_F bBot = border;
        bBot.a = border.a * 0.50f;
        D2D1_GRADIENT_STOP bStops[3] = {{0.0f, bTop}, {0.32f, bMid}, {1.0f, bBot}};
        ID2D1GradientStopCollection* bCol = nullptr;
        if (SUCCEEDED(target_->CreateGradientStopCollection(bStops, 3, &bCol)) && bCol) {
            ID2D1LinearGradientBrush* bBr = nullptr;
            if (SUCCEEDED(target_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(x, y),
                        D2D1::Point2F(x, y + h)),
                    bCol,
                    &bBr)) && bBr) {
                target_->DrawRoundedRectangle(rr, bBr, 1.0f);
                bBr->Release();
            }
            bCol->Release();
        }
    }

    if (topEdgeHighlight.a > 0.001f && w > r * 2.0f + 4.0f) {
        D2D1_COLOR_F edgeEdge = topEdgeHighlight;
        edgeEdge.a = 0.0f;
        D2D1_GRADIENT_STOP hStops[3] = {
            {0.0f, edgeEdge},
            {0.5f, topEdgeHighlight},
            {1.0f, edgeEdge}
        };
        ID2D1GradientStopCollection* hCol = nullptr;
        if (SUCCEEDED(target_->CreateGradientStopCollection(hStops, 3, &hCol)) && hCol) {
            ID2D1LinearGradientBrush* hBr = nullptr;
            const float xStart = x + r * 0.65f;
            const float xEnd = x + w - r * 0.65f;
            if (SUCCEEDED(target_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(xStart, y + 1.0f),
                        D2D1::Point2F(xEnd, y + 1.0f)),
                    hCol,
                    &hBr)) && hBr) {
                target_->DrawLine(
                    D2D1::Point2F(xStart, y + 1.0f),
                    D2D1::Point2F(xEnd, y + 1.0f),
                    hBr,
                    1.0f);
                hBr->Release();
            }
            hCol->Release();
        }
    }
}

void SoftD2DCanvas::FillCircle(
    float cx,
    float cy,
    float radius,
    D2D1_COLOR_F fill,
    D2D1_COLOR_F border,
    float borderWidth) {
    if (!target_ || radius <= 0.0f) return;
    D2D1_ELLIPSE el{D2D1::Point2F(cx, cy), radius, radius};
    if (fill.a > 0.001f) {
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(fill, &br)) && br) {
            target_->FillEllipse(el, br);
            br->Release();
        }
    }
    if (border.a > 0.001f && borderWidth > 0.0f) {
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(border, &br)) && br) {
            target_->DrawEllipse(el, br, borderWidth);
            br->Release();
        }
    }
}

void SoftD2DCanvas::DrawProgressRing(
    float cx,
    float cy,
    float radius,
    float strokeWidth,
    float fraction,
    D2D1_COLOR_F track,
    D2D1_COLOR_F fill) {
    if (!target_ || !d2dFactory_ || radius <= 0.5f || strokeWidth <= 0.2f) return;
    const D2D1_ELLIPSE el{D2D1::Point2F(cx, cy), radius, radius};
    if (track.a > 0.001f) {
        ID2D1SolidColorBrush* trackBr = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(track, &trackBr)) && trackBr) {
            target_->DrawEllipse(el, trackBr, strokeWidth);
            trackBr->Release();
        }
    }
    const float f = std::clamp(fraction, 0.0f, 1.0f);
    if (f <= 0.005f || fill.a <= 0.001f) return;

    ID2D1SolidColorBrush* fillBr = nullptr;
    if (FAILED(target_->CreateSolidColorBrush(fill, &fillBr)) || !fillBr) return;

    if (f >= 0.996f) {
        target_->DrawEllipse(el, fillBr, strokeWidth);
        fillBr->Release();
        return;
    }

    constexpr float kTwoPi = 6.28318530717958647692f;
    constexpr float kHalfPi = 1.57079632679489661923f;
    const float startAngle = -kHalfPi;
    const float endAngle = startAngle + f * kTwoPi;
    const D2D1_POINT_2F startPt = D2D1::Point2F(cx + radius * std::cos(startAngle), cy + radius * std::sin(startAngle));
    const D2D1_POINT_2F endPt = D2D1::Point2F(cx + radius * std::cos(endAngle), cy + radius * std::sin(endAngle));

    ID2D1PathGeometry* geo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo)) && geo) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(
                endPt,
                D2D1::SizeF(radius, radius),
                0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE,
                f > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();

            ID2D1StrokeStyle* stroke = nullptr;
            D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND);
            d2dFactory_->CreateStrokeStyle(props, nullptr, 0, &stroke);
            target_->DrawGeometry(geo, fillBr, strokeWidth, stroke);
            if (stroke) stroke->Release();
        }
        geo->Release();
    }
    fillBr->Release();
}

void SoftD2DCanvas::FillProgressBar(
    float x,
    float y,
    float w,
    float h,
    float fraction,
    D2D1_COLOR_F track,
    D2D1_COLOR_F fill) {
    if (!target_ || w <= 0.0f || h <= 0.0f) return;
    const float r = h * 0.5f;
    FillRoundedRect(x, y, w, h, r, track);
    const float f = std::clamp(fraction, 0.0f, 1.0f);
    const float fw = w * f;
    if (fw >= 1.5f) {
        const float drawW = std::max(h, fw);
        D2D1_ROUNDED_RECT rr{
            D2D1::RectF(x + 0.5f, y + 0.5f, x + drawW - 0.5f, y + h - 0.5f),
            r,
            r};
        D2D1_COLOR_F startCol = fill;
        startCol.r *= 0.86f;
        startCol.g *= 0.86f;
        startCol.b *= 0.86f;
        D2D1_COLOR_F endCol = fill;
        endCol.r = std::min(1.0f, fill.r * 1.12f);
        endCol.g = std::min(1.0f, fill.g * 1.12f);
        endCol.b = std::min(1.0f, fill.b * 1.12f);
        D2D1_GRADIENT_STOP stops[2] = {{0.0f, startCol}, {1.0f, endCol}};
        ID2D1GradientStopCollection* col = nullptr;
        if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 2, &col)) && col) {
            ID2D1LinearGradientBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(x, y),
                        D2D1::Point2F(x + drawW, y)),
                    col,
                    &br)) && br) {
                target_->FillRoundedRectangle(rr, br);
                br->Release();
            }
            col->Release();
        }
    }
}

void SoftD2DCanvas::DrawLine(
    float x1,
    float y1,
    float x2,
    float y2,
    D2D1_COLOR_F color,
    float width) {
    if (!target_ || color.a <= 0.001f) return;
    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(color, &br)) && br) {
        target_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), br, width);
        br->Release();
    }
}

void SoftD2DCanvas::DrawPulseMark(
    float x,
    float y,
    float size,
    D2D1_COLOR_F color,
    float strokeWidth) {
    if (!target_ || size <= 2.0f || color.a <= 0.001f) return;
    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(target_->CreateSolidColorBrush(color, &br)) || !br) return;
    ID2D1StrokeStyle* style = nullptr;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    if (d2dFactory_) d2dFactory_->CreateStrokeStyle(props, nullptr, 0, &style);
    const D2D1_POINT_2F pts[] = {
        {x + size * 0.06f, y + size * 0.54f},
        {x + size * 0.28f, y + size * 0.54f},
        {x + size * 0.41f, y + size * 0.18f},
        {x + size * 0.59f, y + size * 0.84f},
        {x + size * 0.72f, y + size * 0.54f},
        {x + size * 0.94f, y + size * 0.54f}
    };
    for (size_t i = 0; i + 1 < std::size(pts); ++i) {
        target_->DrawLine(pts[i], pts[i + 1], br, strokeWidth, style);
    }
    if (style) style->Release();
    br->Release();
}

void SoftD2DCanvas::DrawCameraIcon(
    float cx,
    float cy,
    float size,
    bool blocked,
    bool filled,
    D2D1_COLOR_F color,
    D2D1_COLOR_F cutout) {
    if (!target_ || size <= 2.0f || color.a <= 0.001f) return;
    const float s = size;
    const float sw = std::max(1.0f, s * 0.115f);
    const float bodyW = s * 0.62f;
    const float bodyH = s * 0.56f;
    const float bodyX = cx - s * 0.44f;
    const float bodyY = cy - bodyH * 0.5f;
    const float rad = std::max(1.2f, s * 0.14f);

    FillRoundedRect(bodyX, bodyY, bodyW, bodyH, rad,
                    filled ? color : D2DColor(0, 0, 0, 0),
                    filled ? D2DColor(0, 0, 0, 0) : color, sw);

    // Side lens trapezoid/triangle on the right
    if (d2dFactory_) {
        ID2D1PathGeometry* geo = nullptr;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo)) && geo) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geo->Open(&sink)) && sink) {
                const float lx = bodyX + bodyW + s * 0.05f;
                const float rx = cx + s * 0.46f;
                sink->BeginFigure(D2D1::Point2F(lx, cy - s * 0.11f),
                                  filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(D2D1::Point2F(rx, cy - s * 0.25f));
                sink->AddLine(D2D1::Point2F(rx, cy + s * 0.25f));
                sink->AddLine(D2D1::Point2F(lx, cy + s * 0.11f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                sink->Release();
            }
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(color, &br)) && br) {
                if (filled) {
                    target_->FillGeometry(geo, br);
                } else {
                    target_->DrawGeometry(geo, br, sw);
                }
                br->Release();
            }
            geo->Release();
        }
    }

    if (blocked) {
        const float d = s * 0.42f;
        DrawLine(cx - d, cy - d * 0.85f, cx + d, cy + d * 0.85f, cutout, sw * 2.1f);
        DrawLine(cx - d, cy - d * 0.85f, cx + d, cy + d * 0.85f, color, sw * 1.15f);
    }
}

void SoftD2DCanvas::DrawHandyIcon(
    float cx,
    float cy,
    float size,
    D2D1_COLOR_F color) {
    if (!target_ || size <= 2.0f || color.a <= 0.001f) return;
    // Crisp 4-bar voice dictation waveform (recognizably Handy speech-to-text)
    const float barW = std::max(1.4f, size * 0.145f);
    const float gap = size * 0.095f;
    const float totalW = barW * 4.0f + gap * 3.0f;
    const float x0 = cx - totalW * 0.5f;
    const float heights[4] = {0.36f, 0.84f, 0.58f, 0.42f};
    for (int i = 0; i < 4; ++i) {
        const float bh = std::max(2.0f, size * heights[i]);
        const float bx = x0 + i * (barW + gap);
        FillRoundedRect(bx, cy - bh * 0.5f, barW, bh, barW * 0.5f, color);
    }
}

void SoftD2DCanvas::DrawQuickActionIcon(
    float cx,
    float cy,
    float size,
    bool filled,
    D2D1_COLOR_F color) {
    if (!target_ || !d2dFactory_ || size <= 2.0f || color.a <= 0.001f) return;
    // Clean geometric lightning bolt for custom quick action
    const float r = size * 0.46f;
    ID2D1PathGeometry* geo = nullptr;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        sink->BeginFigure(D2D1::Point2F(cx + r * 0.12f, cy - r * 0.96f),
                          filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(cx - r * 0.62f, cy + r * 0.08f));
        sink->AddLine(D2D1::Point2F(cx - r * 0.04f, cy + r * 0.08f));
        sink->AddLine(D2D1::Point2F(cx - r * 0.18f, cy + r * 0.96f));
        sink->AddLine(D2D1::Point2F(cx + r * 0.62f, cy - r * 0.10f));
        sink->AddLine(D2D1::Point2F(cx + r * 0.06f, cy - r * 0.10f));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
    }
    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(color, &br)) && br) {
        if (filled) {
            target_->FillGeometry(geo, br);
        } else {
            target_->DrawGeometry(geo, br, std::max(1.0f, size * 0.11f));
        }
        br->Release();
    }
    geo->Release();
}

// Fallback letter badge when an embedded provider icon resource is unavailable.
void SoftD2DCanvas::DrawLetterBadge(char letter, float cx, float cy, float size, D2D1_COLOR_F color, bool filledDisc, bool dark) {
    if (!d2dFactory_) return;
    const float r = size * 0.48f;
    D2D1_COLOR_F ink = color;
    float letterR = r * 0.50f;
    if (filledDisc) {
        const bool g = letter == 'G';
        const D2D1_COLOR_F disc = g ? (dark ? D2DColor(172, 150, 248) : D2DColor(108, 78, 208))
                                    : (dark ? D2DColor(214, 222, 236) : D2DColor(56, 68, 90));
        FillCircle(cx, cy, r, disc);
        ink = dark ? D2DColor(20, 22, 34) : D2DColor(255, 255, 255);
    } else {
        ID2D1SolidColorBrush* ring = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(color, &ring)) && ring) {
            const float sw = std::max(1.0f, size * 0.085f);
            target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - sw * 0.5f, r - sw * 0.5f), ring, sw);
            ring->Release();
        }
        letterR = r * 0.44f;
    }

    // "C": an arc open to the right (about 45 degrees each way); "G" adds the bar to its lower end.
    ID2D1PathGeometry* geo = nullptr;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || !geo) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        const float k = 0.7071f * letterR;
        sink->BeginFigure(D2D1::Point2F(cx + k, cy - k), D2D1_FIGURE_BEGIN_HOLLOW);
        const D2D1_POINT_2F end = letter == 'G' ? D2D1::Point2F(cx + letterR, cy + letterR * 0.12f) : D2D1::Point2F(cx + k, cy + k);
        sink->AddArc(D2D1::ArcSegment(end, D2D1::SizeF(letterR, letterR), 0.0f,
                                      D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
        if (letter == 'G') sink->AddLine(D2D1::Point2F(cx + letterR * 0.15f, cy + letterR * 0.12f));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
    }
    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(ink, &br)) && br) {
        ID2D1StrokeStyle* style = nullptr;
        d2dFactory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                   D2D1_LINE_JOIN_ROUND), nullptr, 0, &style);
        target_->DrawGeometry(geo, br, std::max(1.2f, size * 0.115f), style);
        if (style) style->Release();
        br->Release();
    }
    geo->Release();
}

void SoftD2DCanvas::DrawAiProviderIcon(
    const char* providerId,
    float cx,
    float cy,
    float size,
    D2D1_COLOR_F color,
    bool originalColor,
    bool filled,
    bool dark) {
    (void)filled;
    if (!target_ || size <= 2.0f || color.a <= 0.001f) return;
    const bool isGemini = providerId && (strcmp(providerId, "antigravity") == 0 || strcmp(providerId, "gemini") == 0);
    const bool isCodex = providerId && strcmp(providerId, "codex") == 0;
    const bool isOpenCode = providerId && strcmp(providerId, "opencode") == 0;

    if (isGemini || isCodex) {
        const UINT resId = isGemini ? 301u : (dark ? 302u : 303u);
        if (const DecodedIconPng* icon = LoadEmbeddedIconPng(resId)) {
            const uint8_t* srcPixels = icon->pbgra.data();
            std::vector<uint8_t> tinted;
            if (!originalColor) {
                tinted.resize(icon->pbgra.size());
                const float rF = std::clamp(color.r, 0.f, 1.f);
                const float gF = std::clamp(color.g, 0.f, 1.f);
                const float bF = std::clamp(color.b, 0.f, 1.f);
                const float aScale = std::clamp(color.a, 0.f, 1.f);
                for (size_t i = 0; i + 3 < icon->pbgra.size(); i += 4) {
                    const float a = (icon->pbgra[i + 3] / 255.0f) * aScale;
                    tinted[i + 0] = static_cast<uint8_t>(std::lround(bF * a * 255.0f));
                    tinted[i + 1] = static_cast<uint8_t>(std::lround(gF * a * 255.0f));
                    tinted[i + 2] = static_cast<uint8_t>(std::lround(rF * a * 255.0f));
                    tinted[i + 3] = static_cast<uint8_t>(std::lround(a * 255.0f));
                }
                srcPixels = tinted.data();
            }

            ID2D1Bitmap* bmp = nullptr;
            const auto props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(target_->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(icon->width), static_cast<UINT32>(icon->height)),
                    srcPixels,
                    static_cast<UINT32>(icon->width * 4),
                    props,
                    &bmp)) && bmp) {
                const float half = size * 0.5f;
                const D2D1_RECT_F dst = D2D1::RectF(cx - half, cy - half, cx + half, cy + half);
                target_->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                bmp->Release();
                return;
            }
        }
        DrawLetterBadge(isGemini ? 'G' : 'C', cx, cy, size, color, originalColor, dark);
        return;
    }

    const float r = size * 0.48f;
    ID2D1SolidColorBrush* br = nullptr;
    const D2D1_COLOR_F col = (isOpenCode && originalColor)
        ? (dark ? D2DColor(96, 165, 250) : D2DColor(37, 99, 235))
        : color;
    if (FAILED(target_->CreateSolidColorBrush(col, &br)) || !br) return;
    if (isOpenCode && d2dFactory_) {
        const float sw = std::max(1.1f, size * 0.13f);
        ID2D1StrokeStyle* style = nullptr;
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        d2dFactory_->CreateStrokeStyle(props, nullptr, 0, &style);
        target_->DrawLine(D2D1::Point2F(cx - r * 0.78f, cy - r * 0.52f), D2D1::Point2F(cx - r * 0.10f, cy), br, sw, style);
        target_->DrawLine(D2D1::Point2F(cx - r * 0.10f, cy), D2D1::Point2F(cx - r * 0.78f, cy + r * 0.52f), br, sw, style);
        target_->DrawLine(D2D1::Point2F(cx + r * 0.08f, cy + r * 0.50f), D2D1::Point2F(cx + r * 0.82f, cy + r * 0.50f), br, sw, style);
        if (style) style->Release();
    } else {
        FillCircle(cx, cy, r * 0.65f, col);
    }
    br->Release();
}

void SoftD2DCanvas::DrawEqualizer(
    float x,
    float y,
    float size,
    float phase,
    D2D1_COLOR_F color,
    bool resting) {
    if (!target_ || size <= 3.0f || color.a <= 0.001f) return;
    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(target_->CreateSolidColorBrush(color, &br)) || !br) return;
    const float barW = std::max(1.5f, size * 0.17f);
    const float gap = (size - barW * 4.0f) / 3.0f;
    const float freqs[4] = {1.0f, 1.48f, 1.18f, 1.72f};
    const float offsets[4] = {0.0f, 1.35f, 2.75f, 4.10f};
    const float restHeights[4] = {0.26f, 0.44f, 0.34f, 0.24f};
    const float minH = size * 0.24f;
    const float maxH = size * 0.88f;
    for (int i = 0; i < 4; ++i) {
        const float bh = resting
            ? (size * restHeights[i])
            : (minH + (maxH - minH) * (0.5f + 0.5f * std::sin(phase * freqs[i] + offsets[i])));
        const float bx = x + static_cast<float>(i) * (barW + gap);
        const float by = y + size - bh;
        const float r = barW * 0.5f;
        const auto rr = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + barW, y + size), r, r);
        target_->FillRoundedRectangle(rr, br);
    }
    br->Release();
}

void SoftD2DCanvas::DrawTextBlock(
    const wchar_t* text,
    D2D1_RECT_F rect,
    D2D1_COLOR_F color,
    float fontPx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign,
    const wchar_t* fontFace,
    bool ellipsis,
    bool tabularNums) {
    if (!target_ || !dwriteFactory_ || !text || !*text || color.a <= 0.001f) return;

    const wchar_t* face = fontFace ? fontFace : CurrentFontFace();
    const float effectiveFontPx = fontFace ? fontPx : (fontPx * UiFontOpticalScale(fontFamily_));
    const std::wstring localeTag = ActiveLocaleTag();
    IDWriteTextFormat* fmt = nullptr;
    HRESULT hr = dwriteFactory_->CreateTextFormat(
        face,
        IsEmbeddedUiFont(face) ? fonts_.Get() : nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        effectiveFontPx,
        localeTag.c_str(),
        &fmt);
    if (FAILED(hr) || !fmt) return;

    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    IDWriteInlineObject* trimmingSign = nullptr;
    if (ellipsis) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(fmt, &trimmingSign))) {
            fmt->SetTrimming(&trimming, trimmingSign);
        }
    }

    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(color, &br)) && br) {
        const UINT32 len = static_cast<UINT32>(wcslen(text));
        if (tabularNums) {
            IDWriteTextLayout* layout = nullptr;
            const float boxW = std::max(1.0f, rect.right - rect.left);
            const float boxH = std::max(1.0f, rect.bottom - rect.top);
            if (SUCCEEDED(dwriteFactory_->CreateTextLayout(text, len, fmt, boxW, boxH, &layout)) && layout) {
                IDWriteTypography* typo = nullptr;
                if (SUCCEEDED(dwriteFactory_->CreateTypography(&typo)) && typo) {
                    DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                    typo->AddFontFeature(feat);
                    DWRITE_TEXT_RANGE range{0, len};
                    layout->SetTypography(typo, range);
                    typo->Release();
                }
                target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                layout->Release();
            }
        } else {
            target_->DrawText(
                text,
                len,
                fmt,
                rect,
                br,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        br->Release();
    }

    if (trimmingSign) trimmingSign->Release();
    fmt->Release();
}

void SoftD2DCanvas::DrawRollingNumber(
    const wchar_t* prevText,
    const wchar_t* currText,
    float progress,
    int direction,
    D2D1_RECT_F rect,
    D2D1_COLOR_F color,
    float fontPx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign) {
    if (!target_ || !dwriteFactory_ || !currText || !*currText) return;
    const float p = std::clamp(progress, 0.0f, 1.0f);
    const std::wstring curr(currText);
    const std::wstring prev(prevText ? prevText : L"");
    const bool animating = (p < 0.999f) && !prev.empty() && prev != curr;

    // Guaranteed tabular-nums: every ASCII digit 0-9 uses identical cell width.
    const float digitW = std::max(1.0f, MeasureText(L"0", fontPx, weight, true));
    auto charWidth = [&](wchar_t ch) -> float {
        if (ch >= L'0' && ch <= L'9') return digitW;
        if (ch == L' ') return std::max(2.0f, fontPx * 0.28f);
        wchar_t buf[2] = {ch, L'\0'};
        return std::max(1.0f, MeasureText(buf, fontPx, weight, true));
    };

    float currTotalW = 0.0f;
    for (wchar_t ch : curr) currTotalW += charWidth(ch);

    const float boxW = std::max(0.0f, rect.right - rect.left);
    const float boxH = std::max(1.0f, rect.bottom - rect.top);
    if (currTotalW > boxW + 2.0f) {
        // Fallback to standard ellipsis-clipped tabular draw when box is too narrow.
        DrawTextBlock(currText, rect, color, fontPx, weight, hAlign,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
        return;
    }

    float startX = rect.left;
    if (hAlign == DWRITE_TEXT_ALIGNMENT_TRAILING) {
        startX = rect.right - currTotalW;
    } else if (hAlign == DWRITE_TEXT_ALIGNMENT_CENTER) {
        startX = rect.left + (boxW - currTotalW) * 0.5f;
    }

    const float slideH = std::max(2.0f, std::min(boxH * 0.34f, fontPx * design::Motion::kRareSlideRatio));
    const float dir = direction >= 0 ? 1.0f : -1.0f;

    float x = startX;
    for (size_t i = 0; i < curr.size(); ++i) {
        const wchar_t ch = curr[i];
        const float cw = charWidth(ch);
        // Align characters from the right so changing 9% -> 10% or 14% -> 15% only shifts changed digits.
        const size_t fromRight = curr.size() - 1 - i;
        const bool hasPrev = animating && (prev.size() > fromRight);
        const wchar_t oldCh = hasPrev ? prev[prev.size() - 1 - fromRight] : L'\0';
        const bool changed = animating && (!hasPrev || oldCh != ch);

        const D2D1_RECT_F cell = D2D1::RectF(x, rect.top, x + cw + 0.5f, rect.bottom);
        if (!changed) {
            wchar_t buf[2] = {ch, L'\0'};
            DrawTextBlock(buf, cell, color, fontPx, weight,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                          nullptr, false, true);
        } else {
            PushClip(x - 1.0f, rect.top, cw + 2.0f, boxH);
            if (oldCh != L'\0') {
                const float oldOff = -dir * p * slideH;
                D2D1_COLOR_F oldCol = color;
                oldCol.a *= std::clamp(1.0f - p * 1.25f, 0.0f, 1.0f);
                if (oldCol.a > 0.01f) {
                    wchar_t buf[2] = {oldCh, L'\0'};
                    DrawTextBlock(buf, D2D1::RectF(cell.left, cell.top + oldOff, cell.right, cell.bottom + oldOff),
                                  oldCol, fontPx, weight,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                  nullptr, false, true);
                }
            }
            const float newOff = dir * (1.0f - p) * slideH;
            D2D1_COLOR_F newCol = color;
            newCol.a *= std::clamp(p * 1.15f, 0.0f, 1.0f);
            if (newCol.a > 0.01f) {
                wchar_t buf[2] = {ch, L'\0'};
                DrawTextBlock(buf, D2D1::RectF(cell.left, cell.top + newOff, cell.right, cell.bottom + newOff),
                              newCol, fontPx, weight,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                              nullptr, false, true);
            }
            PopClip();
        }
        x += cw;
    }
}

void SoftD2DCanvas::DrawCrossfadeText(
    const wchar_t* prevText,
    const wchar_t* currText,
    float progress,
    D2D1_RECT_F rect,
    D2D1_COLOR_F color,
    float fontPx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign) {
    if (!target_ || !dwriteFactory_ || !currText || !*currText) return;
    const float p = std::clamp(progress, 0.0f, 1.0f);
    if (p >= 0.999f || !prevText || !*prevText || wcscmp(prevText, currText) == 0) {
        DrawTextBlock(currText, rect, color, fontPx, weight, hAlign,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
        return;
    }

    const std::wstring curr(currText);
    const std::wstring prev(prevText);
    const float digitW = std::max(1.0f, MeasureText(L"0", fontPx, weight, true));
    auto charWidth = [&](wchar_t ch) -> float {
        if (ch >= L'0' && ch <= L'9') return digitW;
        if (ch == L' ') return std::max(2.0f, fontPx * 0.28f);
        wchar_t buf[2] = {ch, L'\0'};
        return std::max(1.0f, MeasureText(buf, fontPx, weight, true));
    };

    float currTotalW = 0.0f;
    for (wchar_t ch : curr) currTotalW += charWidth(ch);

    const float boxW = std::max(0.0f, rect.right - rect.left);
    if (currTotalW > boxW + 2.0f) {
        D2D1_COLOR_F oldCol = color;
        oldCol.a *= (1.0f - p);
        if (oldCol.a > 0.01f) {
            DrawTextBlock(prevText, rect, oldCol, fontPx, weight, hAlign,
                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
        }
        D2D1_COLOR_F newCol = color;
        newCol.a *= p;
        if (newCol.a > 0.01f) {
            DrawTextBlock(currText, rect, newCol, fontPx, weight, hAlign,
                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
        }
        return;
    }

    float startX = rect.left;
    if (hAlign == DWRITE_TEXT_ALIGNMENT_TRAILING) {
        startX = rect.right - currTotalW;
    } else if (hAlign == DWRITE_TEXT_ALIGNMENT_CENTER) {
        startX = rect.left + (boxW - currTotalW) * 0.5f;
    }

    // Per-digit crossfade: unchanged digits stay motionless at full opacity, only changed digits fade.
    float x = startX;
    for (size_t i = 0; i < curr.size(); ++i) {
        const wchar_t ch = curr[i];
        const float cw = charWidth(ch);
        const size_t fromRight = curr.size() - 1 - i;
        const bool hasPrev = prev.size() > fromRight;
        const wchar_t oldCh = hasPrev ? prev[prev.size() - 1 - fromRight] : L'\0';
        const bool changed = !hasPrev || oldCh != ch;

        const D2D1_RECT_F cell = D2D1::RectF(x, rect.top, x + cw + 0.5f, rect.bottom);
        if (!changed) {
            wchar_t buf[2] = {ch, L'\0'};
            DrawTextBlock(buf, cell, color, fontPx, weight,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                          nullptr, false, true);
        } else {
            if (oldCh != L'\0') {
                D2D1_COLOR_F oldCol = color;
                oldCol.a *= (1.0f - p);
                if (oldCol.a > 0.01f) {
                    wchar_t buf[2] = {oldCh, L'\0'};
                    DrawTextBlock(buf, cell, oldCol, fontPx, weight,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                  nullptr, false, true);
                }
            }
            D2D1_COLOR_F newCol = color;
            newCol.a *= p;
            if (newCol.a > 0.01f) {
                wchar_t buf[2] = {ch, L'\0'};
                DrawTextBlock(buf, cell, newCol, fontPx, weight,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                              nullptr, false, true);
            }
        }
        x += cw;
    }
}

float SoftD2DCanvas::MeasureText(const wchar_t* text, float fontPx, DWRITE_FONT_WEIGHT weight, bool tabularNums) const {
    const wchar_t* face = CurrentFontFace();
    const float effectiveFontPx = fontPx * UiFontOpticalScale(fontFamily_);
    const std::wstring localeTag = ActiveLocaleTag();
    IDWriteTextFormat* format = nullptr;
    if (!dwriteFactory_ || FAILED(dwriteFactory_->CreateTextFormat(
            face, IsEmbeddedUiFont(face) ? fonts_.Get() : nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, effectiveFontPx, localeTag.c_str(), &format))) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    DWRITE_TEXT_METRICS metrics{};
    const UINT32 len = static_cast<UINT32>(wcslen(text));
    if (SUCCEEDED(dwriteFactory_->CreateTextLayout(text, len, format, 2048.0f, effectiveFontPx * 2, &layout))) {
        if (tabularNums) {
            IDWriteTypography* typo = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateTypography(&typo)) && typo) {
                DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                typo->AddFontFeature(feat);
                layout->SetTypography(typo, DWRITE_TEXT_RANGE{0, len});
                typo->Release();
            }
        }
        layout->GetMetrics(&metrics);
        layout->Release();
    }
    format->Release();
    return metrics.width;
}

float SoftD2DCanvas::MeasureWrappedTextHeight(
    const wchar_t* text,
    float maxWidth,
    float fontPx,
    DWRITE_FONT_WEIGHT weight) const {
    if (!text || !*text || maxWidth <= 1.0f) return 0.0f;
    const wchar_t* face = CurrentFontFace();
    const float effectiveFontPx = fontPx * UiFontOpticalScale(fontFamily_);
    if (!dwriteFactory_) return effectiveFontPx * 1.4f;
    const std::wstring localeTag = ActiveLocaleTag();
    IDWriteTextFormat* format = nullptr;
    if (FAILED(dwriteFactory_->CreateTextFormat(
            face, IsEmbeddedUiFont(face) ? fonts_.Get() : nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, effectiveFontPx, localeTag.c_str(), &format)) || !format) {
        return effectiveFontPx * 1.4f;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    IDWriteTextLayout* layout = nullptr;
    DWRITE_TEXT_METRICS metrics{};
    const UINT32 len = static_cast<UINT32>(wcslen(text));
    if (SUCCEEDED(dwriteFactory_->CreateTextLayout(text, len, format, maxWidth, 4096.0f, &layout)) && layout) {
        layout->GetMetrics(&metrics);
        layout->Release();
    }
    format->Release();
    return std::max(effectiveFontPx * 1.3f, metrics.height);
}

void SoftD2DCanvas::DrawWrappedText(
    const wchar_t* text,
    D2D1_RECT_F rect,
    D2D1_COLOR_F color,
    float fontPx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign) {
    if (!target_ || !dwriteFactory_ || !text || !*text || color.a <= 0.001f) return;
    const wchar_t* face = CurrentFontFace();
    const float effectiveFontPx = fontPx * UiFontOpticalScale(fontFamily_);
    const std::wstring localeTag = ActiveLocaleTag();
    IDWriteTextFormat* fmt = nullptr;
    if (FAILED(dwriteFactory_->CreateTextFormat(
            face, IsEmbeddedUiFont(face) ? fonts_.Get() : nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, effectiveFontPx, localeTag.c_str(), &fmt)) || !fmt) {
        return;
    }
    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(color, &br)) && br) {
        target_->DrawText(text, static_cast<UINT32>(wcslen(text)), fmt, rect, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        br->Release();
    }
    fmt->Release();
}

void SoftD2DCanvas::FillMediaGlow(
    float x,
    float y,
    float w,
    float h,
    float radius,
    D2D1_COLOR_F glowColor) {
    if (!target_ || w <= 0.0f || h <= 0.0f || glowColor.a <= 0.001f) return;
    const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    const D2D1_ROUNDED_RECT rr{
        D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), r, r};
    const D2D1_GRADIENT_STOP stops[] = {
        {0.00f, glowColor},
        {0.48f, D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, glowColor.a * 0.42f)},
        {1.00f, D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, 0.0f)}
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 3, &stopCol)) && stopCol) {
        ID2D1RadialGradientBrush* brush = nullptr;
        const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(x + h * 0.65f, y + h * 0.50f),
            D2D1::Point2F(0.0f, 0.0f),
            w * 0.72f,
            h * 1.15f);
        if (SUCCEEDED(target_->CreateRadialGradientBrush(props, stopCol, &brush)) && brush) {
            target_->FillRoundedRectangle(rr, brush);
            brush->Release();
        }
        stopCol->Release();
    }
}

void SoftD2DCanvas::DrawRoundedImage(
    const uint8_t* pbgra,
    int imgW,
    int imgH,
    float x,
    float y,
    float w,
    float h,
    float radius,
    float opacity) {
    if (!target_ || !pbgra || imgW <= 0 || imgH <= 0 || w <= 0.0f || h <= 0.0f || opacity <= 0.005f) return;
    ID2D1Bitmap* bmp = nullptr;
    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target_->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(imgW), static_cast<UINT32>(imgH)),
                                     pbgra, static_cast<UINT32>(imgW * 4), props, &bmp)) || !bmp) {
        return;
    }
    ID2D1BitmapBrush* brush = nullptr;
    const auto brushProps = D2D1::BitmapBrushProperties(
        D2D1_EXTEND_MODE_CLAMP,
        D2D1_EXTEND_MODE_CLAMP,
        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (SUCCEEDED(target_->CreateBitmapBrush(bmp, brushProps, &brush)) && brush) {
        // Aspect-fill (center crop) so non-square covers never stretch.
        const float scale = std::max(w / static_cast<float>(imgW), h / static_cast<float>(imgH));
        const float drawnW = static_cast<float>(imgW) * scale;
        const float drawnH = static_cast<float>(imgH) * scale;
        const float ox = x + (w - drawnW) * 0.5f;
        const float oy = y + (h - drawnH) * 0.5f;
        brush->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
        brush->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(ox, oy));
        const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
        target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
        brush->Release();
    }
    bmp->Release();
}

void SoftD2DCanvas::DrawIcon(
    wchar_t glyph,
    D2D1_RECT_F rect,
    D2D1_COLOR_F color,
    float fontPx) {
    wchar_t buf[2] = {glyph, L'\0'};
    DrawTextBlock(
        buf,
        rect,
        color,
        fontPx,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        L"Segoe Fluent Icons",
        false);
}

void SoftD2DCanvas::DrawVectorIcon(
    icons::IconId id,
    CapsuleIconPack pack,
    float cx,
    float cy,
    float sizePx,
    D2D1_COLOR_F color,
    bool preferFilled) {
    if (!target_ || sizePx <= 1.0f || color.a <= 0.001f) return;
    if (pack != CapsuleIconPack::Fluent &&
        vectorIcons_.Draw(d2dFactory_, target_, id, pack, cx, cy, sizePx, color, preferFilled)) {
        return;
    }
    const auto& spec = icons::GetIconSpec(id);
    const float half = sizePx * 0.56f;
    DrawIcon(spec.fluentGlyph, D2D1::RectF(cx - half, cy - half, cx + half, cy + half), color, sizePx * 0.92f);
}

bool SoftD2DCanvas::DrawExeIcon(
    const std::wstring& exePath,
    float cx,
    float cy,
    float sizePx) {
    if (!target_ || exePath.empty() || sizePx <= 2.0f) return false;
    const int reqPx = std::clamp(static_cast<int>(std::ceil(sizePx * 1.5f)), 16, 48);
    const icons::DecodedExeIcon* icon = icons::ExtractExeIconPbgra(exePath, reqPx);
    if (!icon || icon->pbgra.empty()) return false;
    const float half = sizePx * 0.5f;
    DrawRoundedImage(icon->pbgra.data(), icon->width, icon->height, cx - half, cy - half, sizePx, sizePx, sizePx * 0.16f);
    return true;
}

} // namespace tamado
