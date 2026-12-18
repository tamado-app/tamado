#include "ui/D2DSurface.h"

#include <algorithm>

namespace tamado {

namespace {

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

} // namespace

D2DSurface::~D2DSurface() {
    Release();
}

void D2DSurface::Release() {
    if (d2dContext_) {
        d2dContext_->SetTarget(nullptr);
    }
    SafeRelease(targetBitmap_);
    SafeRelease(dcompVisual_);
    SafeRelease(dcompTarget_);
    SafeRelease(swapChain_);
    SafeRelease(dcompDevice_);
    SafeRelease(dwriteFactory_);
    SafeRelease(d2dContext_);
    SafeRelease(d2dDevice_);
    SafeRelease(d2dFactory_);
    SafeRelease(dxgiDevice_);
    SafeRelease(d3dDevice_);
    hwnd_ = nullptr;
    width_ = 0;
    height_ = 0;
}

bool D2DSurface::Initialize(HWND hwnd, int width, int height) {
    if (!hwnd) return false;
    width = std::max(1, width);
    height = std::max(1, height);

    if (IsInitialized() && hwnd_ == hwnd) {
        return Resize(width, height);
    }

    Release();
    hwnd_ = hwnd;
    width_ = width;
    height_ = height;

    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &d3dDevice_,
        nullptr,
        nullptr);
    if (SUCCEEDED(hr)) {
        driverTypeName_ = L"Hardware";
    } else {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            &d3dDevice_,
            nullptr,
            nullptr);
        if (FAILED(hr)) {
            Release();
            return false;
        }
        driverTypeName_ = L"WARP";
    }

    hr = d3dDevice_->QueryInterface(IID_PPV_ARGS(&dxgiDevice_));
    if (FAILED(hr)) { Release(); return false; }

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_);
    if (FAILED(hr)) { Release(); return false; }

    hr = d2dFactory_->CreateDevice(dxgiDevice_, &d2dDevice_);
    if (FAILED(hr)) { Release(); return false; }

    hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_);
    if (FAILED(hr)) { Release(); return false; }

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&dwriteFactory_));
    if (FAILED(hr)) { Release(); return false; }

    IDXGIFactory2* dxgiFactory = nullptr;
    hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgiFactory));
    if (FAILED(hr)) { Release(); return false; }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = static_cast<UINT>(width);
    scDesc.Height = static_cast<UINT>(height);
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.SampleDesc.Count = 1;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = dxgiFactory->CreateSwapChainForComposition(dxgiDevice_, &scDesc, nullptr, &swapChain_);
    dxgiFactory->Release();
    if (FAILED(hr)) { Release(); return false; }

    hr = DCompositionCreateDevice(dxgiDevice_, IID_PPV_ARGS(&dcompDevice_));
    if (FAILED(hr)) { Release(); return false; }

    hr = dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_);
    if (FAILED(hr)) { Release(); return false; }

    hr = dcompDevice_->CreateVisual(&dcompVisual_);
    if (FAILED(hr)) { Release(); return false; }

    hr = dcompVisual_->SetContent(swapChain_);
    if (FAILED(hr)) { Release(); return false; }

    hr = dcompTarget_->SetRoot(dcompVisual_);
    if (FAILED(hr)) { Release(); return false; }

    if (!BindTargetBitmap()) {
        Release();
        return false;
    }

    return true;
}

bool D2DSurface::BindTargetBitmap() {
    if (!swapChain_ || !d2dContext_) return false;
    d2dContext_->SetTarget(nullptr);
    SafeRelease(targetBitmap_);

    IDXGISurface* surface = nullptr;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr) || !surface) return false;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    hr = d2dContext_->CreateBitmapFromDxgiSurface(surface, &props, &targetBitmap_);
    surface->Release();
    if (FAILED(hr) || !targetBitmap_) return false;

    d2dContext_->SetTarget(targetBitmap_);
    return true;
}

bool D2DSurface::Resize(int width, int height) {
    width = std::max(1, width);
    height = std::max(1, height);
    if (!IsInitialized()) return false;
    if (width == width_ && height == height_) return true;

    d2dContext_->SetTarget(nullptr);
    SafeRelease(targetBitmap_);

    const HRESULT hr = swapChain_->ResizeBuffers(
        0,
        static_cast<UINT>(width),
        static_cast<UINT>(height),
        DXGI_FORMAT_UNKNOWN,
        0);
    if (FAILED(hr)) return false;

    width_ = width;
    height_ = height;
    return BindTargetBitmap();
}

ID2D1DeviceContext* D2DSurface::BeginDraw() {
    if (!IsInitialized()) return nullptr;
    d2dContext_->BeginDraw();
    d2dContext_->Clear(D2D1::ColorF(0, 0, 0, 0));
    return d2dContext_;
}

bool D2DSurface::EndDrawAndCommit() {
    if (!IsInitialized()) return false;
    const HRESULT hrEnd = d2dContext_->EndDraw();
    if (FAILED(hrEnd)) return false;
    const HRESULT hrPresent = swapChain_->Present(0, 0);
    if (FAILED(hrPresent)) return false;
    if (dcompDevice_) {
        dcompDevice_->Commit();
    }
    return true;
}

} // namespace tamado
