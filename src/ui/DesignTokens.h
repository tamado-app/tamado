#pragma once

#include <algorithm>
#include <cstdint>
#include <windows.h>
#include <d2d1.h>

#include "app/AppConfig.h"

namespace tamado::design {

inline constexpr D2D1_COLOR_F Rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1_COLOR_F{
        static_cast<float>(r) / 255.0f,
        static_cast<float>(g) / 255.0f,
        static_cast<float>(b) / 255.0f,
        a
    };
}

inline constexpr D2D1_COLOR_F FromColorRef(COLORREF c, float a = 1.0f) {
    return Rgba(GetRValue(c), GetGValue(c), GetBValue(c), a);
}

// ---- Spacing & Radii (DIP) -------------------------------------------------

struct Radii {
    static constexpr float kPopupShell = 16.0f;
    static constexpr float kPopover    = 14.0f;
    static constexpr float kTooltip    = 10.0f;
    static constexpr float kCard       = 12.0f;
    static constexpr float kSubCard    = 10.0f;
    static constexpr float kPill       = 16.0f;
    static constexpr float kControl    = 8.0f;
    static constexpr float kCapsule    = 10.0f;
};

struct Spacing {
    static constexpr float kShellInset   = 12.0f;
    static constexpr float kSectionGap   = 10.0f;
    static constexpr float kCardPadding  = 11.0f;
    static constexpr float kItemGap      = 8.0f;
    static constexpr float kTightGap     = 6.0f;
};

// ---- Typography Scale (DIP) ------------------------------------------------

struct TypeScale {
    static constexpr float kHero    = 24.0f;
    static constexpr float kValue   = 18.0f;
    static constexpr float kStat    = 16.0f;
    static constexpr float kTitle   = 14.0f;
    static constexpr float kBody    = 13.0f;
    static constexpr float kSection = 12.0f;
    static constexpr float kCaption = 11.0f;
    static constexpr float kCapsule = 11.5f;
};

// ---- Motion Durations & Spring Bounce --------------------------------------

struct Motion {
    static constexpr uint32_t kHoverMs          = 120;
    static constexpr uint32_t kPressMs          = 80;
    static constexpr uint32_t kActiveMs         = 150;
    static constexpr uint32_t kTooltipFadeMs    = 120;
    static constexpr uint32_t kNumberFadeMs     = 180; // Capsule & frequent sensors
    static constexpr uint32_t kNumberSlideMs    = 220; // Rare important numbers (~30% shift)
    static constexpr uint32_t kBarTransitionMs  = 210;
    static constexpr uint32_t kPopoverOpenMs    = 220;
    static constexpr float    kPopoverBounce    = 0.08f;
    static constexpr float    kRareSlideRatio   = 0.30f;
};

// ---- Complete Theme Palette ------------------------------------------------

struct SurfaceTokens {
    D2D1_COLOR_F shellSolid{};      // Solid fallback / CleanSolid shell fill
    D2D1_COLOR_F shellTop{};        // Top gradient tint for glass styles (alpha scaled by density)
    D2D1_COLOR_F shellMid{};
    D2D1_COLOR_F shellBottom{};
    D2D1_COLOR_F sheenTop{};        // Delicate top optical glass sheen
    D2D1_COLOR_F sheenMid{};
    D2D1_COLOR_F rimTop{};          // Specular outer rim (top-left)
    D2D1_COLOR_F rimMid{};
    D2D1_COLOR_F rimLow{};
    D2D1_COLOR_F rimBottom{};

    D2D1_COLOR_F card{};            // Primary card resting surface
    D2D1_COLOR_F cardHover{};       // Interactive card hover surface
    D2D1_COLOR_F cardPress{};       // Interactive card pressed surface
    D2D1_COLOR_F cardBorder{};      // Subtle neutral specular border (0 alpha in CleanSolid dark)
    D2D1_COLOR_F subCard{};         // Recessed micro-tile / sub-card surface
    D2D1_COLOR_F controlRest{};     // Resting pill/control fill
    D2D1_COLOR_F controlHover{};    // Hover fill for icon buttons / rows
    D2D1_COLOR_F controlPress{};    // Press fill for icon buttons / rows
    D2D1_COLOR_F separator{};       // Hairline divider
    D2D1_COLOR_F track{};           // Slider / progress bar track
    D2D1_COLOR_F tooltipBg{};       // Custom tooltip surface
    D2D1_COLOR_F tooltipBorder{};   // Custom tooltip rim
    D2D1_COLOR_F popoverBg{};       // Native floating popover base surface
    D2D1_COLOR_F popoverBorder{};   // Native floating popover specular rim

