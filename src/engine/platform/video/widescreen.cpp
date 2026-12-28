#include "engine/platform/video/widescreen.h"

#include "compat/psx/gpu/video.h"
#include "engine/core/math/math.h"
#include "engine/platform/video/video.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace platform::gfx
{
namespace
{

// Minimum gain above base aspect before expanding columns, preventing near-4:3 jitter.
constexpr double kWidescreenMinAspectGain = 0.025;
// Maximum relative mismatch allowed for auto-fill to absorb sub-column rounding only.
constexpr double kWidescreenAutoFillTolerance = 0.02;
constexpr double kUltrawideAspectThreshold = 2.3;
constexpr double kHalf = 0.5;
constexpr int kMaxMotionTravelFactor = 4;

struct PresetRatio
{
    int width = 0;
    int height = 0;
};

[[nodiscard]] PresentRect ClampSafeAreaToDrawable(PresentRect safe, int drawable_w,
                                                  int drawable_h) noexcept
{
    if (safe.w <= 0 || safe.h <= 0)
    {
        return {0, 0, drawable_w, drawable_h};
    }
    const std::int64_t left = std::clamp<std::int64_t>(safe.x, 0, drawable_w);
    const std::int64_t top = std::clamp<std::int64_t>(safe.y, 0, drawable_h);
    const std::int64_t right =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(safe.x) + safe.w, 0, drawable_w);
    const std::int64_t bottom =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(safe.y) + safe.h, 0, drawable_h);
    if (right <= left || bottom <= top)
    {
        return {0, 0, drawable_w, drawable_h};
    }
    return {static_cast<int>(left), static_cast<int>(top), static_cast<int>(right - left),
            static_cast<int>(bottom - top)};
}

[[nodiscard]] PresetRatio RatioForExplicitMode(int mode) noexcept
{
    constexpr std::array<std::pair<int, PresetRatio>, 4> kPresets = {{
        {kWidescreenMode16x10, {1600, 1000}},
        {kWidescreenMode16x9, {1600, 900}},
        {kWidescreenMode21x9, {2100, 900}},
        {kWidescreenMode32x9, {3200, 900}},
    }};
    for (const auto& [preset_mode, ratio] : kPresets)
    {
        if (preset_mode == mode)
        {
            return ratio;
        }
    }
    return {};
}

[[nodiscard]] bool ValidRequestDimensions(const WidescreenRequest& req) noexcept
{
    return req.drawable_w > 0 && req.drawable_h > 0 && std::isfinite(req.base_aspect) &&
           req.base_aspect > 0.0F && std::isfinite(req.pixel_aspect_ratio) &&
           req.pixel_aspect_ratio > 0.0F;
}

