#pragma once

#include <d2d1.h>

#include <string>

namespace windock::dock {

struct DockThemeStyle {
    bool useBackdropBlur;
    float blurRadius;
    D2D1_COLOR_F tintColor;
    float tintAlphaBlur;
    float tintAlphaFallback;
    D2D1_COLOR_F topSheenColor;
    D2D1_COLOR_F midSheenColor;
    D2D1_COLOR_F bottomSheenColor;
    D2D1_COLOR_F borderTopColor;
    D2D1_COLOR_F borderMidColor;
    D2D1_COLOR_F borderBottomColor;
    D2D1_COLOR_F innerRimColor;
    D2D1_COLOR_F outerContrastColor;
    float shadowAlpha;
    D2D1_COLOR_F separatorColor;
    D2D1_COLOR_F dotActiveColor;
    D2D1_COLOR_F dotInactiveColor;
    D2D1_COLOR_F dotHaloColor;
    D2D1_COLOR_F hoverTileColor;
    D2D1_COLOR_F tooltipBgColor;
    D2D1_COLOR_F tooltipBorderColor;
    D2D1_COLOR_F tooltipTextColor;
    // Warna khusus kartu PreviewPopup agar judul & thumbnail selalu jelas di atas wallpaper apa pun.
    D2D1_COLOR_F popupBgColor;
    D2D1_COLOR_F popupCardBgColor;
    D2D1_COLOR_F popupCardHoverColor;
    D2D1_COLOR_F popupCardActiveBorderColor;
    D2D1_COLOR_F popupTextColor;
    D2D1_COLOR_F popupSubtextColor;
    // Warna khusus teks, ikon baterai, bayangan kontras, dan separator pada kapsul StatusWidget.
    D2D1_COLOR_F statusTextColor;
    D2D1_COLOR_F statusSubtextColor;
    D2D1_COLOR_F statusTextShadowColor;
    D2D1_COLOR_F statusDividerColor;
};

inline D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float alphaScale) noexcept {
    c.a *= alphaScale;
    return c;
}