    float vibrancyBoost = 1.0f;     // Saturation multiplier for Liquid Glass (>1.0)
    float refractionPx  = 0.0f;     // Edge lens width in DIP for Liquid Glass
};

struct TextTokens {
    D2D1_COLOR_F primary{};
    D2D1_COLOR_F secondary{};
    D2D1_COLOR_F muted{};
    D2D1_COLOR_F disabled{};
    D2D1_COLOR_F onAccent{};
};

struct SemanticTokens {
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentSoft{};      // Quiet active state tint (no colored outline)
    D2D1_COLOR_F good{};
    D2D1_COLOR_F goodSoft{};
    D2D1_COLOR_F warning{};
    D2D1_COLOR_F warningSoft{};
    D2D1_COLOR_F critical{};
    D2D1_COLOR_F criticalSoft{};
};

struct Palette {
    SurfaceTokens surface;
    TextTokens text;
    SemanticTokens semantic;
    bool dark = true;
    bool highContrast = false;
    ThemeStyle style = ThemeStyle::LiquidGlassLite;
};

inline bool IsColorLight(COLORREF color) {
    const int luma = GetRValue(color) * 299 + GetGValue(color) * 587 + GetBValue(color) * 114;
    return luma >= 158000;
}

inline Palette ResolvePalette(ThemeStyle style, bool dark, bool highContrast, COLORREF accentRef) {
    Palette p{};
    p.dark = dark;
    p.highContrast = highContrast;
    p.style = style;

    // 1. Text tokens (high readability, >= 4.5:1 for captions on resting cards)
    if (highContrast) {
        const COLORREF fg = GetSysColor(COLOR_WINDOWTEXT);
        const COLORREF bg = GetSysColor(COLOR_WINDOW);
        const COLORREF hi = GetSysColor(COLOR_HIGHLIGHT);
        const COLORREF hiTxt = GetSysColor(COLOR_HIGHLIGHTTEXT);
        p.text.primary   = FromColorRef(fg, 1.0f);
        p.text.secondary = FromColorRef(fg, 0.90f);
        p.text.muted     = FromColorRef(fg, 0.78f);
        p.text.disabled  = FromColorRef(GetSysColor(COLOR_GRAYTEXT), 1.0f);
        p.text.onAccent  = FromColorRef(hiTxt, 1.0f);

        p.semantic.accent       = FromColorRef(hi, 1.0f);
        p.semantic.accentSoft   = FromColorRef(hi, 0.25f);
        p.semantic.good         = dark ? Rgba(80, 240, 140, 1.0f) : Rgba(0, 110, 40, 1.0f);
        p.semantic.goodSoft     = dark ? Rgba(80, 240, 140, 0.24f) : Rgba(0, 110, 40, 0.16f);
        p.semantic.warning      = dark ? Rgba(255, 212, 70, 1.0f) : Rgba(150, 82, 0, 1.0f);
        p.semantic.warningSoft  = dark ? Rgba(255, 212, 70, 0.24f) : Rgba(150, 82, 0, 0.16f);
        p.semantic.critical     = dark ? Rgba(255, 110, 110, 1.0f) : Rgba(190, 20, 30, 1.0f);
        p.semantic.criticalSoft = dark ? Rgba(255, 110, 110, 0.24f) : Rgba(190, 20, 30, 0.16f);

        p.surface.shellSolid    = FromColorRef(bg, 1.0f);
        p.surface.card          = FromColorRef(bg, 1.0f);
        p.surface.cardHover     = FromColorRef(hi, 0.18f);
        p.surface.cardPress     = FromColorRef(hi, 0.28f);
        p.surface.cardBorder    = FromColorRef(fg, 0.85f);
        p.surface.subCard       = FromColorRef(bg, 1.0f);
        p.surface.controlRest   = FromColorRef(bg, 1.0f);
        p.surface.controlHover  = FromColorRef(hi, 0.22f);
        p.surface.controlPress  = FromColorRef(hi, 0.34f);
        p.surface.separator     = FromColorRef(fg, 0.65f);
        p.surface.track         = FromColorRef(fg, 0.30f);
        p.surface.tooltipBg     = FromColorRef(bg, 1.0f);
        p.surface.tooltipBorder = FromColorRef(fg, 1.0f);
        p.surface.popoverBg     = FromColorRef(bg, 1.0f);
        p.surface.popoverBorder = FromColorRef(fg, 1.0f);
        return p;
    }

    if (dark) {
        p.text.primary   = Rgba(245, 247, 251, 0.97f);
        p.text.secondary = Rgba(186, 193, 208, 0.90f);
        p.text.muted     = Rgba(150, 158, 176, 0.86f);
        p.text.disabled  = Rgba(150, 158, 176, 0.42f);
    } else {
        p.text.primary   = Rgba(20, 23, 32, 0.96f);
        p.text.secondary = Rgba(68, 75, 92, 0.90f);
        p.text.muted     = Rgba(92, 100, 118, 0.88f);
        p.text.disabled  = Rgba(92, 100, 118, 0.44f);
    }
    p.text.onAccent = IsColorLight(accentRef) ? Rgba(16, 18, 24, 0.98f) : Rgba(255, 255, 255, 0.98f);

    // 2. Semantic tokens
    p.semantic.accent       = FromColorRef(accentRef, 1.0f);
    p.semantic.accentSoft   = FromColorRef(accentRef, dark ? 0.16f : 0.13f);
    p.semantic.good         = dark ? Rgba(74, 222, 128, 0.96f) : Rgba(21, 128, 61, 0.96f);
    p.semantic.goodSoft     = dark ? Rgba(74, 222, 128, 0.18f) : Rgba(21, 128, 61, 0.13f);
    p.semantic.warning      = dark ? Rgba(251, 191, 36, 0.96f) : Rgba(180, 83, 9, 0.96f);
    p.semantic.warningSoft  = dark ? Rgba(251, 191, 36, 0.18f) : Rgba(180, 83, 9, 0.13f);
    p.semantic.critical     = dark ? Rgba(248, 113, 113, 0.96f) : Rgba(220, 38, 38, 0.96f);
    p.semantic.criticalSoft = dark ? Rgba(248, 113, 113, 0.20f) : Rgba(220, 38, 38, 0.13f);

    // 3. Surface tokens per style (Stage 8 Pass 3.5: clean optical depth, zero milky borders, crisp light theme)
    auto& s = p.surface;
    s.controlHover = dark ? Rgba(255, 255, 255, 0.090f) : Rgba(15, 23, 42, 0.085f);
    s.controlPress = dark ? Rgba(255, 255, 255, 0.145f) : Rgba(15, 23, 42, 0.130f);
    s.separator    = dark ? Rgba(255, 255, 255, 0.070f) : Rgba(15, 23, 42, 0.085f);
    s.track        = dark ? Rgba(255, 255, 255, 0.135f) : Rgba(15, 23, 42, 0.125f);

    switch (style) {
    case ThemeStyle::CleanSolid:
        s.shellSolid    = dark ? Rgba(16, 18, 22, 1.0f)     : Rgba(235, 239, 246, 1.0f);
        s.card          = dark ? Rgba(25, 28, 35, 1.0f)     : Rgba(255, 255, 255, 1.0f);
        s.cardHover     = dark ? Rgba(33, 37, 46, 1.0f)     : Rgba(248, 250, 253, 1.0f);
        s.cardPress     = dark ? Rgba(39, 44, 54, 1.0f)     : Rgba(240, 244, 250, 1.0f);
        s.cardBorder    = dark ? Rgba(255, 255, 255, 0.0f)  : Rgba(15, 23, 42, 0.075f);
        s.subCard       = dark ? Rgba(32, 36, 45, 1.0f)     : Rgba(243, 246, 251, 1.0f);
        s.controlRest   = dark ? Rgba(35, 39, 49, 1.0f)     : Rgba(233, 238, 246, 1.0f);
        s.tooltipBg     = dark ? Rgba(28, 32, 41, 0.99f)    : Rgba(255, 255, 255, 0.99f);
        s.tooltipBorder = dark ? Rgba(255, 255, 255, 0.08f) : Rgba(15, 23, 42, 0.11f);
        // Elevated tone step so popovers clearly separate over #191C23 / #FFFFFF cards.
        s.popoverBg     = dark ? Rgba(30, 34, 43, 1.0f)     : Rgba(255, 255, 255, 1.0f);
        s.popoverBorder = dark ? Rgba(255, 255, 255, 0.085f): Rgba(15, 23, 42, 0.115f);
        break;

    case ThemeStyle::Win11Hybrid:
        s.shellSolid    = dark ? Rgba(24, 27, 34, 1.0f)     : Rgba(238, 242, 249, 1.0f);
        s.shellTop      = dark ? Rgba(24, 27, 34, 0.96f)    : Rgba(246, 249, 254, 0.96f);
        s.shellMid      = s.shellTop;
        s.shellBottom   = s.shellTop;
        s.card          = dark ? Rgba(255, 255, 255, 0.055f): Rgba(255, 255, 255, 0.74f);
        s.cardHover     = dark ? Rgba(255, 255, 255, 0.090f): Rgba(255, 255, 255, 0.90f);
        s.cardPress     = dark ? Rgba(255, 255, 255, 0.125f): Rgba(238, 243, 251, 0.94f);
        s.cardBorder    = dark ? Rgba(255, 255, 255, 0.055f): Rgba(15, 23, 42, 0.070f);
        s.subCard       = dark ? Rgba(255, 255, 255, 0.045f): Rgba(15, 23, 42, 0.045f);
        s.controlRest   = dark ? Rgba(255, 255, 255, 0.068f): Rgba(15, 23, 42, 0.055f);
        s.tooltipBg     = dark ? Rgba(30, 33, 42, 0.97f)    : Rgba(252, 253, 255, 0.98f);
        s.tooltipBorder = dark ? Rgba(255, 255, 255, 0.09f) : Rgba(15, 23, 42, 0.11f);
        s.popoverBg     = dark ? Rgba(26, 29, 37, 0.92f)    : Rgba(251, 253, 255, 0.94f);
        s.popoverBorder = dark ? Rgba(255, 255, 255, 0.09f) : Rgba(15, 23, 42, 0.11f);
        break;

    case ThemeStyle::LiquidGlass:
        s.shellSolid    = dark ? Rgba(13, 17, 26, 1.0f)     : Rgba(238, 243, 250, 1.0f);
        s.shellTop      = dark ? Rgba(13, 17, 27, 0.94f)    : Rgba(248, 250, 255, 0.90f);
        s.shellMid      = dark ? Rgba(10, 14, 23, 0.89f)    : Rgba(242, 246, 253, 0.84f);
        s.shellBottom   = dark ? Rgba(8, 12, 20, 0.85f)     : Rgba(236, 242, 251, 0.80f);
        s.sheenTop      = Rgba(255, 255, 255, 0.0f);        // No milky wash over top cards
        s.sheenMid      = Rgba(255, 255, 255, 0.0f);
        s.rimTop        = dark ? Rgba(255, 255, 255, 0.100f): Rgba(255, 255, 255, 0.62f);
        s.rimMid        = dark ? Rgba(220, 236, 255, 0.035f): Rgba(15, 23, 42, 0.065f);
        s.rimLow        = dark ? Rgba(255, 255, 255, 0.014f): Rgba(15, 23, 42, 0.065f);
        s.rimBottom     = dark ? Rgba(190, 220, 255, 0.042f): Rgba(15, 23, 42, 0.105f);
        s.card          = dark ? Rgba(255, 255, 255, 0.068f): Rgba(255, 255, 255, 0.66f);
        s.cardHover     = dark ? Rgba(255, 255, 255, 0.108f): Rgba(255, 255, 255, 0.84f);
        s.cardPress     = dark ? Rgba(255, 255, 255, 0.145f): Rgba(238, 243, 251, 0.90f);
        s.cardBorder    = dark ? Rgba(255, 255, 255, 0.0f)  : Rgba(15, 23, 42, 0.062f);
        s.subCard       = dark ? Rgba(255, 255, 255, 0.048f): Rgba(15, 23, 42, 0.048f);
        s.controlRest   = dark ? Rgba(255, 255, 255, 0.075f): Rgba(15, 23, 42, 0.058f);
        s.tooltipBg     = dark ? Rgba(17, 21, 31, 0.96f)    : Rgba(251, 252, 255, 0.97f);
        s.tooltipBorder = dark ? Rgba(255, 255, 255, 0.09f) : Rgba(15, 23, 42, 0.11f);
        s.popoverBg     = dark ? Rgba(14, 18, 28, 0.90f)    : Rgba(249, 251, 255, 0.92f);
        s.popoverBorder = dark ? Rgba(255, 255, 255, 0.09f) : Rgba(15, 23, 42, 0.11f);
        s.vibrancyBoost = dark ? 1.34f : 1.24f;
        s.refractionPx  = 10.0f;
        break;

    case ThemeStyle::LiquidGlassLite:
    default:
        s.shellSolid    = dark ? Rgba(14, 17, 23, 1.0f)     : Rgba(238, 243, 250, 1.0f);
        s.shellTop      = dark ? Rgba(13, 16, 24, 0.94f)    : Rgba(247, 250, 255, 0.91f);
        s.shellMid      = dark ? Rgba(11, 14, 21, 0.90f)    : Rgba(242, 246, 253, 0.86f);
        s.shellBottom   = dark ? Rgba(9, 12, 19, 0.86f)     : Rgba(236, 242, 251, 0.82f);
        s.sheenTop      = Rgba(255, 255, 255, 0.0f);        // No milky wash over top cards
        s.sheenMid      = Rgba(255, 255, 255, 0.0f);
        s.rimTop        = dark ? Rgba(255, 255, 255, 0.085f): Rgba(255, 255, 255, 0.56f);
        s.rimMid        = dark ? Rgba(255, 255, 255, 0.032f): Rgba(15, 23, 42, 0.062f);
        s.rimLow        = dark ? Rgba(255, 255, 255, 0.015f): Rgba(15, 23, 42, 0.062f);
        s.rimBottom     = dark ? Rgba(196, 216, 255, 0.040f): Rgba(15, 23, 42, 0.100f);
        s.card          = dark ? Rgba(255, 255, 255, 0.056f): Rgba(255, 255, 255, 0.72f);
        s.cardHover     = dark ? Rgba(255, 255, 255, 0.095f): Rgba(255, 255, 255, 0.88f);
        s.cardPress     = dark ? Rgba(255, 255, 255, 0.135f): Rgba(238, 243, 251, 0.92f);
        s.cardBorder    = dark ? Rgba(255, 255, 255, 0.0f)  : Rgba(15, 23, 42, 0.064f);
        s.subCard       = dark ? Rgba(255, 255, 255, 0.044f): Rgba(15, 23, 42, 0.046f);
        s.controlRest   = dark ? Rgba(255, 255, 255, 0.072f): Rgba(15, 23, 42, 0.056f);
        s.tooltipBg     = dark ? Rgba(18, 21, 29, 0.96f)    : Rgba(251, 253, 255, 0.98f);
        s.tooltipBorder = dark ? Rgba(255, 255, 255, 0.080f): Rgba(15, 23, 42, 0.11f);
        s.popoverBg     = dark ? Rgba(14, 17, 25, 0.92f)    : Rgba(249, 251, 255, 0.93f);
        s.popoverBorder = dark ? Rgba(255, 255, 255, 0.085f): Rgba(15, 23, 42, 0.11f);
        break;
    }

    return p;
}

} // namespace tamado::design