[[nodiscard]] WidescreenLayout ComputeAutoLayout(const WidescreenRequest& req) noexcept
{
    if (!ValidRequestDimensions(req))
    {
        return {};
    }
    const PresentRect eff = ClampSafeAreaToDrawable(req.safe_area, req.drawable_w, req.drawable_h);
    const double effective_aspect = (static_cast<double>(eff.w) / static_cast<double>(eff.h)) *
                                    static_cast<double>(req.pixel_aspect_ratio);
    const auto base = static_cast<double>(req.base_aspect);
    WidescreenLayout out{};
    out.logical_width = kWidescreenBaseWidth;
    out.effective_aspect = static_cast<float>(effective_aspect);
    out.rendered_aspect = static_cast<float>(base);
    if (effective_aspect < 1.0)
    {
        out.category = WidescreenCategory::Portrait;
    }

    if (req.integer_scale)
    {
        const int base_h = std::max(1, req.base_height);
        const int scale = std::max(1, eff.h / base_h);
        const int target_logical_w = eff.w / scale;
        if (target_logical_w <= kWidescreenBaseWidth)
        {
            return out;
        }
        const int raw_extra_int = (target_logical_w - kWidescreenBaseWidth) / 2;
        const bool aspect_clamped = raw_extra_int > psx::kMaxWidescreenExtraCols;
        out.extra_cols = std::clamp(raw_extra_int, 0, psx::kMaxWidescreenExtraCols);
        out.logical_width = kWidescreenBaseWidth + (2 * out.extra_cols);
        out.motion_travel_scale = WidescreenMotionTravelScale(out.logical_width);
        out.rendered_aspect =
            static_cast<float>(base * (static_cast<double>(out.logical_width) /
                                       static_cast<double>(kWidescreenBaseWidth)));
        if (out.extra_cols > 0)
        {
            out.category = effective_aspect >= kUltrawideAspectThreshold
                               ? WidescreenCategory::Ultrawide
                               : WidescreenCategory::Widescreen;
        }
        if (aspect_clamped)
        {
            out.fit_mode = WidescreenFitMode::ClampedPillarbox;
        }
        return out;
    }

    const double ratio = effective_aspect / base;
    if (ratio < (1.0 + kWidescreenMinAspectGain))
    {
        return out;
    }

    const double raw_extra = (ratio - 1.0) * (static_cast<double>(kWidescreenBaseWidth) * kHalf);
    const auto limit = static_cast<double>(psx::kMaxWidescreenExtraCols);
    const bool aspect_clamped = raw_extra > limit;
    out.extra_cols = static_cast<int>(std::lround(core::math::Clamp(raw_extra, 0.0, limit)));
    out.logical_width = kWidescreenBaseWidth + (2 * out.extra_cols);
    out.motion_travel_scale = WidescreenMotionTravelScale(out.logical_width);
    const double rendered_aspect =
        base * (static_cast<double>(out.logical_width) / static_cast<double>(kWidescreenBaseWidth));
    out.rendered_aspect = static_cast<float>(rendered_aspect);
    if (out.extra_cols > 0)
    {
        out.category = effective_aspect >= kUltrawideAspectThreshold
                           ? WidescreenCategory::Ultrawide
                           : WidescreenCategory::Widescreen;
    }
    const double rel_mismatch = std::abs(effective_aspect - rendered_aspect) / effective_aspect;
    if (aspect_clamped)
    {
        out.fit_mode = WidescreenFitMode::ClampedPillarbox;
    }
    else if (out.extra_cols > 0 && rel_mismatch <= kWidescreenAutoFillTolerance)
    {
        out.fit_mode = WidescreenFitMode::AutoFillWide;
    }
    return out;
}

} // namespace

float ResolveBaseDisplayAspect(AspectMode mode, int disp_horiz, int disp_v_lines,
                               bool is_pal) noexcept
{
    if (mode == AspectMode::FitCrt)
    {
        return ConsoleDisplayAspect(disp_horiz, disp_v_lines, is_pal);
    }
    const float horiz = static_cast<float>(disp_horiz) / kWidescreenBaseHorizRange;
    return kWidescreenAspectFourThirds * horiz;
}

int ResolveWidescreenPresetExtraCols(int mode, float base_aspect) noexcept
{
    if (mode == kWidescreenModeAuto)
    {
        return kWidescreenAutoSentinel;
    }
    const PresetRatio ratio = RatioForExplicitMode(mode);
    if (ratio.width <= 0 || ratio.height <= 0)
    {
        return 0;
    }
    const WidescreenRequest req{
        .mode = kWidescreenModeAuto,
        .drawable_w = ratio.width,
        .drawable_h = ratio.height,
        .safe_area = {0, 0, ratio.width, ratio.height},
        .base_aspect = base_aspect,
        .pixel_aspect_ratio = 1.0F,
    };
    return ComputeAutoLayout(req).extra_cols;
}

float ResolveWidescreenPresetAspect(int mode) noexcept
{
    const PresetRatio ratio = RatioForExplicitMode(mode);
    if (ratio.width <= 0 || ratio.height <= 0)
    {
        return 0.0F;
    }
    return static_cast<float>(ratio.width) / static_cast<float>(ratio.height);
}

ExactWideSourceCrop ComputeExactWideSourceCrop(int target_logical_w, int base_w, int disp_h,
                                               int page_y, int scale, float base_aspect,
                                               float desired_aspect) noexcept
{
    const int safe_scale = std::max(1, scale);
    const int safe_base_w = std::max(1, base_w);
    const int safe_disp_h = std::max(1, disp_h);
    const int safe_target_w = std::max(safe_base_w, target_logical_w);
    const int max_visible_logical_w =
        std::min(safe_target_w, kWidescreenBaseWidth + (2 * psx::kMaxWidescreenExtraCols));
    const int base_px = safe_base_w * safe_scale;
    const int target_px = safe_target_w * safe_scale;
    const int max_visible_px = std::max(base_px, max_visible_logical_w * safe_scale);
    if (!std::isfinite(base_aspect) || base_aspect <= 0.0F || !std::isfinite(desired_aspect) ||
        desired_aspect <= 0.0F)
    {
        const int src_x = std::max(0, (target_px - base_px) / 2);
        return {.src = {src_x, page_y * safe_scale, base_px, safe_disp_h * safe_scale},
                .rendered_aspect = base_aspect};
    }
    const double raw_px = static_cast<double>(base_px) *
                          (static_cast<double>(desired_aspect) / static_cast<double>(base_aspect));
    const int exact_src_w =
        std::clamp(static_cast<int>(std::lround(raw_px)), base_px, max_visible_px);
    const int src_x = std::max(0, (target_px - exact_src_w) / 2);
    const float rendered_aspect =
        static_cast<float>(static_cast<double>(base_aspect) *
                           (static_cast<double>(exact_src_w) / static_cast<double>(base_px)));
    return {.src = {src_x, page_y * safe_scale, exact_src_w, safe_disp_h * safe_scale},
            .rendered_aspect = rendered_aspect};
}

