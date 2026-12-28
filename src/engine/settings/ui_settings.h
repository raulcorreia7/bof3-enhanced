#pragma once

namespace runtime
{

inline constexpr int kDefaultHUDOpacity = 45;
inline constexpr int kMetricsHUDOff = 0;
inline constexpr int kMetricsHUDSimple = 1;
inline constexpr int kMetricsHUDDetailed = 2;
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
    // 0 = game (disc + pixel), 1 = pixel, 2 = modern (Inter), 3 = game_hq
    int ui_font = 0;
    int ui_scale_percent = kDefaultUIScalePercent;
    int ui_scale_x_percent = kDefaultUIScalePercent;
    int ui_scale_y_percent = kDefaultUIScalePercent;
    int ui_font_scale_percent = kDefaultUIScalePercent;
};

} // namespace runtime
