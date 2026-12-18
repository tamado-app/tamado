#pragma once

#include <string>
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>

namespace tamado {

class D2DSurface {
public:
    D2DSurface() = default;
    ~D2DSurface();

    D2DSurface(const D2DSurface&) = delete;
    D2DSurface& operator=(const D2DSurface&) = delete;

    bool Initialize(HWND hwnd, int width, int height);
    bool Resize(int width, int height);
    ID2D1DeviceContext* BeginDraw();
    bool EndDrawAndCommit();
    void Release();

    bool IsInitialized() const { return d2dContext_ != nullptr && swapChain_ != nullptr; }
    IDWriteFactory* DWriteFactory() const { return dwriteFactory_; }
    const wchar_t* DriverTypeName() const { return driverTypeName_.c_str(); }

private:
    bool BindTargetBitmap();

    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    std::wstring driverTypeName_ = L"None";

    ID3D11Device* d3dDevice_ = nullptr;
    IDXGIDevice* dxgiDevice_ = nullptr;
    ID2D1Factory1* d2dFactory_ = nullptr;
    ID2D1Device* d2dDevice_ = nullptr;
    ID2D1DeviceContext* d2dContext_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    IDCompositionDevice* dcompDevice_ = nullptr;
    IDCompositionTarget* dcompTarget_ = nullptr;
    IDCompositionVisual* dcompVisual_ = nullptr;
    IDXGISwapChain1* swapChain_ = nullptr;
    ID2D1Bitmap1* targetBitmap_ = nullptr;
};

} // namespace tamado
