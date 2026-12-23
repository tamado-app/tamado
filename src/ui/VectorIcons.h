#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>
#include <windows.h>
#include <d2d1.h>

#include "app/AppConfig.h"
#include "battery/BatteryTypes.h"
#include "ui/VectorIconData.h"

namespace tamado::icons {

// Returns the IconSpec entry for a valid IconId.
const IconSpec& GetIconSpec(IconId id);

// Returns the localized human-readable label for an IconId.
std::wstring GetIconLabel(IconId id);

// Finds an IconId by its stable string key (e.g. "app_terminal"). Returns fallback if not found.
IconId IconIdFromKey(const std::string& key, IconId fallback = IconId::PowerMax);

// Curated 18 user-selectable icons for custom apps & quick action slots.
std::span<const IconId> UserSelectableIcons();

// Helper mappers for device categories, battery links, and system metrics.
IconId IconForDeviceCategory(DeviceCategory category);
IconId IconForBatterySource(BatterySource source);
IconId IconForSystemMetric(const wchar_t* metricId);

// Parses an SVG path 'd' string into a Direct2D path geometry.
// Returns nullptr if path is empty or invalid. Caller owns the returned COM reference.
ID2D1PathGeometry* BuildSvgPathGeometry(ID2D1Factory* factory, const char* svgPath, bool filled);

// Per-canvas Direct2D geometry cache for Phosphor & Lucide icons.
class VectorIconCache {
public:
    ~VectorIconCache() { Release(); }
    VectorIconCache() = default;
    VectorIconCache(const VectorIconCache&) = delete;
    VectorIconCache& operator=(const VectorIconCache&) = delete;

    void Release();

    // Draws a vector icon centered at (cx, cy) with visual bounding size `sizePx`.
    // Returns false if pack == Fluent (caller should draw the Fluent glyph via DirectWrite).
    bool Draw(
        ID2D1Factory* factory,
        ID2D1RenderTarget* target,
        IconId id,
        CapsuleIconPack pack,
        float cx,
        float cy,
        float sizePx,
        D2D1_COLOR_F color,
        bool preferFilled = false);

private:
    ID2D1PathGeometry* GetOrBuild(ID2D1Factory* factory, IconId id, int variant);
    ID2D1StrokeStyle* EnsureRoundStroke(ID2D1Factory* factory);

    ID2D1Factory* boundFactory_ = nullptr;
    ID2D1StrokeStyle* roundStroke_ = nullptr;
    std::map<uint32_t, ID2D1PathGeometry*> geometries_;
};

struct DecodedExeIcon {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pbgra;
};

// Extracts and caches the native icon of an executable/shortcut as 32-bit premultiplied BGRA.
// Safe against GDI/USER leaks (HICON destroyed immediately). Returns nullptr if unavailable.
const DecodedExeIcon* ExtractExeIconPbgra(const std::wstring& commandOrPath, int targetPx = 32);

} // namespace tamado::icons
