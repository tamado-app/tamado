#pragma once

#include <array>
#include <windows.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include "app/AppConfig.h"

namespace tamado {

inline constexpr wchar_t kFontInter[]           = L"Inter";
inline constexpr wchar_t kFontSegoeUiVariable[] = L"Segoe UI Variable Text";
inline constexpr wchar_t kFontGolosText[]       = L"Golos Text";
inline constexpr wchar_t kFontOnest[]           = L"Onest";
inline constexpr wchar_t kFontIbmPlexSans[]     = L"IBM Plex Sans";
inline constexpr wchar_t kUiFont[]              = L"Segoe UI Variable Text";

inline const wchar_t* UiFontFaceName(UiFontFamily family) {
    switch (family) {
    case UiFontFamily::SegoeUiVariable:
        return kFontSegoeUiVariable;
    case UiFontFamily::GolosText:
        return kFontGolosText;
    case UiFontFamily::Onest:
        return kFontOnest;
    case UiFontFamily::IbmPlexSans:
        return kFontIbmPlexSans;
    case UiFontFamily::Inter:
    default:
        return kFontInter;
    }
}

inline const wchar_t* UiFontDisplayName(UiFontFamily family) {
    switch (family) {
    case UiFontFamily::SegoeUiVariable:
        return L"Segoe UI Variable";
    case UiFontFamily::GolosText:
        return kFontGolosText;
    case UiFontFamily::Onest:
        return kFontOnest;
    case UiFontFamily::IbmPlexSans:
        return kFontIbmPlexSans;
    case UiFontFamily::Inter:
    default:
        return kFontInter;
    }
}

inline constexpr float UiFontOpticalScale(UiFontFamily family) {
    // Segoe UI Variable has a slightly lower x-height than Inter/Onest; +5% matches visual weight.
    return family == UiFontFamily::SegoeUiVariable ? 1.05f : 1.0f;
}

inline bool IsEmbeddedUiFont(const wchar_t* fontFace) {
    if (!fontFace) return true;
    return wcscmp(fontFace, kFontInter) == 0 ||
           wcscmp(fontFace, kFontGolosText) == 0 ||
           wcscmp(fontFace, kFontOnest) == 0 ||
           wcscmp(fontFace, kFontIbmPlexSans) == 0;
}

// App-private fonts (Inter, Golos Text, Onest, IBM Plex Sans). No installation, disk cache, registry changes or network.
class PrivateUiFonts {
public:
    PrivateUiFonts();
    ~PrivateUiFonts();
    PrivateUiFonts(const PrivateUiFonts&) = delete;
    PrivateUiFonts& operator=(const PrivateUiFonts&) = delete;
private:
    std::array<HANDLE, 12> handles_{};
};

class UiFontCollection {
public:
    ~UiFontCollection() { Release(); }
    bool Initialize(IDWriteFactory* factory, bool capsuleOnly = false);
    void Release();
    IDWriteFontCollection* Get() const { return collection_.Get(); }
private:
    Microsoft::WRL::ComPtr<IDWriteFactory5> factory_;
    Microsoft::WRL::ComPtr<IDWriteInMemoryFontFileLoader> loader_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection1> collection_;
};

} // namespace tamado
