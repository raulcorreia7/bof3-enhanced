#pragma once

#include "platform/video/video.h"

namespace platform::gfx
{

inline constexpr int kWidescreenBaseWidth = 320;
inline constexpr float kWidescreenAspectFourThirds = 4.0F / 3.0F;
inline constexpr float kWidescreenBaseHorizRange = 256.0F;
inline constexpr int kWidescreenAutoSentinel = -1;

inline constexpr int kWidescreenModeOff = 0;
inline constexpr int kWidescreenMode16x10 = 1;
inline constexpr int kWidescreenMode16x9 = 2;
inline constexpr int kWidescreenMode21x9 = 3;
inline constexpr int kWidescreenModeAuto = 4;
inline constexpr int kWidescreenMode18x9 = 5;
inline constexpr int kWidescreenMode32x10 = 6;
inline constexpr int kWidescreenMode32x9 = 7;

struct WidescreenRequest
{
    int mode = kWidescreenModeAuto;
    int drawable_w = 0;
    int drawable_h = 0;
    PresentRect safe_area{};
    float base_aspect = kWidescreenAspectFourThirds;
    float pixel_aspect_ratio = 1.0F;
};

/// Compute the base display aspect ratio for the active console timing and aspect mode.
[[nodiscard]] float ResolveBaseDisplayAspect(AspectMode mode, int disp_horiz, int disp_v_lines,
                                             bool is_pal) noexcept;

/// Compute the extra horizontal columns for a fixed widescreen preset (or kWidescreenAutoSentinel
/// when mode is Auto).
[[nodiscard]] int
ResolveWidescreenPresetExtraCols(int mode,
                                 float base_aspect = kWidescreenAspectFourThirds) noexcept;

/// Canonical widescreen/ultrawide layout resolver for Off, Auto, and all explicit presets.
[[nodiscard]] WidescreenLayout ResolveWidescreenLayout(const WidescreenRequest& req) noexcept;

/// Scale factor applied to 3D perspective motion travel limits (clamped to [1.0, 2.0]).
[[nodiscard]] float WidescreenMotionTravelScale(int logical_width) noexcept;

} // namespace platform::gfx