inline const DockThemeStyle& GetThemeStyle(const std::wstring& themeId) {
    static constexpr DockThemeStyle kLiquidGlass{
        true,
        20.0f,
        { 232.0f / 255.0f, 242.0f / 255.0f, 255.0f / 255.0f, 1.0f },
        0.19f,
        0.68f,
        { 1.0f, 1.0f, 1.0f, 0.34f },
        { 1.0f, 1.0f, 1.0f, 0.04f },
        { 0.94f, 0.98f, 1.0f, 0.16f },
        { 1.0f, 1.0f, 1.0f, 0.72f },
        { 1.0f, 1.0f, 1.0f, 0.28f },
        { 1.0f, 1.0f, 1.0f, 0.52f },
        { 1.0f, 1.0f, 1.0f, 0.18f },
        { 0.0f, 0.0f, 0.0f, 0.16f },
        0.22f,
        { 18.0f / 255.0f, 26.0f / 255.0f, 40.0f / 255.0f, 0.30f },
        { 18.0f / 255.0f, 22.0f / 255.0f, 32.0f / 255.0f, 0.88f },
        { 18.0f / 255.0f, 22.0f / 255.0f, 32.0f / 255.0f, 0.45f },
        { 1.0f, 1.0f, 1.0f, 0.48f },
        { 1.0f, 1.0f, 1.0f, 0.28f },
        { 246.0f / 255.0f, 250.0f / 255.0f, 255.0f / 255.0f, 0.90f },
        { 1.0f, 1.0f, 1.0f, 0.75f },
        { 18.0f / 255.0f, 24.0f / 255.0f, 36.0f / 255.0f, 0.96f },
        { 238.0f / 255.0f, 244.0f / 255.0f, 255.0f / 255.0f, 0.62f },
        { 1.0f, 1.0f, 1.0f, 0.30f },
        { 1.0f, 1.0f, 1.0f, 0.56f },
        { 0.16f, 0.48f, 0.98f, 0.92f },
        { 16.0f / 255.0f, 22.0f / 255.0f, 34.0f / 255.0f, 0.96f },
        { 52.0f / 255.0f, 64.0f / 255.0f, 84.0f / 255.0f, 0.86f },
        { 1.0f, 1.0f, 1.0f, 0.98f },
        { 0.92f, 0.96f, 1.0f, 0.88f },
        { 0.0f, 0.0f, 0.0f, 0.48f },
        { 1.0f, 1.0f, 1.0f, 0.34f }
    };

    static constexpr DockThemeStyle kClearGlass{
        true,
        11.0f,
        { 1.0f, 1.0f, 1.0f, 1.0f },
        0.09f,
        0.52f,
        { 1.0f, 1.0f, 1.0f, 0.28f },
        { 1.0f, 1.0f, 1.0f, 0.01f },
        { 1.0f, 1.0f, 1.0f, 0.14f },
        { 1.0f, 1.0f, 1.0f, 0.78f },
        { 1.0f, 1.0f, 1.0f, 0.34f },
        { 1.0f, 1.0f, 1.0f, 0.58f },
        { 1.0f, 1.0f, 1.0f, 0.14f },
        { 0.0f, 0.0f, 0.0f, 0.22f },
        0.20f,
        { 1.0f, 1.0f, 1.0f, 0.42f },
        { 1.0f, 1.0f, 1.0f, 0.96f },
        { 1.0f, 1.0f, 1.0f, 0.58f },
        { 0.0f, 0.0f, 0.0f, 0.34f },
        { 1.0f, 1.0f, 1.0f, 0.22f },
        { 22.0f / 255.0f, 26.0f / 255.0f, 36.0f / 255.0f, 0.84f },
        { 1.0f, 1.0f, 1.0f, 0.32f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 20.0f / 255.0f, 26.0f / 255.0f, 38.0f / 255.0f, 0.58f },
        { 1.0f, 1.0f, 1.0f, 0.08f },
        { 1.0f, 1.0f, 1.0f, 0.18f },
        { 0.38f, 0.68f, 1.0f, 0.92f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 0.82f, 0.86f, 0.93f, 0.84f },
        { 1.0f, 1.0f, 1.0f, 0.99f },
        { 0.92f, 0.96f, 1.0f, 0.90f },
        { 0.0f, 0.0f, 0.0f, 0.56f },
        { 1.0f, 1.0f, 1.0f, 0.40f }
    };

    static constexpr DockThemeStyle kFrostedLight{
        true,
        26.0f,
        { 246.0f / 255.0f, 249.0f / 255.0f, 255.0f / 255.0f, 1.0f },
        0.44f,
        0.84f,
        { 1.0f, 1.0f, 1.0f, 0.44f },
        { 1.0f, 1.0f, 1.0f, 0.08f },
        { 1.0f, 1.0f, 1.0f, 0.18f },
        { 1.0f, 1.0f, 1.0f, 0.85f },
        { 1.0f, 1.0f, 1.0f, 0.46f },
        { 1.0f, 1.0f, 1.0f, 0.62f },
        { 1.0f, 1.0f, 1.0f, 0.24f },
        { 0.0f, 0.0f, 0.0f, 0.16f },
        0.20f,
        { 24.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 0.26f },
        { 22.0f / 255.0f, 26.0f / 255.0f, 36.0f / 255.0f, 0.90f },
        { 22.0f / 255.0f, 26.0f / 255.0f, 36.0f / 255.0f, 0.44f },
        { 1.0f, 1.0f, 1.0f, 0.35f },
        { 0.0f, 0.0f, 0.0f, 0.08f },
        { 250.0f / 255.0f, 252.0f / 255.0f, 255.0f / 255.0f, 0.94f },
        { 0.0f, 0.0f, 0.0f, 0.14f },
        { 18.0f / 255.0f, 24.0f / 255.0f, 36.0f / 255.0f, 0.96f },
        { 246.0f / 255.0f, 249.0f / 255.0f, 255.0f / 255.0f, 0.78f },
        { 1.0f, 1.0f, 1.0f, 0.46f },
        { 1.0f, 1.0f, 1.0f, 0.78f },
        { 0.16f, 0.48f, 0.98f, 0.90f },
        { 18.0f / 255.0f, 24.0f / 255.0f, 36.0f / 255.0f, 0.96f },
        { 64.0f / 255.0f, 74.0f / 255.0f, 92.0f / 255.0f, 0.85f },
        { 16.0f / 255.0f, 22.0f / 255.0f, 34.0f / 255.0f, 0.96f },
        { 46.0f / 255.0f, 58.0f / 255.0f, 76.0f / 255.0f, 0.88f },
        { 1.0f, 1.0f, 1.0f, 0.32f },
        { 24.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 0.26f }
    };

    static constexpr DockThemeStyle kFrostedDark{
        true,
        24.0f,
        { 22.0f / 255.0f, 26.0f / 255.0f, 38.0f / 255.0f, 1.0f },
        0.38f,
        0.80f,
        { 1.0f, 1.0f, 1.0f, 0.20f },
        { 1.0f, 1.0f, 1.0f, 0.03f },
        { 1.0f, 1.0f, 1.0f, 0.09f },
        { 1.0f, 1.0f, 1.0f, 0.42f },
        { 1.0f, 1.0f, 1.0f, 0.18f },
        { 1.0f, 1.0f, 1.0f, 0.28f },
        { 1.0f, 1.0f, 1.0f, 0.10f },
        { 0.0f, 0.0f, 0.0f, 0.28f },
        0.28f,
        { 1.0f, 1.0f, 1.0f, 0.28f },
        { 1.0f, 1.0f, 1.0f, 0.96f },
        { 1.0f, 1.0f, 1.0f, 0.54f },
        { 0.0f, 0.0f, 0.0f, 0.22f },
        { 1.0f, 1.0f, 1.0f, 0.16f },
        { 20.0f / 255.0f, 24.0f / 255.0f, 34.0f / 255.0f, 0.90f },
        { 1.0f, 1.0f, 1.0f, 0.24f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 22.0f / 255.0f, 26.0f / 255.0f, 38.0f / 255.0f, 0.72f },
        { 1.0f, 1.0f, 1.0f, 0.08f },
        { 1.0f, 1.0f, 1.0f, 0.17f },
        { 0.36f, 0.66f, 1.0f, 0.92f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 0.74f, 0.79f, 0.88f, 0.86f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 0.80f, 0.85f, 0.93f, 0.88f },
        { 0.0f, 0.0f, 0.0f, 0.36f },
        { 1.0f, 1.0f, 1.0f, 0.28f }
    };

    static constexpr DockThemeStyle kSolidDark{
        false,
        0.0f,
        { 24.0f / 255.0f, 28.0f / 255.0f, 38.0f / 255.0f, 1.0f },
        0.88f,
        0.88f,
        { 1.0f, 1.0f, 1.0f, 0.10f },
        { 1.0f, 1.0f, 1.0f, 0.01f },
        { 1.0f, 1.0f, 1.0f, 0.03f },
        { 1.0f, 1.0f, 1.0f, 0.24f },
        { 1.0f, 1.0f, 1.0f, 0.14f },
        { 1.0f, 1.0f, 1.0f, 0.18f },
        { 1.0f, 1.0f, 1.0f, 0.06f },
        { 0.0f, 0.0f, 0.0f, 0.34f },
        0.30f,
        { 1.0f, 1.0f, 1.0f, 0.24f },
        { 1.0f, 1.0f, 1.0f, 0.96f },
        { 1.0f, 1.0f, 1.0f, 0.54f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f, 0.15f },
        { 20.0f / 255.0f, 24.0f / 255.0f, 34.0f / 255.0f, 0.94f },
        { 1.0f, 1.0f, 1.0f, 0.20f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 22.0f / 255.0f, 26.0f / 255.0f, 36.0f / 255.0f, 0.92f },
        { 1.0f, 1.0f, 1.0f, 0.06f },
        { 1.0f, 1.0f, 1.0f, 0.14f },
        { 0.36f, 0.66f, 1.0f, 0.90f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 0.72f, 0.76f, 0.84f, 0.86f },
        { 0.97f, 0.98f, 1.0f, 0.98f },
        { 0.78f, 0.83f, 0.90f, 0.88f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f, 0.24f }
    };

    if (themeId == L"clear_glass") return kClearGlass;
    if (themeId == L"frosted_light") return kFrostedLight;
    if (themeId == L"frosted_dark") return kFrostedDark;
    if (themeId == L"solid_dark") return kSolidDark;
    return kLiquidGlass;
}

} // namespace windock::dock
