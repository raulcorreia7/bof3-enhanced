#pragma once

namespace runtime
{

inline constexpr int kDefaultHUDOpacity = 45;
inline constexpr int kMetricsHUDOff = 0;
inline constexpr int kMetricsHUDSimple = 1;
inline constexpr int kMetricsHUDDetailed = 2;
inline constexpr int kClassicUIFont = 0;
inline constexpr int kModernUIFont = 2;
inline constexpr int kUILayoutModern = 0;
inline constexpr int kUILayoutCompact = 1;
inline constexpr int kUILayoutHandheld = 2;
inline constexpr int kUILayoutClassic = 3;
inline constexpr int kDefaultUILayoutStyle = kUILayoutModern;
inline constexpr int kUIThemeMidnightSlate = 0;
inline constexpr int kUIThemeChrysmAzure = 1;
inline constexpr int kUIThemeWarmPaper = 2;
inline constexpr int kUIThemeHighContrast = 3;
inline constexpr int kDefaultUIThemeStyle = kUIThemeMidnightSlate;
inline constexpr int kUIMotionInstant = 0;
inline constexpr int kUIMotionCrisp = 1;
inline constexpr int kUIMotionFluid = 2;
inline constexpr int kDefaultUIMotionFeel = kUIMotionCrisp;
inline constexpr int kDefaultUIScalePercent = 100;
inline constexpr int kMinUIScalePercent = 75;
inline constexpr int kMaxUIScalePercent = 200;
inline constexpr int kUIScaleStepPercent = 5;
inline constexpr int kMinUIAxisScalePercent = 75;
inline constexpr int kMaxUIAxisScalePercent = 150;
inline constexpr int kHardMinUIAxisScalePercent = 50;
inline constexpr int kHardMaxUIAxisScalePercent = 200;

struct UISettings
{
    bool flash_reduction = false;
    int metrics_hud_mode = kMetricsHUDOff;
    int hud_opacity = kDefaultHUDOpacity;
    int hud_corner = 0;
    int ui_font = kModernUIFont;
    int layout_style = kDefaultUILayoutStyle;
    int theme_style = kDefaultUIThemeStyle;
    int motion_feel = kDefaultUIMotionFeel;
    int ui_scale_percent = kDefaultUIScalePercent;
    int ui_scale_x_percent = kDefaultUIScalePercent;
    int ui_scale_y_percent = kDefaultUIScalePercent;
    int ui_font_scale_percent = kDefaultUIScalePercent;

    bool operator==(const UISettings&) const = default;
};

} // namespace runtime
