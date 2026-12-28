#pragma once

#include "engine/platform/video/video.h"

namespace platform::gfx
{

inline constexpr int kWidescreenBaseWidth = 320;
inline constexpr int kWidescreenBaseHeight = 240;
inline constexpr float kWidescreenAspectFourThirds = 4.0F / 3.0F;
inline constexpr float kWidescreenBaseHorizRange = 256.0F;
inline constexpr int kWidescreenAutoSentinel = -1;

inline constexpr int kWidescreenModeOff = 0;
inline constexpr int kWidescreenModeAuto = 1;
inline constexpr int kWidescreenMode16x10 = 2;
inline constexpr int kWidescreenMode16x9 = 3;
inline constexpr int kWidescreenMode21x9 = 4;
inline constexpr int kWidescreenMode32x9 = 5;

struct WidescreenRequest
{
    int mode = kWidescreenModeAuto;
    int drawable_w = 0;
    int drawable_h = 0;
    PresentRect safe_area{};
    float base_aspect = kWidescreenAspectFourThirds;
    float pixel_aspect_ratio = 1.0F;
    bool integer_scale = false;
    int base_height = kWidescreenBaseHeight;
};

/// Compute the base display aspect ratio for the active console timing and aspect mode.
[[nodiscard]] float ResolveBaseDisplayAspect(AspectMode mode, int disp_horiz, int disp_v_lines,
                                             bool is_pal) noexcept;

/// Compute the extra horizontal columns for a fixed widescreen preset (or kWidescreenAutoSentinel
/// when mode is Auto).
[[nodiscard]] int
ResolveWidescreenPresetExtraCols(int mode,
                                 float base_aspect = kWidescreenAspectFourThirds) noexcept;

struct ExactWideSourceCrop
{
    PresentRect src{};
    float rendered_aspect = 0.0F;
};

/// Return the exact target aspect ratio for an explicit widescreen preset (or 0 for Off/Auto).
[[nodiscard]] float ResolveWidescreenPresetAspect(int mode) noexcept;

/// Compute an exact sub-column overscan source crop and rendered aspect ratio from real 3D
/// overscan geometry without stretching or exposing guard-band columns.
[[nodiscard]] ExactWideSourceCrop ComputeExactWideSourceCrop(int target_logical_w, int base_w,
                                                             int disp_h, int page_y, int scale,
                                                             float base_aspect,
                                                             float desired_aspect) noexcept;

/// Canonical widescreen/ultrawide layout resolver for Off, Auto, and all explicit presets.
[[nodiscard]] WidescreenLayout ResolveWidescreenLayout(const WidescreenRequest& req) noexcept;

/// Scale factor applied to 3D perspective motion travel limits (clamped to [1.0, 4.0]).
[[nodiscard]] float WidescreenMotionTravelScale(int logical_width) noexcept;

/// Resolve the Auto internal resolution scale factor against the visible display dimensions.
[[nodiscard]] unsigned ResolveAutoInternalResScale(int win_w, int win_h, int visible_w,
                                                   int visible_h, AspectMode aspect_mode,
                                                   unsigned cap) noexcept;

} // namespace platform::gfx