WidescreenLayout ResolveWidescreenLayout(const WidescreenRequest& req) noexcept
{
    if (req.mode == kWidescreenModeOff)
    {
        WidescreenLayout out{};
        out.logical_width = kWidescreenBaseWidth;
        out.rendered_aspect = req.base_aspect;
        return out;
    }
    if (req.mode == kWidescreenModeAuto)
    {
        return ComputeAutoLayout(req);
    }
    const PresetRatio preset = RatioForExplicitMode(req.mode);
    if (preset.width <= 0 || preset.height <= 0)
    {
        return {};
    }
    const WidescreenRequest preset_req{
        .mode = kWidescreenModeAuto,
        .drawable_w = preset.width,
        .drawable_h = preset.height,
        .safe_area = {0, 0, preset.width, preset.height},
        .base_aspect = req.base_aspect,
        .pixel_aspect_ratio = 1.0F,
    };
    WidescreenLayout out = ComputeAutoLayout(preset_req);
    if (ValidRequestDimensions(req))
    {
        const PresentRect eff =
            ClampSafeAreaToDrawable(req.safe_area, req.drawable_w, req.drawable_h);
        const double effective_aspect = (static_cast<double>(eff.w) / static_cast<double>(eff.h)) *
                                        static_cast<double>(req.pixel_aspect_ratio);
        out.effective_aspect = static_cast<float>(effective_aspect);
        const double rel_mismatch =
            std::abs(effective_aspect - static_cast<double>(out.rendered_aspect)) /
            effective_aspect;
        if (out.fit_mode != WidescreenFitMode::ClampedPillarbox)
        {
            out.fit_mode = (out.extra_cols > 0 && rel_mismatch <= kWidescreenAutoFillTolerance)
                               ? WidescreenFitMode::AutoFillWide
                               : WidescreenFitMode::NativeAspect;
        }
    }
    return out;
}

float WidescreenMotionTravelScale(int logical_width) noexcept
{
    const int clamped = std::clamp(logical_width, kWidescreenBaseWidth,
                                   kWidescreenBaseWidth * kMaxMotionTravelFactor);
    return static_cast<float>(clamped) / static_cast<float>(kWidescreenBaseWidth);
}

unsigned ResolveAutoInternalResScale(int win_w, int win_h, int visible_w, int visible_h,
                                     AspectMode aspect_mode, unsigned cap) noexcept
{
    if (win_w <= 0 || win_h <= 0 || visible_w <= 0 || visible_h <= 0 || cap <= 1U)
    {
        return 1U;
    }
    if (aspect_mode == AspectMode::Integer)
    {
        const int scale = std::min(win_w / visible_w, win_h / visible_h);
        return std::clamp<unsigned>(static_cast<unsigned>(std::max(1, scale)), 1U, cap);
    }
    if (aspect_mode == AspectMode::ZoomFill)
    {
        const int scale_w = (win_w + visible_w - 1) / visible_w;
        const int scale_h = (win_h + visible_h - 1) / visible_h;
        const int ceil_scale = std::max(1, std::max(scale_w, scale_h));
        return std::clamp<unsigned>(static_cast<unsigned>(ceil_scale), 1U, cap);
    }
    int present_h = win_h;
    if ((aspect_mode == AspectMode::Fit || aspect_mode == AspectMode::FitCrt) &&
        static_cast<std::int64_t>(win_w) * visible_h < static_cast<std::int64_t>(win_h) * visible_w)
    {
        present_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(win_w) *
                                                             (static_cast<double>(visible_h) /
                                                              static_cast<double>(visible_w)))));
    }
    const int ceil_scale = (present_h + visible_h - 1) / visible_h;
    return std::clamp<unsigned>(static_cast<unsigned>(std::max(1, ceil_scale)), 1U, cap);
}

} // namespace platform::gfx
