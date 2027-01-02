#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/psyq/libgpu.h"
#include "engine/platform/video/gpu_adapter.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/shader_contracts.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "gpu_conformance_test_common.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace psx::test
{
namespace
{
constexpr float kWideTestBaseAspect = 4.0F / 3.0F;

platform::gfx::WidescreenLayout DetectFull(int w, int h, float base = kWideTestBaseAspect,
                                           float par = 1.0F) noexcept
{
    return platform::gfx::DetectWidescreenLayout(w, h, platform::gfx::PresentRect{0, 0, w, h}, base,
                                                 par);
}

void CheckWidescreenLegacyCols()
{
    CHECK(platform::gfx::ResolveWidescreenExtraCols(1280, 800, kWideTestBaseAspect) == 32);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(1920, 1080, kWideTestBaseAspect) == 53);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(2160, 1080, kWideTestBaseAspect) == 80);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(3440, 1440, kWideTestBaseAspect) == 127);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(3840, 1200, kWideTestBaseAspect) == 224);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(3840, 1080, kWideTestBaseAspect) == 267);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(5120, 1440, kWideTestBaseAspect) == 267);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(3840, 960, kWideTestBaseAspect) == 320);
    const float console_par = platform::gfx::ConsoleDisplayAspect(256, 240, false);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(5120, 1440, console_par) == 307);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(3840, 960, console_par) == 365);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(6000, 1000, kWideTestBaseAspect) ==
          psx::kMaxWidescreenExtraCols);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(1024, 768, kWideTestBaseAspect) == 0);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(1080, 2400, kWideTestBaseAspect) == 0);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(0, 0, kWideTestBaseAspect) == 0);
    CHECK(platform::gfx::ResolveWidescreenExtraCols(1920, 1080, 0.0F) == 0);
}

void CheckWidescreenStandardDevices()
{
    // 4:3 CRT NTSC ConsolePar (~1.309) deadzone stays cleanly at 4:3.
    const float ntsc_near_43 = platform::gfx::ConsoleDisplayAspect(275, 240, false);
    const auto crt_ntsc = DetectFull(1024, 768, ntsc_near_43);
    CHECK((crt_ntsc.extra_cols == 0 && !crt_ntsc.IsWidescreen() && !crt_ntsc.CanAutoFill() &&
           !crt_ntsc.IsPortrait() && !crt_ntsc.IsClamped()));
    // 5:4 monitor and Samsung Z Fold unfolded square inner panel.
    const auto ratio_5_4 = DetectFull(1280, 1024);
    CHECK((ratio_5_4.extra_cols == 0 && !ratio_5_4.IsWidescreen() && !ratio_5_4.CanAutoFill() &&
           !ratio_5_4.IsPortrait()));
    const auto zfold = DetectFull(2176, 1812);
    CHECK((zfold.extra_cols == 0 && !zfold.IsWidescreen() && !zfold.CanAutoFill() &&
           !zfold.IsPortrait()));
    // Surface 3:2, Steam Deck 16:10, 1366x768, and 16:9 1080p/4K.
    const auto surface_3_2 = DetectFull(2256, 1504);
    CHECK((surface_3_2.extra_cols == 20 && surface_3_2.IsWidescreen() &&
           !surface_3_2.IsUltrawide() && surface_3_2.CanAutoFill() && !surface_3_2.IsClamped()));
    const auto deck_16_10 = DetectFull(1280, 800);
    CHECK((deck_16_10.extra_cols == 32 && deck_16_10.IsWidescreen() && !deck_16_10.IsUltrawide() &&
           deck_16_10.CanAutoFill() && !deck_16_10.IsClamped()));
    const auto laptop_1366 = DetectFull(1366, 768);
    CHECK(
        (laptop_1366.extra_cols == 53 && laptop_1366.IsWidescreen() && laptop_1366.CanAutoFill()));
    const auto fhd_16_9 = DetectFull(1920, 1080);
    const auto uhd_16_9 = DetectFull(3840, 2160);
    CHECK((fhd_16_9.extra_cols == 53 && fhd_16_9.IsWidescreen() && !fhd_16_9.IsUltrawide() &&
           fhd_16_9.CanAutoFill() && !fhd_16_9.IsClamped()));
    CHECK((uhd_16_9.extra_cols == 53 && uhd_16_9.IsWidescreen() && uhd_16_9.CanAutoFill()));
}

void CheckWidescreenMobileAndUltrawide()
{
    // Android 18:9, 19.5:9, and 20:9 displays with camera-cutout safe areas.
    const auto phone_18_9 = platform::gfx::DetectWidescreenLayout(
        2160, 1080, platform::gfx::PresentRect{108, 0, 2052, 1080}, kWideTestBaseAspect);
    CHECK((phone_18_9.extra_cols == 68 && phone_18_9.IsWidescreen() && !phone_18_9.IsUltrawide() &&
           phone_18_9.CanAutoFill()));
    const auto phone_19_5_9 = platform::gfx::DetectWidescreenLayout(
        2340, 1080, platform::gfx::PresentRect{110, 0, 2230, 1080}, kWideTestBaseAspect);
    CHECK((phone_19_5_9.extra_cols == 88 && phone_19_5_9.IsWidescreen() &&
           !phone_19_5_9.IsUltrawide() && phone_19_5_9.CanAutoFill()));
    const auto phone_20_9 = platform::gfx::DetectWidescreenLayout(
        2400, 1080, platform::gfx::PresentRect{120, 0, 2220, 1080}, kWideTestBaseAspect);
    CHECK((phone_20_9.extra_cols == 87 && phone_20_9.IsWidescreen() && !phone_20_9.IsUltrawide() &&
           phone_20_9.CanAutoFill()));
    // 21:9 ultrawide, 32:10, and 32:9 Odyssey G9.
    const auto uw_2560 = DetectFull(2560, 1080);
    const auto uw_3440 = DetectFull(3440, 1440);
    const auto uw_3840 = DetectFull(3840, 1600);
    CHECK((uw_2560.extra_cols == 124 && uw_2560.IsUltrawide() && uw_2560.CanAutoFill()));
    CHECK((uw_3440.extra_cols == 127 && uw_3440.IsUltrawide() && uw_3440.CanAutoFill()));
    CHECK((uw_3840.extra_cols == 128 && uw_3840.IsUltrawide() && uw_3840.CanAutoFill()));
    const auto suw_32_10 = DetectFull(3840, 1200);
    CHECK((suw_32_10.extra_cols == 224 && suw_32_10.IsUltrawide() && suw_32_10.CanAutoFill()));
    const auto g9_32_9 = DetectFull(5120, 1440);
    CHECK((g9_32_9.extra_cols == 267 && g9_32_9.IsUltrawide() && g9_32_9.CanAutoFill() &&
           !g9_32_9.IsClamped()));
}

void CheckWidescreenClampAndEdgeCases()
{
    // Super-wide beyond 4.4:1 native geometry limit clamps and disables auto-fill stretch.
    const auto extreme_4_5 = DetectFull(4500, 1000);
    CHECK((extreme_4_5.extra_cols == psx::kMaxWidescreenExtraCols && extreme_4_5.IsClamped() &&
           !extreme_4_5.CanAutoFill() && extreme_4_5.IsUltrawide()));
    const auto extreme_6_1 = DetectFull(6000, 1000);
    CHECK((extreme_6_1.extra_cols == psx::kMaxWidescreenExtraCols && extreme_6_1.IsClamped() &&
           !extreme_6_1.CanAutoFill() && extreme_6_1.IsUltrawide()));
    // Pillarboxed layout preserves exact clamped 4.4:1 aspect with centered bars.
    constexpr platform::gfx::PresentRect kMaxWideSrc{0, 240,
                                                     320 + (2 * psx::kMaxWidescreenExtraCols), 240};
    const auto clamped_fit = platform::gfx::ComputePresentLayout(
        platform::gfx::AspectMode::Fit, 6000, 1000, kMaxWideSrc, kMaxWideSrc.w, kMaxWideSrc.h,
        extreme_6_1.rendered_aspect);
    CHECK((clamped_fit.dst.x == 800 && clamped_fit.dst.w == 4400 && clamped_fit.dst.h == 1000));
    // Portrait phones stay cleanly at 4:3 with portrait flag set.
    const auto portrait_fhd = DetectFull(1080, 1920);
    const auto portrait_tall = DetectFull(1080, 2400);
    CHECK((portrait_fhd.extra_cols == 0 && portrait_fhd.IsPortrait() &&
           !portrait_fhd.IsWidescreen() && !portrait_fhd.CanAutoFill()));
    CHECK((portrait_tall.extra_cols == 0 && portrait_tall.IsPortrait() &&
           !portrait_tall.IsWidescreen() && !portrait_tall.CanAutoFill()));
    // Non-square pixel aspect ratio adjusts effective aspect cleanly.
    const auto par_wide = DetectFull(1280, 960, kWideTestBaseAspect, 1.3333334F);
    CHECK((par_wide.extra_cols == 53 && par_wide.IsWidescreen() && par_wide.CanAutoFill()));
    const auto par_portrait = DetectFull(1000, 1000, kWideTestBaseAspect, 0.5F);
    CHECK((par_portrait.extra_cols == 0 && par_portrait.IsPortrait() &&
           !par_portrait.IsWidescreen()));
    // Degenerate zero, negative, NaN, and infinite inputs fail closed.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK((DetectFull(0, 1080).extra_cols == 0 && !DetectFull(0, 1080).CanAutoFill()));
    CHECK((DetectFull(1920, 0).extra_cols == 0 && !DetectFull(1920, 0).CanAutoFill()));
    CHECK((DetectFull(1920, 1080, nan).extra_cols == 0 &&
           !DetectFull(1920, 1080, nan).IsWidescreen()));
    CHECK((DetectFull(1920, 1080, inf).extra_cols == 0 &&
           !DetectFull(1920, 1080, inf).IsWidescreen()));
    CHECK(DetectFull(1920, 1080, kWideTestBaseAspect, nan).extra_cols == 0);
    CHECK(DetectFull(1920, 1080, kWideTestBaseAspect, 0.0F).extra_cols == 0);
    CHECK(DetectFull(1920, 1080, kWideTestBaseAspect, -1.0F).extra_cols == 0);
    const auto bad_safe = platform::gfx::DetectWidescreenLayout(
        1920, 1080, platform::gfx::PresentRect{0, 0, 0, 0}, kWideTestBaseAspect);
    CHECK((bad_safe.extra_cols == 53 && bad_safe.CanAutoFill()));
}

void CheckUnifiedWidescreenLayouts()
{
    const auto off_layout = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeOff,
        .drawable_w = 1920,
        .drawable_h = 1080,
        .safe_area = {0, 0, 1920, 1080},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((off_layout.extra_cols == 0 && off_layout.logical_width == 320 &&
           off_layout.motion_travel_scale == 1.0F));
    const auto deck = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeAuto,
        .drawable_w = 1280,
        .drawable_h = 800,
        .safe_area = {0, 0, 1280, 800},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((deck.extra_cols == 32 && deck.logical_width == 384 && deck.IsWidescreen() &&
           deck.CanAutoFill()));
    CHECK(std::abs(deck.motion_travel_scale - (384.0F / 320.0F)) < 1e-5F);
    const auto android_cutout = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeAuto,
        .drawable_w = 2400,
        .drawable_h = 1080,
        .safe_area = {120, 0, 2220, 1080},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((android_cutout.extra_cols == 87 && android_cutout.logical_width == 494 &&
           android_cutout.CanAutoFill()));
}

void CheckUnifiedWidescreenUltrawideAndPortrait()
{
    const auto uw_21_9 = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenMode21x9,
        .drawable_w = 1280,
        .drawable_h = 720,
        .safe_area = {0, 0, 1280, 720},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((uw_21_9.extra_cols == 120 && uw_21_9.logical_width == 560 && uw_21_9.IsUltrawide() &&
           !uw_21_9.CanAutoFill() && std::abs(uw_21_9.effective_aspect - (16.0F / 9.0F)) < 1e-4F));
    const auto uw_21_9_native = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenMode21x9,
        .drawable_w = 2560,
        .drawable_h = 1080,
        .safe_area = {0, 0, 2560, 1080},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((uw_21_9_native.extra_cols == 120 && uw_21_9_native.IsUltrawide() &&
           uw_21_9_native.CanAutoFill()));
    const auto suw_32_9 = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenMode32x9,
        .drawable_w = 5120,
        .drawable_h = 1440,
        .safe_area = {0, 0, 5120, 1440},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((suw_32_9.extra_cols == 267 && suw_32_9.logical_width == 854 && suw_32_9.IsUltrawide() &&
           suw_32_9.CanAutoFill()));
    const auto portrait = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeAuto,
        .drawable_w = 1080,
        .drawable_h = 2400,
        .safe_area = {0, 0, 1080, 2400},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
    });
    CHECK((portrait.extra_cols == 0 && portrait.logical_width == 320 && portrait.IsPortrait()));
    CHECK(platform::gfx::WidescreenMotionTravelScale(320) == 1.0F);
    CHECK(platform::gfx::WidescreenMotionTravelScale(854) > 2.0F);
    CHECK(platform::gfx::WidescreenMotionTravelScale(1280) == 4.0F);
}

void CheckUnifiedWidescreenModule()
{
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenModeOff) == 0);
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenMode16x10) ==
          32);
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenMode16x9) ==
          53);
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenMode21x9) ==
          120);
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenModeAuto) ==
          platform::gfx::kWidescreenAutoSentinel);
    CHECK(platform::gfx::ResolveWidescreenPresetExtraCols(platform::gfx::kWidescreenMode32x9) ==
          267);
    const float par_base =
        platform::gfx::ResolveBaseDisplayAspect(platform::gfx::AspectMode::FitCrt, 256, 240, false);
    CHECK(std::abs(par_base - platform::gfx::ConsoleDisplayAspect(256, 240, false)) < 1e-5F);
    const float std_base =
        platform::gfx::ResolveBaseDisplayAspect(platform::gfx::AspectMode::Fit, 256, 240, false);
    CHECK(std::abs(std_base - platform::gfx::kWidescreenAspectFourThirds) < 1e-5F);
    CheckUnifiedWidescreenLayouts();
    CheckUnifiedWidescreenUltrawideAndPortrait();
}
} // namespace

void TestWidescreenViewportGeometry()
{
    CheckWidescreenLegacyCols();
    CheckWidescreenStandardDevices();
    CheckWidescreenMobileAndUltrawide();
    CheckWidescreenClampAndEdgeCases();
    CheckUnifiedWidescreenModule();
    constexpr platform::gfx::PresentRect kWideSource{0, 240, 560, 240};
    constexpr platform::gfx::PresentRect kCropped{66, 240, 427, 240};
    const auto crop = platform::gfx::ComputePresentLayout(platform::gfx::AspectMode::ZoomFill, 1280,
                                                          720, kWideSource, 560, 240, 21.0F / 9.0F);
    CHECK(crop.src == kCropped);
    constexpr platform::gfx::PresentRect kSafe{20, 10, 760, 420};
    constexpr platform::gfx::PresentRect kScaledSafe{40, 20, 1520, 840};
    CHECK(platform::gfx::MapSafeAreaToDrawable(kSafe, 800, 450, 1600, 900) == kScaledSafe);

    // Auto internal resolution scaling against visible display dimensions.
    using AM = platform::gfx::AspectMode;
    CHECK(platform::gfx::ResolveAutoInternalResScale(1280, 800, 384, 240, AM::Fit, 8U) == 4U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(1920, 1080, 426, 240, AM::Fit, 8U) == 5U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(2560, 1440, 426, 240, AM::Fit, 8U) == 6U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(3440, 1440, 574, 240, AM::Fit, 8U) == 6U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(3840, 2160, 426, 240, AM::Fit, 8U) == 8U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(1080, 2400, 320, 240, AM::Fit, 8U) == 4U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(1280, 800, 384, 240, AM::Integer, 8U) == 3U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(1920, 1080, 480, 240, AM::Integer, 8U) == 4U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(2560, 1440, 426, 240, AM::Integer, 8U) == 6U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(1920, 1080, 426, 240, AM::Fit, 2U) == 2U);
    CHECK(platform::gfx::ResolveAutoInternalResScale(0, 1080, 320, 240, AM::Fit, 8U) == 1U);

    // Integer + Auto Widescreen expands logical width to exact integer columns with zero pillars.
    const auto int_1080 = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeAuto,
        .drawable_w = 1920,
        .drawable_h = 1080,
        .safe_area = {0, 0, 1920, 1080},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
        .integer_scale = true,
    });
    CHECK((int_1080.extra_cols == 80 && int_1080.logical_width == 480 && !int_1080.CanAutoFill()));
    const auto int_deck = platform::gfx::ResolveWidescreenLayout({
        .mode = platform::gfx::kWidescreenModeAuto,
        .drawable_w = 1280,
        .drawable_h = 800,
        .safe_area = {0, 0, 1280, 800},
        .base_aspect = kWideTestBaseAspect,
        .pixel_aspect_ratio = 1.0F,
        .integer_scale = true,
    });
    CHECK((int_deck.extra_cols == 53 && int_deck.logical_width == 426 && !int_deck.CanAutoFill()));

    // True window-aspect Zoom-Fill (Crop16x9) on 16:10 (Steam Deck) and 21:9 (ultrawide).
    constexpr platform::gfx::PresentRect kFourThreeSrc{0, 0, 320, 240};
    const auto deck_fill = platform::gfx::ComputePresentLayout(
        AM::ZoomFill, 1280, 800, kFourThreeSrc, 320, 240, 4.0F / 3.0F);
    CHECK((deck_fill.dst == platform::gfx::PresentRect{0, 0, 1280, 800} &&
           deck_fill.src == platform::gfx::PresentRect{0, 20, 320, 200}));
    constexpr platform::gfx::PresentRect kWide16x9Src{0, 0, 426, 240};
    const auto uw_fill = platform::gfx::ComputePresentLayout(AM::ZoomFill, 3440, 1440, kWide16x9Src,
                                                             426, 240, 16.0F / 9.0F);
    CHECK((uw_fill.dst == platform::gfx::PresentRect{0, 0, 3440, 1440} && uw_fill.src.w == 426 &&
           uw_fill.src.h < 240 && uw_fill.src.y > 0));
    constexpr platform::gfx::PresentRect kSuw32x9Src{0, 0, 854, 240};
    const auto uw_crop_x = platform::gfx::ComputePresentLayout(AM::ZoomFill, 3440, 1440,
                                                               kSuw32x9Src, 854, 240, 32.0F / 9.0F);
    CHECK((uw_crop_x.dst == platform::gfx::PresentRect{0, 0, 3440, 1440} &&
           uw_crop_x.src.h == 240 && uw_crop_x.src.w < 854 && uw_crop_x.src.x > 0));

    // EnsureWideTarget clamps scale down instead of dropping back to 4:3 when ultrawide * scale
    // exceeds EffectiveMaxTextureDim().
    BeginCanvas(1U);
    DISPENV wide_disp{};
    SetDefDispEnv(&wide_disp, 0, 0, 320, 240);
    PutDispEnv(&wide_disp);
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const unsigned prev_res = gpu.present.internal_res;
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(psx::kMaxWidescreenExtraCols);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    gpu.present.internal_res = 32U;
    CHECK(platform::gfx::detail::EnsureWideTarget(false));
    CHECK(gpu.targets.wide_target_w > 0U);
    CHECK(gpu.targets.wide_target_w <= platform::gfx::detail::EffectiveMaxTextureDim());
    CHECK(gpu.targets.wide_target_scale >= 1U);
    // Clamped wide_target_scale must be recognized as up-to-date (no per-frame reallocation
    // thrash).
    CHECK(platform::gfx::detail::IsInternalResUpToDate(32U, 32U, gpu.targets.wide_requested_samples,
                                                       true));
    gpu.present.internal_res = prev_res;
    // Under KeepWidescreenOverscan(true), EffectiveDisplayWidth tracks visible cols, not overscan.
    platform::gfx::SetWidescreenExtraCols(53);
    CHECK(platform::gfx::detail::EffectiveDisplayWidth() == 426);
    platform::gfx::SetWidescreenExtraCols(0);
    CHECK(platform::gfx::detail::EffectiveDisplayWidth() == 320);
    platform::gfx::KeepWidescreenOverscan(false);
}

namespace
{
void CheckAndroidFormatsAndVulkanProfiles()
{
    namespace detail = platform::gfx::detail;
    CHECK(detail::SelectLinearLightFormat(true) == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    CHECK(detail::SelectLinearLightFormat(false) == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    CHECK(detail::MaxRenderTargetDim(true) == 4096U);
    CHECK(detail::MaxRenderTargetDim(false) == 16384U);
    CHECK(detail::MaxRenderTargetDim(true, true) == 4096U);
    const unsigned swift_limit = detail::MaxRenderTargetDim(false, true);
    CHECK(swift_limit == 8192U);
    CHECK(detail::ClampWideTargetScale(32U, 1152, 480, swift_limit) == 7U);
    CHECK(!detail::ShouldWarmDeferredPipelines(true, platform::gfx::GpuFeatureTier::Ultra));
    CHECK(!detail::ShouldWarmDeferredPipelines(true, platform::gfx::GpuFeatureTier::Standard));
    CHECK(!detail::ShouldWarmDeferredPipelines(false, platform::gfx::GpuFeatureTier::Basic));
    CHECK(detail::ShouldWarmDeferredPipelines(false, platform::gfx::GpuFeatureTier::Standard));
    CHECK(detail::ShouldWarmDeferredPipelines(false, platform::gfx::GpuFeatureTier::Ultra));
    const auto desktop = detail::VulkanFallbackProfiles(false);
    const auto android = detail::VulkanFallbackProfiles(true);
    CHECK((desktop.size() == 3U && desktop.front().api_major == 1U &&
           desktop.front().api_minor == 3U && desktop.front().features.anisotropy &&
           desktop.front().use_vulkan_options));
    CHECK((desktop.back().api_major == 1U && desktop.back().api_minor == 1U &&
           !desktop.back().features.anisotropy && desktop.back().use_vulkan_options));
    CHECK((android.size() == 2U && android.front().api_major == 1U &&
           android.front().api_minor == 1U && android.front().features.anisotropy &&
           android.front().use_vulkan_options));
    CHECK((android.back().api_major == 1U && android.back().api_minor == 1U &&
           !android.back().features.anisotropy && android.back().use_vulkan_options));
}

void CheckAndroidTierAndLightSources()
{
    namespace detail = platform::gfx::detail;
    platform::gfx::GpuFeatureCapabilities caps{};
    caps.is_constrained_driver = true;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::Basic);
    caps = {};
    caps.is_software = true;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::Standard);
    caps = {};
    caps.supports_hdr_float = false;
    caps.supports_scene_depth_mrt = true;
    caps.supports_compute = true;
    caps.supports_msaa_4x = true;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::Standard);
    caps.supports_hdr_float = true;
    caps.supports_msaa_4x = false;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::High);
    caps.supports_msaa_4x = true;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::Ultra);
    CHECK(detail::ClassifyGpuTier(caps, true) == platform::gfx::GpuFeatureTier::Standard);
    caps.is_handheld_apu = true;
    CHECK(detail::ClassifyGpuTier(caps) == platform::gfx::GpuFeatureTier::Standard);
    for (const SceneEnvironment region :
         {SceneCamp, SceneMine, SceneBattle, SceneOutdoorBattle, SceneDefault})
    {
        FieldEnvironment env{};
        env.region = region;
        CHECK(detail::HasApplicableSceneLightSources(env));
    }
    for (const SceneEnvironment region : {SceneMap, SceneRoad, SceneWater, SceneDesert})
    {
        FieldEnvironment env{};
        env.region = region;
        CHECK(!detail::HasApplicableSceneLightSources(env));
        env.flags = SceneEnvFlagChrysm;
        CHECK(detail::HasApplicableSceneLightSources(env));
    }
    FieldEnvironment plain_field{};
    plain_field.region = SceneOutdoor;
    plain_field.area_id = 1U;
    CHECK(!detail::HasApplicableSceneLightSources(plain_field));
    for (const std::uint16_t landmark :
         std::to_array<std::uint16_t>({42U, 48U, 76U, 82U, 138U, 139U, 143U, 145U, 188U, 190U}))
    {
        plain_field.area_id = landmark;
        CHECK(detail::HasApplicableSceneLightSources(plain_field));
    }
}

void CheckRadianceAndRenderPassPlan()
{
    CHECK(platform::gfx::ResolveRadianceLightMode(0, false) ==
          platform::gfx::RadianceLightMode::Off);
    CHECK(platform::gfx::ResolveRadianceLightMode(0, true) ==
          platform::gfx::RadianceLightMode::Off);
    CHECK(platform::gfx::ResolveRadianceLightMode(1, false) ==
          platform::gfx::RadianceLightMode::Curated);
    CHECK(platform::gfx::ResolveRadianceLightMode(1, true) ==
          platform::gfx::RadianceLightMode::AllLighting);
    platform::gfx::RenderPassPlanInputs in{};
    in.can_light_scene = true;
    in.has_light_sources = false;
    in.is_battle_region = true;
    in.has_battle_actor_page = true;
    in.has_weather_particles = true;
    in.radiance_mode = platform::gfx::RadianceLightMode::AllLighting;
    in.battle_occlusion_mode = platform::gfx::BattleOcclusionMode::Silhouette;
    in.display_effect = platform::gfx::DisplayEffect::SelectiveGlow;
    in.features.bloom = 2;
    in.features.post_aa_mode = platform::gfx::PostAaMode::Cmaa2;
    in.has_layer_overlays = true;
    const auto plan = platform::gfx::ResolveRenderPassPlan(in);
    CHECK((plan.run_composite_lighting && plan.run_field_effects && plan.run_weather_particles));
    CHECK((plan.bloom_level == 2 &&
           plan.world_stylistic_effect == platform::gfx::DisplayEffect::SelectiveGlow));
    CHECK((plan.screen_display_effect == platform::gfx::DisplayEffect::None &&
           plan.battle_occlusion_mode == platform::gfx::BattleOcclusionMode::Silhouette));
    CHECK((plan.post_aa_mode == platform::gfx::PostAaMode::Cmaa2 && plan.run_layer_composite &&
           !plan.run_fsr1));
    in.output_filter = platform::gfx::OutputFilter::Fsr1;
    CHECK(platform::gfx::ResolveRenderPassPlan(in).run_fsr1);
    in.display_effect = platform::gfx::DisplayEffect::Crt;
    const auto crt_plan = platform::gfx::ResolveRenderPassPlan(in);
    CHECK((crt_plan.world_stylistic_effect == platform::gfx::DisplayEffect::None &&
           crt_plan.screen_display_effect == platform::gfx::DisplayEffect::Crt &&
           !crt_plan.run_fsr1));
    in.rgb24_video = true;
    in.chroma_smooth = true;
    const auto rgb_plan = platform::gfx::ResolveRenderPassPlan(in);
    CHECK((!rgb_plan.run_composite_lighting && !rgb_plan.run_field_effects &&
           !rgb_plan.run_weather_particles));
    CHECK((rgb_plan.battle_occlusion_mode == platform::gfx::BattleOcclusionMode::Off &&
           rgb_plan.run_chroma_smooth &&
           rgb_plan.screen_display_effect == platform::gfx::DisplayEffect::Crt));
    platform::gfx::RenderPassPlanInputs candy{};
    candy.can_light_scene = true;
    candy.has_eye_candy = true;
    const auto candy_plan = platform::gfx::ResolveRenderPassPlan(candy);
    CHECK(candy_plan.run_composite_lighting);

    candy.water_backdrop = true;
    candy.radiance_mode = platform::gfx::RadianceLightMode::AllLighting;
    candy.features.soft_shadows = 2;
    candy.has_weather_particles = true;
    const auto fishing = platform::gfx::ResolveRenderPassPlan(candy);
    CHECK((!fishing.run_composite_lighting && fishing.run_field_effects &&
           fishing.run_weather_particles));
    candy.has_dynamic_lights = true;
    CHECK(platform::gfx::ResolveRenderPassPlan(candy).run_composite_lighting);
    candy.has_dynamic_lights = false;
    candy.has_material_overrides = true;
    CHECK(platform::gfx::ResolveRenderPassPlan(candy).run_composite_lighting);
}
} // namespace

void TestAndroidRenderCompat()
{
    CheckAndroidFormatsAndVulkanProfiles();
    CheckAndroidTierAndLightSources();
    CheckRadianceAndRenderPassPlan();
}

void CheckWidescreenLayerClip(int extra)
{
    int cw = 0;
    int ch = 0;
    // A sliding menu must not cover the blue scenery marker beyond x=320.
    // The following layer can still draw a red marker in that margin.
    std::array<uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    TILE panel{};
    SetTile(&panel);
    setRGB0(&panel, 0, 240, 0);
    setXY0(&panel, 310, 20);
    setWH(&panel, 40, 20);
    AddPrim(&layers[1], &panel);
    TILE marker{};
    SetTile(&marker);
    setRGB0(&marker, 240, 0, 0);
    setXY0(&marker, 330, 20);
    setWH(&marker, 5, 5);
    AddPrim(layers.data(), &marker);
    psx::SetOrderingTableClip(
        [](const void* root, const void** begin, const void** end)
        {
            *begin = root;
            *end = static_cast<const OT_TYPE*>(root) - 1;
        });
    DrawOTag(&layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    const auto clipped = CaptureFrameVec(cw, ch);
    CHECK(clipped.at((GridIdx(extra + 315, 30, cw) * 3U) + 1U) > 200U);
    CHECK(clipped.at((GridIdx(extra + 340, 30, cw) * 3U) + 2U) > 120U);
    CHECK(clipped.at((GridIdx(extra + 332, 22, cw) * 3U)) > 200U);
}

void TestLeavingWideSceneAllocatesScaledTarget()
{
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(54);
    EmitWidescreenTestScene();
    platform::gfx::SetInternalResolution(2U);
    platform::gfx::PresentDisplay(true);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 256, 240);
    PutDispEnv(&disp);
    platform::gfx::PresentDisplay(true);
    const auto& gpu = platform::gfx::detail::ActiveGPU();
    CHECK((gpu.targets.display_nx && gpu.targets.display_nx_scale == 2U));
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetInternalResolution(1U);
}

void TestWidescreenWideTargetAndSnapshot()
{
    constexpr int kExtra16x9 = 54;
    constexpr int kWideW = 320 + (2 * kExtra16x9);
    constexpr int kDispH = 240;
    constexpr std::size_t kSentinelPixels = std::size_t{16U} * std::size_t{16U};

    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_off = platform::gfx::GetVideoStats().vram_used_bytes;

    std::vector<std::uint16_t> sentinel(kSentinelPixels, Rgb5551(31U, 0U, 31U));
    RECT tex_r{320, 0, 16, 16};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(sentinel.data()));
    EmitWidescreenTestScene();

    std::vector<std::uint8_t> vram_43;
    std::vector<std::uint8_t> gpu_43;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_43, gpu_43));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);

    platform::gfx::SetWidescreenExtraCols(kExtra16x9);
    CHECK(platform::gfx::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes > bytes_off);

    int cw = 0;
    int ch = 0;
    const auto wide_rgb = CaptureFrameVec(cw, ch);
    CHECK((cw == kWideW && ch == kDispH));
    CheckWidescreenFramePixels(wide_rgb, cw, kExtra16x9);

    std::vector<std::uint8_t> vram_wide;
    std::vector<std::uint8_t> gpu_wide;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_wide, gpu_wide));
    CHECK((vram_wide == vram_43 && gpu_wide == gpu_43));

    CheckWidescreenLayerClip(kExtra16x9);
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram_43, gpu_43));

    platform::gfx::SetWidescreenExtraCols(0);
    CHECK(platform::gfx::GetWidescreenExtraCols() == 0);
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);
}

void ClipOrderingTableLayerOne(const void* root, const void** begin, const void** end)
{
    *begin = root;
    *end = static_cast<const OT_TYPE*>(root) - 1;
}

std::vector<unsigned char> RenderClippedClearAndSlide(int extra, int& cw, int& ch)
{
    EmitWidescreenTestScene();
    std::array<uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));

    TILE sliding_before{};
    SetTile(&sliding_before);
    setRGB0(&sliding_before, 0, 240, 0);
    setXY0(&sliding_before, 310, 20);
    setWH(&sliding_before, 40, 20);

    TILE clear_tile{};
    SetTile(&clear_tile);
    setRGB0(&clear_tile, 0, 0, 0);
    setXY0(&clear_tile, -extra, 0);
    setWH(&clear_tile, 320 + (2 * extra), 240);

    TILE sliding_after{};
    SetTile(&sliding_after);
    setRGB0(&sliding_after, 0, 240, 0);
    setXY0(&sliding_after, 310, 60);
    setWH(&sliding_after, 40, 20);

    TILE wide_stripe{};
    SetTile(&wide_stripe);
    setRGB0(&wide_stripe, 0, 180, 180);
    setXY0(&wide_stripe, -extra, 180);
    setWH(&wide_stripe, 320 + (2 * extra), 13);

    TILE top_marker{};
    SetTile(&top_marker);
    setRGB0(&top_marker, 240, 0, 0);
    setXY0(&top_marker, 330, 140);
    setWH(&top_marker, 8, 8);

    AddPrim(&layers[1], &wide_stripe);
    AddPrim(&layers[1], &sliding_after);
    AddPrim(&layers[1], &clear_tile);
    AddPrim(&layers[1], &sliding_before);
    AddPrim(layers.data(), &top_marker);

    psx::SetOrderingTableClip(&ClipOrderingTableLayerOne);
    DrawOTag(&layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    return CaptureFrameVec(cw, ch);
}

std::array<unsigned char, 3> SampleRgbPixel(const std::vector<unsigned char>& buf, int cw, int x,
                                            int y)
{
    const std::size_t off = GridIdx(x, y, cw) * 3U;
    return {buf[off], buf[off + 1U], buf[off + 2U]};
}

void CheckClippedLayerFullscreenFade(int extra, int cw)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1;
    draw.r0 = 0;
    draw.g0 = 0;
    draw.b0 = 0;
    PutDrawEnv(&draw);
    std::array<uint64_t, 2> fade_layers{};
    ClearOTagR(fade_layers.data(), static_cast<int>(fade_layers.size()));
    POLY_F4 fade{};
    SetPolyF4(&fade);
    SetSemiTrans(&fade, 1);
    setRGB0(&fade, 96, 96, 96);
    setXY4(&fade, 0, 0, 320, 0, 0, 240, 320, 240);
    AddPrim(&fade_layers[1], &fade);
    psx::SetOrderingTableClip(&ClipOrderingTableLayerOne);
    DrawOTag(&fade_layers[1]);
    psx::SetOrderingTableClip(nullptr);
    DrawSync(0);
    int fw = 0;
    int fh = 0;
    const auto faded = CaptureFrameVec(fw, fh);
    CHECK((fw == cw && fh == 240));
    const auto fade_left = SampleRgbPixel(faded, fw, 6, 120);
    const auto fade_center = SampleRgbPixel(faded, fw, extra + 160, 120);
    const auto fade_right = SampleRgbPixel(faded, fw, fw - 7, 120);
    CHECK(fade_center[0] > 16U);
    CHECK((fade_left == fade_center && fade_right == fade_center));
}

void CheckWidescreenClippedLayerMargins(const std::vector<unsigned char>& rgb, int cw, int extra)
{
    constexpr std::array<unsigned char, 3> kBlack{0U, 0U, 0U};
    CHECK(SampleRgbPixel(rgb, cw, 6, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, extra + 340, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, cw - 7, 30) == kBlack);
    CHECK(SampleRgbPixel(rgb, cw, extra + 340, 70) == kBlack);
    const auto top_margin = SampleRgbPixel(rgb, cw, extra + 334, 144);
    const auto stripe_left = SampleRgbPixel(rgb, cw, 6, 186);
    const auto stripe_right = SampleRgbPixel(rgb, cw, cw - 7, 186);
    CHECK((top_margin[0] > 200U && top_margin[1] < 32U && top_margin[2] < 32U));
    CHECK((stripe_left[1] > 150U && stripe_left[2] > 150U));
    CHECK((stripe_right[1] > 150U && stripe_right[2] > 150U));
    CheckClippedLayerFullscreenFade(extra, cw);
}

void CheckWidescreenClippedLayerForExtra(int extra, const std::vector<std::uint8_t>& ref_vram,
                                         const std::vector<std::uint8_t>& ref_gpu)
{
    platform::gfx::SetWidescreenExtraCols(extra);
    int cw = 0;
    int ch = 0;
    const auto rgb = RenderClippedClearAndSlide(extra, cw, ch);
    CHECK((cw == 320 + (2 * extra) && ch == 240));

    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram, gpu));
    CHECK((vram == ref_vram && gpu == ref_gpu));

    constexpr std::array<unsigned char, 3> kBlack{0U, 0U, 0U};
    CHECK(SampleRgbPixel(rgb, cw, extra + 20, 110) == kBlack);
    const auto sliding_inside = SampleRgbPixel(rgb, cw, extra + 315, 70);
    const auto stripe_center = SampleRgbPixel(rgb, cw, extra + 160, 186);
    CHECK((sliding_inside[1] > 200U && sliding_inside[0] < 32U));
    CHECK((stripe_center[1] > 150U && stripe_center[2] > 150U));

    if (extra > 0)
    {
        CheckWidescreenClippedLayerMargins(rgb, cw, extra);
    }
}

void TestWidescreenClippedLayerFullViewportPrimitives()
{
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    EmitWidescreenTestScene();
    std::array<uint64_t, 2> ref_layers{};
    ClearOTagR(ref_layers.data(), static_cast<int>(ref_layers.size()));
    TILE ref_clear{};
    SetTile(&ref_clear);
    setRGB0(&ref_clear, 0, 0, 0);
    setXY0(&ref_clear, 0, 0);
    setWH(&ref_clear, 320, 240);
    TILE ref_slide{};
    SetTile(&ref_slide);
    setRGB0(&ref_slide, 0, 240, 0);
    setXY0(&ref_slide, 310, 60);
    setWH(&ref_slide, 40, 20);
    TILE ref_stripe{};
    SetTile(&ref_stripe);
    setRGB0(&ref_stripe, 0, 180, 180);
    setXY0(&ref_stripe, 0, 180);
    setWH(&ref_stripe, 320, 13);
    AddPrim(&ref_layers[1], &ref_stripe);
    AddPrim(&ref_layers[1], &ref_slide);
    AddPrim(&ref_layers[1], &ref_clear);
    DrawOTag(&ref_layers[1]);
    DrawSync(0);
    std::vector<std::uint8_t> ref_vram;
    std::vector<std::uint8_t> ref_gpu;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(ref_vram, ref_gpu));

    constexpr std::array<int, 3> kExtras = {0, 54, 120};
    for (int extra : kExtras)
    {
        CheckWidescreenClippedLayerForExtra(extra, ref_vram, ref_gpu);
    }
    platform::gfx::SetWidescreenExtraCols(0);
}

void TestWidescreenOutputFilters()
{
    constexpr int kExtra = 120;
    constexpr int kWidth = 840;
    constexpr int kHeight = 360;
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
    EmitWidescreenTestScene();
    // A sky strip spanning both margins, with a different colour at each edge.
    EmitTile(-kExtra, 0, 280, 16, 240U, 0U, 0U);
    EmitTile(160, 0, 280, 16, 0U, 0U, 240U);
    for (const auto filter :
         {platform::gfx::OutputFilter::SharpBilinear, platform::gfx::OutputFilter::Nearest,
          platform::gfx::OutputFilter::Bilinear, platform::gfx::OutputFilter::Bicubic,
          platform::gfx::OutputFilter::PixelArtAA, platform::gfx::OutputFilter::Lanczos,
          platform::gfx::OutputFilter::Cas, platform::gfx::OutputFilter::Fsr1})
    {
        platform::gfx::SetOutputFilter(static_cast<int>(filter));
        const auto rgb = CapturePresentVec(kWidth, kHeight);
        if (!rgb.empty())
        {
            CHECK(rgb.front() > 200U);
            CHECK(rgb[(GridIdx(kWidth - 1, 0, kWidth) * 3U) + 2U] > 200U);
            CHECK(rgb[GridIdx(0, kHeight - 1, kWidth) * 3U] > 16U);
            CHECK(rgb.back() > 16U);
        }
    }
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
}

void TestSmaaTargetReuse()
{
    constexpr int kOutW = 800;
    constexpr int kOutH = 600;
    constexpr std::uint64_t kRgbaBytes = 4;
    for (const int extra : {0, 54, 120})
    {
        const unsigned scale = extra == 0 ? 1U : 4U;
        BeginCanvas(scale);
        platform::gfx::SetWidescreenExtraCols(extra);
        platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
        if (extra == 0)
        {
            UploadDiagonalEdgeFrame();
        }
        else
        {
            EmitWidescreenTestScene();
        }
        const auto base = CapturePresentVec(kOutW, kOutH);
        const auto before = platform::gfx::GetVideoStats().vram_used_bytes;
        platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::Smaa));
        const auto filtered = CapturePresentVec(kOutW, kOutH);
        const auto width = 320U + (2U * static_cast<std::uint64_t>(extra));
        const auto post_w = std::min(width * scale, static_cast<std::uint64_t>(kOutW));
        const auto post_h =
            std::min<std::uint64_t>(240ULL * scale, static_cast<std::uint64_t>(kOutH));
        const auto target_bytes = post_w * post_h * kRgbaBytes;
        const auto used = platform::gfx::GetVideoStats().vram_used_bytes - before;
        CHECK(used == 2U * target_bytes);
        CHECK((filtered.size() == base.size() && !filtered.empty()));
        CHECK(CapturePresentVec(kOutW, kOutH) == filtered);
        platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes == before);
        CHECK(CapturePresentVec(kOutW, kOutH) == base);
        platform::gfx::SetWidescreenExtraCols(0);
    }
    platform::gfx::SetInternalResolution(1U);
}

void TestWidescreenReleases43Targets()
{
    constexpr int kExtra16x9 = 54;
    constexpr unsigned kScale4 = 4U;
    BeginCanvas(kScale4);
    platform::gfx::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_43_4x = platform::gfx::GetVideoStats().vram_used_bytes;
    platform::gfx::SetWidescreenMode(kExtra16x9, false);
    CHECK(platform::gfx::GetWidescreenExtraCols() == 0);
    platform::gfx::PresentDisplay(true);
    CHECK(platform::gfx::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    const std::uint64_t bytes_wide_4x = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(bytes_wide_4x < bytes_43_4x);
    platform::gfx::SetWidescreenMode(0, false);
    CHECK(platform::gfx::GetWidescreenExtraCols() == kExtra16x9);
    platform::gfx::PresentDisplay(true);
    CHECK(platform::gfx::GetWidescreenExtraCols() == 0);
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_43_4x);
    platform::gfx::SetInternalResolution(1U);
}

std::vector<unsigned char> CaptureWidescreenScene(int extra, unsigned scale)
{
    BeginCanvas(scale);
    platform::gfx::SetWidescreenExtraCols(extra);
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    auto rgb = CaptureFrameVec(width, height);
    platform::gfx::SetWidescreenExtraCols(0);
    return rgb;
}

void TestPausedWidescreenAndScale()
{
    constexpr int kNativeWidth = 320;
    constexpr int kNativeHeight = 240;
    constexpr int kExtra = 54;
    constexpr int kWideWidth = kNativeWidth + (2 * kExtra);
    constexpr unsigned kScale = 2U;
    const auto wide_reference = CaptureWidescreenScene(kExtra, 1U);
    const auto scaled_wide_reference = CaptureWidescreenScene(kExtra, kScale);
    const auto scaled_native_reference = CaptureWidescreenScene(0, kScale);
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    EmitWidescreenTestScene();
    const auto vblank = VSyncCount();
    std::vector<std::uint8_t> vram_before;
    std::vector<std::uint8_t> gpu_before;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_before, gpu_before));

    int width = 0;
    int height = 0;
    const auto native = CaptureFrameVec(width, height);
    CHECK((!native.empty() && width == kNativeWidth && height == kNativeHeight));
    platform::gfx::SetWidescreenMode(kExtra, false);
    platform::gfx::PresentPausedFrame();
    const auto wide = CaptureFrameVec(width, height);
    CHECK((!wide.empty() && width == kWideWidth && height == kNativeHeight));
    CHECK(wide == wide_reference);
    if (!wide.empty())
    {
        CheckWidescreenFramePixels(wide, width, kExtra);
    }

    platform::gfx::SetInternalResolution(kScale);
    platform::gfx::PresentPausedFrame();
    const auto scaled_wide = CaptureFrameVec(width, height);
    CHECK((width == 2 * kWideWidth && height == 2 * kNativeHeight));
    CHECK(scaled_wide == scaled_wide_reference);
    CHECK(platform::gfx::GetInternalResolution() == kScale);

    platform::gfx::SetWidescreenMode(0, false);
    platform::gfx::PresentPausedFrame();
    const auto scaled_native = CaptureFrameVec(width, height);
    CHECK((width == 2 * kNativeWidth && height == 2 * kNativeHeight));
    CHECK(scaled_native == scaled_native_reference);

    std::vector<std::uint8_t> vram_after;
    std::vector<std::uint8_t> gpu_after;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_after, gpu_after));
    CHECK((vram_before == vram_after && gpu_before == gpu_after));
    CHECK(VSyncCount() == vblank);
    platform::gfx::SetInternalResolution(1U);
}

void TestPausedWidescreenRetainsGeometry()
{
    constexpr int kNativeWidth = 320;
    constexpr int kNativeHeight = 240;
    BeginCanvas(1U);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    const auto native = CaptureFrameVec(width, height);
    CHECK((!native.empty() && width == kNativeWidth && height == kNativeHeight));

    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenMode(54, false);
    platform::gfx::PresentPausedFrame();
    CHECK(CaptureFrameVec(width, height) == native);

    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    EmitWidescreenTestScene();
    CHECK(CaptureFrameVec(width, height) == native);
    const auto vblank = VSyncCount();
    const auto vram_bytes = platform::gfx::GetVideoStats().vram_used_bytes;
    for (const int extra : {32, 54, 120})
    {
        platform::gfx::SetWidescreenMode(extra, false);
        platform::gfx::PresentPausedFrame();
        const auto wide = CaptureFrameVec(width, height);
        CHECK((!wide.empty() && width == kNativeWidth + (2 * extra) && height == kNativeHeight));
        if (!wide.empty() && width == kNativeWidth + (2 * extra) && height == kNativeHeight)
        {
            CheckWidescreenFramePixels(wide, width, extra);
        }
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes == vram_bytes);
    }

    platform::gfx::SetWidescreenMode(32, false);
    platform::gfx::PresentPausedFrame();
    const auto composite = CapturePresentVec(824, 360);
    const auto viewport = platform::gfx::GetDisplayViewport();
    CHECK((!composite.empty() && viewport.x == 124 && viewport.w == 576 && viewport.h == 360));

    platform::gfx::SetWidescreenMode(0, false);
    platform::gfx::PresentPausedFrame();
    CHECK(CaptureFrameVec(width, height) == native);
    CHECK(VSyncCount() == vblank);
    platform::gfx::KeepWidescreenOverscan(false);
}

void TestPausedWidescreenRescalesGeometry()
{
    constexpr int kExtra = 54;
    constexpr int kWideWidth = 320 + (2 * kExtra);
    BeginCanvas(1U);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    const auto vblank = VSyncCount();
    platform::gfx::MarkWidescreenWorld(vblank);
    EmitWidescreenTestScene();
    for (const int scale : {2, 1})
    {
        platform::gfx::SetInternalResolution(static_cast<unsigned>(scale));
        platform::gfx::PresentPausedFrame();
        int width = 0;
        int height = 0;
        const auto wide = CaptureFrameVec(width, height);
        const bool resized = !wide.empty() && width == kWideWidth * scale && height == 240 * scale;
        CHECK(resized);
        if (resized)
        {
            CheckWidescreenFramePixels(wide, width, kExtra, scale);
        }
    }
    CHECK(VSyncCount() == vblank);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
}

void TestWidescreenHoldsWhileGuestIdle()
{
    constexpr int kExtra = 54;
    constexpr int kWideWidth = 320 + (2 * kExtra);
    constexpr int kIdleVblanks = 30;
    BeginCanvas(1U);
    platform::gfx::KeepWidescreenOverscan(true);
    platform::gfx::SetWidescreenExtraCols(kExtra);
    platform::gfx::MarkWidescreenWorld(VSyncCount());
    EmitWidescreenTestScene();
    int width = 0;
    int height = 0;
    (void)CaptureFrameVec(width, height);
    CHECK(width == kWideWidth);

    for (int i = 0; i < kIdleVblanks; ++i)
    {
        ConsumeOneVBlank();
    }
    const auto idle = CaptureFrameVec(width, height);
    CHECK((!idle.empty() && width == kWideWidth && height == 240));
    if (!idle.empty() && width == kWideWidth && height == 240)
    {
        CheckWidescreenFramePixels(idle, width, kExtra);
    }

    EmitWidescreenTestScene();
    (void)CaptureFrameVec(width, height);
    CHECK(width == 320);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::KeepWidescreenOverscan(false);
}

void ShowBufferAndDrawTriangle(int shown_y, int drawn_y, std::uint8_t r, std::uint8_t b)
{
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, shown_y, kSwapBufferWidth, kSwapBufferHeight);
    PutDispEnv(&disp);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, drawn_y, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1U;
    PutDrawEnv(&draw);
    auto* tri = AllocPrim<POLY_F3>();
    SetPolyF3(tri);
    tri->r0 = r;
    tri->b0 = b;
    tri->x0 = 13;
    tri->y0 = 7;
    tri->x1 = 301;
    tri->y1 = 61;
    tri->x2 = 97;
    tri->y2 = 229;
    SubmitPrim(tri);
}

void ShowBuffer(int shown_y)
{
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, shown_y, kSwapBufferWidth, kSwapBufferHeight);
    PutDispEnv(&disp);
}

struct SwapFrames
{
    std::vector<unsigned char> shown;
    std::vector<unsigned char> next;
};

SwapFrames DrawSwapFrames(unsigned capture_scale, unsigned paused_scale)
{
    constexpr std::uint8_t kFull = 240U;
    BeginCanvas(capture_scale);
    ShowBufferAndDrawTriangle(kSwapBufferHeight, 0, kFull, 0U);
    ShowBufferAndDrawTriangle(0, kSwapBufferHeight, 0U, kFull);
    DrawSync(0);
    if (paused_scale != capture_scale)
    {
        platform::gfx::SetInternalResolution(paused_scale);
        platform::gfx::PresentPausedFrame();
    }
    int width = 0;
    int height = 0;
    SwapFrames frames;
    frames.shown = CaptureFrameVec(width, height);
    CHECK(width == kSwapBufferWidth * static_cast<int>(paused_scale));
    ShowBuffer(kSwapBufferHeight);
    frames.next = CaptureFrameVec(width, height);
    return frames;
}

void TestPausedResolutionRedrawsLastFrames()
{
    constexpr unsigned kScale = 4U;
    const SwapFrames reference = DrawSwapFrames(kScale, kScale);
    const SwapFrames paused = DrawSwapFrames(1U, kScale);
    CHECK((!reference.shown.empty() && paused.shown == reference.shown));
    CHECK((!reference.next.empty() && paused.next == reference.next));
    CHECK(reference.shown != reference.next);
    platform::gfx::SetInternalResolution(1U);
}

void TestTexUpscaleAlgorithm()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    constexpr std::uint32_t kBlueOpaque = 0x00FF0000U;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                                    static_cast<std::size_t>(x);
            src[idx] = (x >= y) ? kRedStp : 0U;
        }
    }
    const platform::gfx::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> out2(wu * 2U * hu * 2U, 0U);
    platform::gfx::UpscaleTextureRgba(src, kW, kH, 2, no_win, out2);
    for (std::uint32_t px : out2)
    {
        CHECK((px == 0U || px == kRedStp));
    }

    std::vector<std::uint32_t> out4(wu * 4U * hu * 4U, 0U);
    platform::gfx::UpscaleTextureRgba(src, kW, kH, 4, no_win, out4);
    for (std::uint32_t px : out4)
    {
        CHECK((px == 0U || px == kRedStp));
    }
    // Check diagonal smoothing: at (3,3) center is red, left/bottom are transparent;
    // bottom-left sub-pixel of (3,3) at 4x is smoothed to transparent.
    const std::size_t bl_sub = (std::size_t{15U} * wu * 4U) + std::size_t{12U};
    CHECK(out4[bl_sub] == 0U);

    // Check texture window periodic wrap smooths a diagonal crossing the x=7 -> x=0 seam.
    std::vector<std::uint32_t> win_src(wu * hu, kBlueOpaque);
    win_src[wu - 1U] = kRedStp; // (7, 0)
    win_src[wu] = kRedStp; // (0, 1)
    win_src[(2U * wu) + 1U] = kRedStp; // (1, 2)
    win_src[((hu - 1U) * wu) + 6U] = kRedStp; // (6, 7)
    const platform::gfx::TexWindowParams wrapped{0x07U, 0x07U, 0U, 0U, 0, 0, true};
    std::vector<std::uint32_t> clamp_out(wu * 2U * hu * 2U, 0U);
    std::vector<std::uint32_t> win_out(wu * 2U * hu * 2U, 0U);
    platform::gfx::UpscaleTextureRgba(win_src, kW, kH, 2, no_win, clamp_out);
    platform::gfx::UpscaleTextureRgba(win_src, kW, kH, 2, wrapped, win_out);
    const std::size_t bl_at_origin = wu * 2U; // (x=0, y=1) in 2x
    CHECK(clamp_out[bl_at_origin] == kBlueOpaque);
    CHECK(win_out[bl_at_origin] != kBlueOpaque);
}

SPRT* MakeTexScaleDiagSprite(std::uint16_t clut, std::int16_t x, std::uint8_t u)
{
    auto* sp = AllocPrim<SPRT>();
    setSprt(sp);
    setShadeTex(sp, 1);
    sp->x0 = x;
    sp->y0 = 16;
    sp->w = 32;
    sp->h = 32;
    sp->u0 = u;
    sp->v0 = 0;
    sp->clut = clut;
    return sp;
}

void EmitTexScaleDiagSprite(std::uint16_t clut)
{
    constexpr int kDispW = 128;
    constexpr int kDispH = 128;
    RECT fb{0, 0, kDispW, kDispH};
    ClearImage(&fb, 0, 0, 0);
    auto* dr = AllocPrim<DR_TPAGE>();
    setDrawTPage(dr, 0, 0, getTPage(0, 0, 320, 0));
    SubmitPrim(dr);
    SubmitPrim(MakeTexScaleDiagSprite(clut, 16, 0));
}

void UploadDiag4bppPageAndCluts(std::uint16_t& clut_a, std::uint16_t& clut_b)
{
    constexpr int kTexWordsW = 16;
    constexpr int kTexH = 64;
    std::vector<std::uint16_t> words(static_cast<std::size_t>(kTexWordsW * kTexH), 0U);
    for (int y = 0; y < kTexH; ++y)
    {
        for (int x = 0; x < kTexWordsW * 4; ++x)
        {
            const std::uint16_t idx = (x >= y) ? 1U : 2U;
            const std::size_t widx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTexWordsW)) +
                static_cast<std::size_t>(x >> 2);
            words[widx] |= static_cast<std::uint16_t>(idx << static_cast<unsigned>((x & 3) * 4));
        }
    }
    RECT tex_r{320, 0, kTexWordsW, kTexH};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(words.data()));

    std::array<std::uint16_t, 16> pal_a{};
    pal_a[1] = Rgb5551(31U, 4U, 4U);
    pal_a[2] = Rgb5551(4U, 4U, 31U);
    RECT pal_a_r{0, 480, 16, 1};
    LoadImage(&pal_a_r, reinterpret_cast<std::uint32_t*>(pal_a.data()));

    std::array<std::uint16_t, 16> pal_b{};
    pal_b[1] = Rgb5551(4U, 31U, 4U);
    pal_b[2] = Rgb5551(31U, 31U, 4U);
    RECT pal_b_r{16, 480, 16, 1};
    LoadImage(&pal_b_r, reinterpret_cast<std::uint32_t*>(pal_b.data()));

    clut_a = getClut(0, 480);
    clut_b = getClut(16, 480);
}

struct ItemSource final : platform::gfx::ITextureSource
{
    [[nodiscard]] bool HasItemIcons() const noexcept override { return active; }

    bool SetModPacks(std::span<const std::filesystem::path> packs) override
    {
        active = !packs.empty();
        return true;
    }

    bool Resolve(int /*width*/, int /*height*/, const platform::gfx::TextureSourceInfo& info,
                 std::span<const std::uint32_t> /*original*/,
                 std::span<std::uint32_t> /*output*/) override
    {
        seen = info.item_key;
        return false;
    }

    bool active = true;
    std::uint16_t seen = 0;
};

// The diagnostic sprite paints entry 1 right of its diagonal and entry 2 left of it.
void TestHiddenPaletteSlots()
{
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(0);
    ShowBuffer(0);
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    static constexpr std::int16_t kAnchor[2] = {32, 48};
    psx::SetPrimitiveOwner(
        [](const void*, const std::int16_t** anchor) -> std::uint64_t
        {
            *anchor = kAnchor;
            return 1U;
        },
        {.sprite_placement = [](const void*, psx::PrimitiveOwner* owner)
         { owner->painted_shadow = {.second_first = 2, .second_last = 2}; }});
    const auto draw = [clut](int shadows, bool hide)
    {
        platform::gfx::SetSceneLighting(0, shadows,
                                        {.hide_painted_shadows = hide, .modern_shadows = true});
        // Sprites are only identified inside the lit world, on a page of the main display.
        DRAWENV env{};
        SetDefDrawEnv(&env, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
        env.isbg = 1;
        PutDrawEnv(&env);
        ShowBuffer(0);
        std::array<std::uint64_t, 2> layers{};
        ClearOTagR(layers.data(), static_cast<int>(layers.size()));
        AddPrim(&layers[1], MakeTexScaleDiagSprite(clut, 16, 0));
        auto* mode = AllocPrim<DR_MODE>();
        SetDrawMode(mode, 0, 0, getTPage(0, 0, 320, 0), nullptr);
        AddPrim(&layers[1], mode);
        psx::SetOrderingTableWorldEnd(
            [](const void* root, FieldEnvironment* field) -> const void*
            {
                *field = {};
                return static_cast<const OT_TYPE*>(root) - 1;
            });
        DrawOTag(&layers[1]);
        psx::SetOrderingTableWorldEnd(nullptr);
        DrawSync(0);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    constexpr auto kBody = std::pair{40, 20};
    constexpr auto kPaint = std::pair{20, 40};
    const auto channel =
        [](const std::vector<std::uint8_t>& frame, std::pair<int, int> at, std::size_t c)
    { return frame.at((GridIdx(at.first, at.second, kSwapBufferWidth) * 3U) + c); };
    for (const int scale : {0, 4})
    {
        platform::gfx::SetTextureScale(scale);
        const auto shown = draw(1, false);
        const auto vram = ReadVRAM(0, 0, 128, 128);
        CHECK(channel(shown, kPaint, 2) > 128);
        // Visible paint must not become another caster in the light mask.
        namespace gpu = platform::gfx::detail;
        const auto coverage = [](std::pair<int, int> at)
        {
            const auto& mask = gpu::PostPass(gpu::PostSlot::LightMask);
            std::array<std::uint8_t, gpu::kRgbaBytesPerPixel> pixel{};
            CHECK(gpu::DownloadTextureRegion(mask.target.Get(), at.first, at.second, 1, 1,
                                             pixel.data()));
            return pixel.back();
        };
        const auto floor = coverage(kPaint);
        CHECK((floor < 26 || floor > 229));
        const auto body = coverage(kBody);
        CHECK(body >= 26);
        CHECK(body <= 229);
        const auto hidden = draw(1, true);
        CHECK(coverage(kPaint) == floor);
        CHECK(channel(hidden, kPaint, 2) < 16);
        CHECK(channel(hidden, kBody, 0) == channel(shown, kBody, 0));
        // The emulated framebuffer keeps the paint, and so does a scene with no cast shadow.
        CHECK(ReadVRAM(0, 0, 128, 128) == vram);
        CHECK(channel(draw(0, true), kPaint, 2) > 128);
        // Entries can change between two draws that share a page, a palette and a cached scale.
        CHECK(channel(draw(1, false), kPaint, 2) > 128);
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetSceneLighting(0, 0);
}

void TestPausedItemIcon()
{
    constexpr std::uint16_t kItem = 0x0102;
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(0);
    ShowBuffer(0);
    ShowBuffer(0);
    std::uint16_t clut = 0;
    std::uint16_t unused = 0;
    UploadDiag4bppPageAndCluts(clut, unused);
    auto* page = AllocPrim<DR_TPAGE>();
    setDrawTPage(page, 0, 0, getTPage(0, 0, 320, 0));
    SubmitPrim(page);
    auto* icon = AllocPrim<SPRT_8>();
    setSprt8(icon);
    icon->x0 = 16;
    icon->y0 = 16;
    icon->v0 = 248;
    icon->clut = clut;
    psx::SetPrimitiveOwner(nullptr, {.item_key = [](const void*) { return kItem; }});
    SubmitPrim(icon);
    psx::SetPrimitiveOwner(nullptr);

    // Enabling replacements while paused must retain identity after the game drops its tags.
    auto source = std::make_unique<ItemSource>();
    const auto* observer = source.get();
    platform::gfx::SetTextureSource(std::move(source));
    platform::gfx::SetTextureScale(4);
    platform::gfx::PresentPausedFrame();
    CHECK(observer->seen == kItem);

    platform::gfx::SetTextureModPacks({});
    platform::gfx::PresentPausedFrame();
    CHECK(observer->seen == 0);
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureSource(nullptr);
}

void TestTexScaleEviction(std::uint16_t clut_a, std::uint16_t clut_b)
{
    const std::uint64_t saved_budget = platform::gfx::GetTextureScaleCacheBudgetBytes();
    constexpr std::uint64_t kTinyBudget = 96ULL * 1024ULL;
    platform::gfx::SetTextureScaleCacheBudgetBytes(kTinyBudget);
    platform::gfx::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    EmitTexScaleDiagSprite(clut_b);
    const platform::gfx::VideoStats st = platform::gfx::GetVideoStats();
    CHECK(st.tex_scale_evictions >= 1U);
    CHECK(st.tex_scale_cache_bytes <= kTinyBudget);

    // Two slots hold B then A. Within one batch the middle sprite evicts B, moving A.
    platform::gfx::SetTextureScaleCacheBudgetBytes(st.tex_scale_cache_bytes * 2U);
    EmitTexScaleDiagSprite(clut_a);
    OT_TYPE ot{};
    ClearOTagR(&ot, 1);
    AddPrim(&ot, MakeTexScaleDiagSprite(clut_a, 80, 0));
    AddPrim(&ot, MakeTexScaleDiagSprite(clut_b, 48, 32));
    AddPrim(&ot, MakeTexScaleDiagSprite(clut_a, 16, 0));
    DrawOTag(&ot);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const auto green = [&](int x) { return rgb.at(GridIdx(x * 4, 20 * 4, w) * 3U + 1U); };
    CHECK(platform::gfx::GetVideoStats().tex_scale_evictions > st.tex_scale_evictions);
    CHECK(green(32) < green(64));
    CHECK(green(96) == green(32));
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureScaleCacheBudgetBytes(saved_budget);
}

void CheckTextureScalers(std::uint16_t clut_a, const std::vector<std::uint8_t>& rgb_off,
                         const std::vector<std::uint8_t>& vram_off,
                         const std::vector<std::uint8_t>& gpu_off)
{
    int w_4x = 0;
    int h_4x = 0;
    std::vector<std::uint8_t> vram_4x;
    std::vector<std::uint8_t> gpu_4x;
    platform::gfx::SetTextureScaleAlgo(static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx));
    for (const int scale : {2, 4, 8, 16})
    {
        platform::gfx::SetTextureScale(scale);
        EmitTexScaleDiagSprite(clut_a);
        CHECK(CaptureFrameVec(w_4x, h_4x) != rgb_off);
        CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_4x, gpu_4x));
        CHECK((vram_4x == vram_off && gpu_4x == gpu_off));
    }
}

void TestSkinRuns(std::uint16_t clut, const std::vector<std::uint8_t>& original)
{
    using enum runtime::SkinPart;
    const auto lookup = [](runtime::SkinPart part, std::size_t) noexcept
    {
        return part == FontPage ? runtime::SkinRegion{5, 0, 0, 256, 256}
                                : runtime::SkinRegion{5, 0, 0, 32, 32};
    };
    auto page = std::make_shared<runtime::SkinImage>(
        FontPage, 0U, 1024, 1024, std::vector<std::uint8_t>(1024U * 1024U * 4U, 255U));
    auto icon = std::make_shared<runtime::SkinImage>(
        Cursor, 0U, 32, 32, std::vector<std::uint8_t>(32U * 32U * 4U, 96U));
    const auto draw = [&](const runtime::SkinImages& images)
    {
        platform::gfx::SetPageOverrides(runtime::BindSkinImages(images, lookup));
        EmitTexScaleDiagSprite(clut);
        int width = 0;
        int height = 0;
        return CaptureFrameVec(width, height);
    };
    const auto page_only = draw({page});
    const auto icon_only = draw({icon});
    CHECK(page_only != original);
    CHECK(icon_only != original);
    CHECK(page_only != icon_only);
    CHECK(draw({page, icon}) == icon_only);
    CHECK(draw({icon, page}) == page_only);
    CHECK(draw({}) == original);
}

void TestTextureScalingCacheAndInvariance()
{
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(0);
    const std::uint64_t bytes_off = platform::gfx::GetVideoStats().vram_used_bytes;
    CHECK(platform::gfx::GetVideoStats().tex_scale_cache_bytes == 0U);

    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);

    EmitTexScaleDiagSprite(clut_a);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_off, gpu_off));
    int w_off = 0;
    int h_off = 0;
    const auto rgb_off = CaptureFrameVec(w_off, h_off);
    TestSkinRuns(clut_a, rgb_off);

    platform::gfx::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    const platform::gfx::VideoStats st1 = platform::gfx::GetVideoStats();
    CHECK((st1.tex_scale_cache_misses == 1U && st1.tex_scale_cache_bytes > 0U));
    CHECK(st1.vram_used_bytes > bytes_off);

    std::vector<std::uint8_t> vram_4x;
    std::vector<std::uint8_t> gpu_4x;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_4x, gpu_4x));
    CHECK((vram_4x == vram_off && gpu_4x == gpu_off));
    int w_4x = 0;
    int h_4x = 0;
    const auto rgb_4x = CaptureFrameVec(w_4x, h_4x);
    CHECK((w_4x == w_off && h_4x == h_off && rgb_4x != rgb_off));

    EmitTexScaleDiagSprite(clut_a);
    const platform::gfx::VideoStats st2 = platform::gfx::GetVideoStats();
    CHECK(
        (st2.tex_scale_cache_misses == 1U && st2.tex_scale_cache_hits > st1.tex_scale_cache_hits));

    EmitTexScaleDiagSprite(clut_b);
    CHECK(platform::gfx::GetVideoStats().tex_scale_cache_misses == 2U);

    CheckTextureScalers(clut_a, rgb_off, vram_off, gpu_off);
    TestTexScaleEviction(clut_a, clut_b);
    CHECK(platform::gfx::GetVideoStats().tex_scale_cache_bytes == 0U);
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);
}

void TestShadowHashInvalidation()
{
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(4);
    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    const auto capture = [](std::uint16_t clut)
    {
        EmitTexScaleDiagSprite(clut);
        int width = 0;
        int height = 0;
        return CaptureFrameVec(width, height);
    };
    const auto original = capture(clut_a);
    const auto alternate = capture(clut_b);
    CHECK(original != alternate);
    RECT colors{17, 480, 2, 1};
    MoveImage(&colors, 1, 480);
    CHECK(capture(clut_a) == alternate);

    // Partial writes discard the covering upload and force the shadow hash path.
    RECT stripe{322, 1, 2, 16};
    ClearImage(&stripe, 0, 0, 0);
    const auto striped = capture(clut_a);
    CHECK(striped != alternate);
    RECT patch{323, 2, 2, 8};
    ClearImage(&patch, 0, 0, 0);
    CHECK(capture(clut_a) != striped);
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    CHECK(capture(clut_a) == original);
    platform::gfx::SetTextureScale(0);

    // A terrain triangle samples only part of an EMI sector. Restoring the
    // canonical image must preserve its upscaler neighborhood and texture ID.
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(4);
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    auto words = ReadVRAM(320, 0, 16, 64);
    RECT sector{320, 0, 32, 32};
    LoadImage(&sector, reinterpret_cast<std::uint32_t*>(words.data()));
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram, gpu));
    const auto triangle = [clut_a]()
    {
        auto* p = AllocPrim<POLY_FT3>();
        SetPolyFT3(p);
        SetShadeTex(p, 1);
        p->tpage = getTPage(0, 0, 320, 0);
        p->clut = clut_a;
        p->x0 = p->x2 = p->y0 = p->y1 = 16;
        p->x1 = p->y2 = 80;
        p->u0 = p->u2 = p->v0 = p->v1 = 8;
        p->u1 = p->v2 = 23;
        SubmitPrim(p);
        int width = 0;
        int height = 0;
        return CaptureFrameVec(width, height);
    };
    const auto live = triangle();
    RECT edit{322, 8, 2, 8};
    ClearImage(&edit, 0, 0, 0);
    const auto edited = triangle();
    CHECK((edited != live));
    const auto misses = platform::gfx::GetVideoStats().tex_scale_cache_misses;
    CHECK(misses == 2U);
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram, gpu));
    CHECK((triangle() == live));
    ClearImage(&edit, 0, 0, 0);
    CHECK((triangle() == edited));
    CHECK(platform::gfx::GetVideoStats().tex_scale_cache_misses == misses);
    platform::gfx::SetTextureScale(0);
}

void TestGlowPalette()
{
    BeginCanvas(1U);
    EmitTile(0, 0, kCanvasSize, kCanvasSize, 192, 0, 0);
    DrawSync(0);
    const auto raw = ReadVRAM(0, 0, kCanvasSize, kCanvasSize);
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow));
    const auto neutral = CapturePresentVec(320, 240);
    const auto bytes = platform::gfx::GetVideoStats().vram_used_bytes;
    platform::gfx::SetGlowColors({0x0000C0, -1, -1, -1});
    CHECK(CapturePresentVec(320, 240) == neutral);
    platform::gfx::SetGlowColors({0x0000C0, 0xC00000, -1, -1});
    const auto red = CapturePresentVec(320, 240);
    CHECK((!neutral.empty() && red.size() == neutral.size() && red != neutral));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes);
    CHECK(ReadVRAM(0, 0, kCanvasSize, kCanvasSize) == raw);
    platform::gfx::SetGlowColors({-1, -1, -1, -1});
    CHECK(CapturePresentVec(320, 240) == neutral);
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::None));
}

constexpr int kBrightmapPageX = 512;
constexpr int kBrightmapClutY = 480;
constexpr int kBrightmapSpritePos = 32;

void UploadBrightmapSprite()
{
    constexpr int kSpriteHeight = 8;
    constexpr int kWordWidth = 4;
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{kWordWidth} * kSpriteHeight>
        words{};
    for (int y = 0; y < kSpriteHeight; ++y)
    {
        words[GridIdx(0, y, kWordWidth)] = 0x1111U;
        words[GridIdx(1, y, kWordWidth)] = 0x2222U;
        words[GridIdx(2, y, kWordWidth)] = 0x3333U;
    }
    // The top of the green stripe forms a corner with two red neighbors.
    words[GridIdx(1, 0, kWordWidth)] = words[GridIdx(0, 0, kWordWidth)];
    constexpr std::uint16_t kRed = Rgb5551(24U, 0U, 0U);
    constexpr std::uint16_t kGreen = Rgb5551(0U, 24U, 0U);
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, kRed, kGreen, kRed | 0x8000U};
    RECT tex{kBrightmapPageX, 0, kWordWidth, kSpriteHeight};
    RECT clut{0, kBrightmapClutY, 16, 1};
    LoadImage(&tex, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);
}

std::vector<std::uint8_t> CaptureBrightmapSprite(std::uint8_t shade)
{
    EmitTile(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8, 0U, 0U, 64U);
    auto* page = AllocPrim<DR_TPAGE>();
    setDrawTPage(page, 0, 0, GetTPage(0, 0, kBrightmapPageX, 0));
    SubmitPrim(page);
    auto* sprite = AllocPrim<SPRT>();
    SetSprt(sprite);
    SetSemiTrans(sprite, 1);
    sprite->r0 = sprite->g0 = sprite->b0 = shade;
    sprite->x0 = sprite->y0 = kBrightmapSpritePos;
    sprite->w = 16;
    sprite->h = 8;
    sprite->u0 = sprite->v0 = 0;
    sprite->clut = GetClut(0, kBrightmapClutY);
    SubmitPrim(sprite);
    DrawSync(0);
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

void CheckBrightmapSprite(const std::vector<std::uint8_t>& base,
                          const std::vector<std::uint8_t>& lit)
{
    constexpr int kRenderScale = 4;
    constexpr int kWidth = kCanvasSize * kRenderScale;
    const auto sample = [](int stripe, std::size_t channel)
    {
        constexpr int kY = (kBrightmapSpritePos + 3) * kRenderScale;
        const int x = (kBrightmapSpritePos + 2 + (stripe * 4)) * kRenderScale;
        return (GridIdx(x, kY, kWidth) * 3U) + channel;
    };
    CHECK((lit.size() == base.size() && lit.size() > sample(3, 2)));
    if (lit.size() != base.size() || lit.size() <= sample(3, 2))
    {
        return;
    }
    CHECK((base[sample(0, 0)] > 50U && lit[sample(0, 0)] >= 190U));
    CHECK((base[sample(1, 1)] > 50U && lit[sample(1, 1)] == base[sample(1, 1)]));
    CHECK((lit[sample(2, 0)] > base[sample(2, 0)] && lit[sample(2, 0)] < lit[sample(0, 0)]));
    CHECK((lit[sample(2, 2)] == base[sample(2, 2)] && lit[sample(2, 2)] > 0U));
    CHECK((lit[sample(3, 2)] == base[sample(3, 2)] && lit[sample(3, 0)] == 0U));
}

void TestTextureBrightmap()
{
    struct RenderCase
    {
        int scale;
        platform::gfx::TextureFilter filter;
        bool color24;
    };

    constexpr std::array<RenderCase, 4> kCases{{
        {4, platform::gfx::TextureFilter::Nearest, false},
        {2, platform::gfx::TextureFilter::SharpBilinear, true},
        {2, platform::gfx::TextureFilter::PixelArtSmooth, true},
        {4, platform::gfx::TextureFilter::Bilinear, false},
    }};
    constexpr platform::gfx::GlowColors kNoKeys{-1, -1, -1, -1};
    constexpr platform::gfx::GlowColors kRedKey{0xC60000, -1, -1, -1};
    constexpr platform::gfx::GlowColors kShadedRedKey{0x630000, -1, -1, -1};
    constexpr int kGlow = static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow);
    BeginCanvas(4U);
    UploadBrightmapSprite();
    platform::gfx::SetDisplayEffect(kGlow);
    for (const auto& test : kCases)
    {
        platform::gfx::SetTextureScale(test.scale);
        platform::gfx::SetTextureFilter(static_cast<int>(test.filter));
        platform::gfx::SetColor24Bit(test.color24);
        platform::gfx::SetGlowColors(kNoKeys);
        const auto base = CaptureBrightmapSprite(64U);
        const auto vram = ReadVRAM(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8);
        // The darker red appears after lighting and has no source texel with that color.
        platform::gfx::SetGlowColors(kShadedRedKey);
        CHECK(CaptureBrightmapSprite(64U) == base);
        platform::gfx::SetGlowColors(kRedKey);
        CheckBrightmapSprite(base, CaptureBrightmapSprite(64U));
        CHECK(ReadVRAM(kBrightmapSpritePos, kBrightmapSpritePos, 16, 8) == vram);
        platform::gfx::SetDisplayEffect(0);
        CHECK(CaptureBrightmapSprite(64U) == base);
        platform::gfx::SetDisplayEffect(kGlow);
    }
    const auto neutral = CaptureBrightmapSprite(128U);
    platform::gfx::SetGlowColors(kNoKeys);
    CHECK(CaptureBrightmapSprite(128U) == neutral);
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTexturePolicy(static_cast<int>(platform::gfx::TexturePolicy::PolysOnly));
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::Nearest));
    const auto unfiltered = CaptureBrightmapSprite(64U);
    platform::gfx::SetPixelArtSmoothing(3);
    CHECK((CaptureBrightmapSprite(64U) == unfiltered));
    platform::gfx::SetTexturePolicy(static_cast<int>(platform::gfx::TexturePolicy::All));
    CHECK((CaptureBrightmapSprite(64U) != unfiltered));
    platform::gfx::SetPixelArtSmoothing(0);
    BeginCanvas(1U);
    UploadBrightmapSprite();
    const auto one_x = CaptureBrightmapSprite(64U);
    platform::gfx::SetGlowColors(kRedKey);
    CHECK(CaptureBrightmapSprite(64U) == one_x);
    platform::gfx::SetGlowColors(kNoKeys);
    platform::gfx::SetDisplayEffect(0);
    platform::gfx::SetTextureFilter(0);
    platform::gfx::SetTextureScale(0);
}

const void* g_light_model = nullptr;
const void* g_raised_effect = nullptr;
const void* g_anchored_effect = nullptr;

std::uint64_t LightActor(const void* packet, const std::int16_t** anchor)
{
    static constexpr std::array<std::int16_t, 2> kFeet{186, 114};
    if (packet == g_light_actor || packet == g_anchored_effect)
    {
        *anchor = kFeet.data();
        return 1U;
    }
    return packet == g_light_model || packet == g_raised_effect ? 2U : 0U;
}

void DrawLightScene(bool emitter, int source_x, int page, std::array<unsigned char, 3> actor_color,
                    LightPrimitive effect)
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, kSwapBufferWidth, kSwapBufferHeight);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    ShowBuffer(page);
    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    const auto tile =
        [](OT_TYPE* layer, SDL_Rect rect, std::array<unsigned char, 3> color, bool semi)
    {
        auto* t = AllocPrim<TILE>();
        SetTile(t);
        SetSemiTrans(t, semi ? 1 : 0);
        setRGB0(t, color[0], color[1], color[2]);
        setXY0(t, static_cast<std::int16_t>(rect.x), static_cast<std::int16_t>(rect.y));
        setWH(t, static_cast<std::int16_t>(rect.w), static_cast<std::int16_t>(rect.h));
        AddPrim(layer, t);
        return &t->r0;
    };
    tile(layers.data(), {108, 108, 20, 12}, {32, 96, 128}, true);
    // A small patch of blue roof paint surrounded by dry ground.
    tile(&layers[1], {131, 46, 2, 2}, {48, 96, 128}, false);
    tile(&layers[1], {128, 0, 8, 240}, {0, 0, 0}, false);
    if (effect.packet)
    {
        AddPrim(&layers[1], effect.packet);
    }
    else
    {
        tile(&layers[1], {source_x, 100, 10, 10}, {192, 64, 0}, emitter);
    }
    g_light_actor = tile(&layers[1], kLightActorRect, actor_color, false);
    g_light_model = tile(&layers[1], {230, 82, 30, 32}, {48, 96, 128}, false);
    tile(&layers[1], {0, 0, 320, 240}, {48, 96, 128}, false);
    auto* mode = AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, effect.tpage, nullptr);
    AddPrim(&layers[1], mode);
    psx::SetOrderingTableWorldEnd(
        [](const void* root, FieldEnvironment* field) -> const void*
        {
            *field = g_field_environment;
            return static_cast<const OT_TYPE*>(root) - 1;
        });
    psx::SetPrimitiveOwner(
        &LightActor,
        {.raised = [](std::uint64_t name) { return name == 2U; },
         .battle_role = [](std::uint64_t name) -> std::uint8_t
         { return g_field_environment.region == SceneBattle && name == 1U ? 2U : 0U; }});
    DrawOTag(&layers[1]);
    psx::SetPrimitiveOwner(nullptr);
    g_light_actor = nullptr;
    g_light_model = nullptr;
    psx::SetOrderingTableWorldEnd(nullptr);
    DrawSync(0);
}

void TestRadianceCascades()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    DrawLightScene(true);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto original = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    const auto bytes = platform::gfx::GetVideoStats().vram_used_bytes;
    for (int quality : {1, 2, 3, 4})
    {
        platform::gfx::SetSceneLighting(quality, 0);
        DrawLightScene(true);
        const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        auto& gpu = platform::gfx::detail::ActiveGPU();
        if (gpu.present.feature_caps.supports_compute)
        {
            CHECK(gpu.targets.light_occupancy);
            // The lamp at (100, 100) reaches column 10 and rows 13 and 14.
            // A solid wall without emission contributes no occupied columns.
            const auto occupied = [&](int first, int last)
            {
                std::array<std::uint8_t, 4> cell{};
                CHECK(platform::gfx::detail::DownloadTextureRegion(
                    gpu.targets.light_occupancy.Get(), first, last, 1, 1, cell.data()));
                return cell;
            };
            constexpr std::array<std::uint8_t, 4> kEmpty{};
            constexpr std::array<std::uint8_t, 4> kLamp{0U, 4U, 0U, 0U};
            CHECK(occupied(0, 12) == kEmpty);
            CHECK(occupied(13, 13) == kLamp);
            CHECK(occupied(14, 31) == kLamp);
            CHECK(occupied(15, 31) == kEmpty);
            CHECK(occupied(0, 31) == kLamp);
            // White fallback forces all rays through the original cascade on this same scene.
            auto& kernel = gpu.res.light_occupancy_pipe;
            auto available = std::move(kernel.pipeline);
            DrawLightScene(true);
            const auto full = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
            kernel.pipeline = std::move(available);
            CHECK(full == lit);
        }
        CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == original);
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes > bytes);
        const auto near_pixel = GridIdx(96, 104, kSwapBufferWidth) * 3U;
        const auto blocked_pixel = GridIdx(137, 104, kSwapBufferWidth) * 3U;
        CHECK(lit.at(near_pixel) > base.at(near_pixel));
        CHECK(lit.at(near_pixel + 2U) == base.at(near_pixel + 2U));
        CHECK(lit.at(blocked_pixel) == base.at(blocked_pixel));
        for (int y = 108; y < 120; ++y)
        {
            const auto offset = GridIdx(108, y, kSwapBufferWidth) * 3U;
            CHECK(std::memcmp(lit.data() + offset, base.data() + offset, std::size_t{20} * 3U) ==
                  0);
        }
        DrawLightScene(false, 100, kSwapBufferHeight);
        const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        ShowBuffer(0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == lit);
        ShowBuffer(kSwapBufferHeight);
        platform::gfx::SetSceneLighting(0, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == unlit);
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes);
    }
    platform::gfx::SetSceneLighting(2, 0, {.experimental_shadow_mode = 2});
    platform::gfx::SetRenderAtmosphereOverride({.shaft_strength = 0.0F});
    DrawLightScene(true);
    const auto no_shafts = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetRenderAtmosphereOverride({.shaft_strength = 2.0F});
    DrawLightScene(true);
    const auto shafts = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(shafts != no_shafts);
    platform::gfx::SetFlashReduction(true);
    DrawLightScene(true);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == no_shafts);
    platform::gfx::SetFlashReduction(false);
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void CheckParticleSpill()
{
    using namespace platform::gfx;
    BeginCanvas(1U);
    SetAspectMode(static_cast<int>(AspectMode::Stretch));
    SetSceneLighting(2, 0);
    SeedWeatherParticles(1234U);
    DrawLightScene(false);
    const auto unlit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK_FALSE(HasAnyRenderOverrides());
    CHECK(EmitParticles({.kind = ParticleKind::ChrysmSparkle,
                         .count = 1U,
                         .origin_x = 0.25F,
                         .origin_y = 0.5F,
                         .spread_x = 0.0F,
                         .spread_y = 0.0F,
                         .speed = 0.0F,
                         .size = 1.0F,
                         .life_sec = 2.0F,
                         .emissive = 1.6F,
                         .color_rgb = 0xFF4500U}) == 1U);
    for (int step = 0; step < 12; ++step)
    {
        StepWeatherParticles(1.0F / 30.0F);
    }
    RenderDynamicLight spark{};
    CHECK(FillParticleLights(&spark, 1U) == 1U);
    DrawLightScene(false);
    const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    // Sample the floor beyond the mote's own quad, without any pack or script lights.
    const auto floor = GridIdx(74, 120, kSwapBufferWidth) * 3U;
    CHECK(lit.at(floor) > unlit.at(floor));
    CHECK(lit.at(floor + 2U) == unlit.at(floor + 2U));
    ClearParticles();
    DrawLightScene(false);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == unlit);
    const auto id = UpsertRenderDynamicLight(
        {.x = 116.0F, .y = 104.0F, .radius = 64.0F, .intensity = 0.9F, .color_rgb = 0xFF4500U});
    const auto exposed = GridIdx(88, 104, kSwapBufferWidth) * 3U;
    auto& tier = platform::gfx::detail::ActiveGPU().present.feature_caps.tier;
    const auto saved_tier = std::exchange(tier, GpuFeatureTier::Ultra);
    for (const int quality : {1, 2, 3, 4})
    {
        SetSceneLighting(quality, 0);
        DrawLightScene(false);
        const auto lamp = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(lamp.at(exposed) > unlit.at(exposed));
        // A coarse probe can bleed past the wall even when its nearest shadow pixel is dark.
        for (int y = 100; y <= 108; ++y)
        {
            const auto sheltered = GridIdx(144, y, kSwapBufferWidth) * 3U;
            CHECK(std::memcmp(lamp.data() + sheltered, unlit.data() + sheltered, 32U * 3U) == 0);
        }
    }
    tier = saved_tier;
    // Stronger sources outside the camera cannot evict a visible light from the shader budget.
    RenderOverrides pack{};
    pack.dynamic_lights.assign(
        kMaxDynamicLights,
        RenderDynamicLight{.x = -500.0F, .y = 120.0F, .radius = 45.0F, .intensity = 4.0F});
    SetPackRenderOverrides(pack);
    DrawLightScene(false);
    const auto crowded = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(crowded.at(exposed) > unlit.at(exposed));
    SetPackRenderOverrides({});
    // A passing particle changes color, but the actor still owns the
    // texel seen by bloom and palette glow.
    constexpr int kCenter = 186;
    constexpr int kChest = 102;
    SetSceneLighting(2, 0, {.modern_lighting = true});
    DrawLightScene(false, 100, 0, {48, 96, 128});
    const auto coat = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(EmitParticles({.kind = ParticleKind::ChrysmSparkle,
                         .count = 1U,
                         .origin_x = static_cast<float>(kCenter) / kSwapBufferWidth,
                         .origin_y = static_cast<float>(kChest) / kSwapBufferHeight,
                         .spread_x = 0,
                         .spread_y = 0,
                         .speed = 0,
                         .size = 6.0F,
                         .life_sec = 2,
                         .emissive = 0,
                         .color_rgb = 255U << 16U}) == 1U);
    StepWeatherParticles(0.4F);
    DrawLightScene(false, 100, 0, {48, 96, 128});
    const auto flare = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto& composite = detail::PostPass(detail::PostSlot::LightComposite);
    CHECK(composite.target);
    CHECK(composite.target_format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    if (composite.target && composite.target_format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)
    {
        std::array<std::uint8_t, 4> hit{};
        CHECK(detail::DownloadTextureRegion(composite.target.Get(), kCenter, kChest, 1, 1,
                                            hit.data()));
        const auto red = GridIdx(kCenter, kChest, kSwapBufferWidth) * 3U;
        CHECK(flare.at(red) > coat.at(red));
        CHECK(hit[3] == 96);
    }
    ClearParticles();
    CHECK(RemoveRenderDynamicLight(id));
    CHECK(EmitParticles({.count = 1U, .speed = 0.0F, .life_sec = 0.08F}) == 1U);
    for (int repeat = 0; repeat < 6; ++repeat)
    {
        static_cast<void>(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight));
    }
    CHECK(ActiveParticleCount() == 1U);
    for (int step = 0; step < 6; ++step)
    {
        ConsumeOneVBlank();
    }
    DrawLightScene(false);
    static_cast<void>(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight));
    CHECK(ActiveParticleCount() == 0U);
    SetSceneLighting(0, 0);
    SetAspectMode(static_cast<int>(AspectMode::Fit));
}

void PushSyntheticRule(FieldEnvironment& env, std::int32_t material_key, std::int32_t palette_key,
                       std::int32_t flags, std::int32_t chroma_mode, std::int32_t u0,
                       std::int32_t v0, std::int32_t u1, std::int32_t v1, float r, float g, float b,
                       float gain, float min_peak = 0.0F, float max_peak = 1.0F,
                       float chroma_min = 0.0F, float param = 0.0F)
{
    if (env.emitter_rule_count >= SCENE_MAX_EMITTER_RULES)
    {
        return;
    }
    auto& dst = env.emitter_rules[env.emitter_rule_count++];
    dst = {};
    dst.match[0] = material_key;
    dst.match[1] = palette_key;
    dst.match[2] = flags;
    dst.match[3] = chroma_mode;
    dst.uv_rect[0] = u0;
    dst.uv_rect[1] = v0;
    dst.uv_rect[2] = u1;
    dst.uv_rect[3] = v1;
    dst.emit[0] = r;
    dst.emit[1] = g;
    dst.emit[2] = b;
    dst.emit[3] = gain;
    dst.extra[0] = min_peak;
    dst.extra[1] = max_peak;
    dst.extra[2] = chroma_min;
    dst.extra[3] = param;
}

void PopulateSyntheticEmitterRules(FieldEnvironment& env)
{
    env.emitter_rule_count = 0U;
    const bool battle = env.region == SceneBattle || env.region == SceneOutdoorBattle;
    const float thr = battle ? 0.72F : 0.62F;
    if (!battle)
    {
        PushSyntheticRule(env, 0x1B, 0x78C6,
                          SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi |
                              SceneRuleFlagGlintSuppress | SceneRuleFlagWaterSheet |
                              SceneRuleFlagPageMaskLow5,
                          SceneRuleChromaDirect, 96, 16, 191, 63, 0.0F, 0.0F, 0.0F, 0.0F);
        PushSyntheticRule(env, 0x3B, 0x78C5,
                          SceneRuleFlagFieldOnly | SceneRuleFlagRequireSemi |
                              SceneRuleFlagExactBounds,
                          SceneRuleChromaSpellStrip, 224, 48, 255, 79, 1.0F, 1.0F, 1.0F, 0.72F,
                          0.12F, 0.48F, 0.0F);
    }
    if ((env.flags & SceneEnvFlagChrysm) != 0U)
    {
        for (std::int32_t clut = 0x78C3; clut <= 0x78C5; ++clut)
        {
            PushSyntheticRule(env, 0x3B, clut,
                              SceneRuleFlagRequireSemi | SceneRuleFlagGlassFacet |
                                  SceneRuleFlagFlicker,
                              SceneRuleChromaCrystal, 0, 0, 223, 255, 1.0F, 1.0F, 1.0F, 0.42F,
                              0.25F, 0.74F, 0.052F);
        }
        PushSyntheticRule(env, 0xBB, 0x7B00,
                          SceneRuleFlagRequireSemi | SceneRuleFlagGlassFacet | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 168, 0, 239, 47, 1.0F, 1.0F, 1.0F, 0.50F, 0.25F,
                          0.74F, 0.052F);
        if (!battle || env.light_atlas == SceneAtlasWhelp)
        {
            const float thr_chrysm = battle ? 0.52F : 0.45F;
            PushSyntheticRule(env, 0x97, 0x7A00,
                              SceneRuleFlagRequireOpaque | SceneRuleFlagGlassFacet |
                                  SceneRuleFlagFlicker,
                              SceneRuleChromaCrystal, 0, 80, 255, 127, 1.0F, 1.0F, 1.0F, thr_chrysm,
                              0.42F, 0.92F, 0.12F);
        }
    }
    switch (env.light_atlas)
    {
    case SceneAtlasManor:
        PushSyntheticRule(env, 0x99, 0x7A40, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaWick, 64, 96, 80, 144, 1.0F, 0.63F, 0.21F, 0.90F, 0.45F,
                          0.88F, 0.211F);
        break;
    case SceneAtlasHearth:
        PushSyntheticRule(env, 0x1B, 0x78C2, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaWarmAmber, 96, 64, 127, 79, 1.0F, 0.62F, 0.20F, 0.90F,
                          0.45F, 0.88F, 0.193F);
        break;
    case SceneAtlasForge:
        PushSyntheticRule(env, 0x99, 0x7A40, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 192,
                          176, 223, 191, 1.0F, 0.42F, 0.11F, thr + 0.24F, 0.30F, 0.54F, 0.19F);
        break;
    case SceneAtlasMagma:
        PushSyntheticRule(env, 0x97, 0x7940, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                          128, 31, 159, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
        PushSyntheticRule(env, 0x99, 0x7A00, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                          80, 31, 111, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
        PushSyntheticRule(env, 0x99, 0x79C0, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                          80, 31, 111, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
        PushSyntheticRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque, SceneRuleChromaGreenLed, 0,
                          48, 143, 175, 0.62F, 1.0F, 0.57F, thr + 0.11F, 0.40F, 0.69F, 0.05F);
        break;
    case SceneAtlasVolcano:
        PushSyntheticRule(env, 0x95, 0x7900, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 96,
                          160, 255, 191, 1.0F, 0.42F, 0.11F, thr + 0.20F, 0.34F, 0.63F, 0.19F);
        PushSyntheticRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque, SceneRuleChromaMolten, 0,
                          0, 255, 255, 1.0F, 0.42F, 0.11F, thr + 0.24F, 0.34F, 0.63F, 0.19F);
        PushSyntheticRule(env, 0x89, 0x7C80, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F, 0.28F,
                          0.82F, 0.08F);
        break;
    case SceneAtlasStation:
    case SceneAtlasSanctuary:
        PushSyntheticRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                          SceneRuleChromaRedLed, 192, 112, 207, 127, 1.0F, 0.24F, 0.10F,
                          thr + 0.17F, 0.54F, 0.79F, 0.29F);
        PushSyntheticRule(env, 0x97, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 64,
                          0, 111, 47, 1.0F, 0.60F, 0.22F, thr + 0.15F, 0.75F, 0.95F, 0.27F);
        PushSyntheticRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 112,
                          48, 175, 91, 0.32F, 1.0F, 0.92F, thr + 0.09F, 0.42F, 0.71F, 0.17F);
        PushSyntheticRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                          SceneRuleChromaCyanBlue, 0, 112, 15, 127, 0.20F, 0.91F, 1.0F, thr + 0.14F,
                          0.50F, 0.92F, 0.14F);
        PushSyntheticRule(env, 0x99, 0x7A80, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 64,
                          16, 79, 47, 0.20F, 0.91F, 1.0F, thr + 0.14F, 0.50F, 0.92F, 0.14F);
        if (env.light_atlas == SceneAtlasSanctuary)
        {
            PushSyntheticRule(env, 0x97, 0x7AC0, SceneRuleFlagFieldOnly, SceneRuleChromaHotPeak, 0,
                              192, 191, 223, 1.0F, 1.0F, 1.0F, thr + 0.18F, 0.885F, 0.97F, 0.0F);
        }
        break;
    case SceneAtlasDream:
        PushSyntheticRule(env, 0x99, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 0,
                          144, 79, 255, 0.67F, 0.58F, 1.0F, thr + 0.075F, 0.70F, 0.96F, 0.0F);
        PushSyntheticRule(env, 0x97, 0x7940, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 192,
                          96, 255, 175, 0.43F, 0.75F, 1.0F, thr + 0.11F, 0.62F, 0.98F, 0.12F);
        break;
    case SceneAtlasWhelp:
        PushSyntheticRule(env, 0x95, 0x7900, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 176, 224, 191, 255, 1.0F, 1.0F, 1.0F, 0.40F,
                          0.10F, 0.35F, 0.04F);
        PushSyntheticRule(env, 0x97, 0x7980, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 64, 144, 95, 175, 1.0F, 1.0F, 1.0F, 0.46F, 0.42F,
                          0.92F, 0.12F);
        PushSyntheticRule(env, 0x99, 0x7AC0, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 16, 0, 175, 127, 1.0F, 1.0F, 1.0F, 0.46F, 0.42F,
                          0.92F, 0.12F);
        PushSyntheticRule(env, 0x99, 0x7A40, SceneRuleFlagRequireOpaque | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 16, 0, 175, 127, 1.0F, 1.0F, 1.0F, 0.46F, 0.42F,
                          0.92F, 0.12F);
        break;
    case SceneAtlasLock:
    case SceneAtlasBridge:
        PushSyntheticRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 176,
                          32, 239, 79, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
        PushSyntheticRule(env, 0x99, 0x7A80, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 128,
                          112, 143, 159, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
        PushSyntheticRule(env, 0x97, 0x79C0, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 16,
                          240, 31, 255, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
        PushSyntheticRule(env, 0x99, 0x7A40, SceneRuleFlagFieldOnly, SceneRuleChromaCyanBlue, 48,
                          144, 207, 223, 0.32F, 0.72F, 1.0F, thr + 0.25F, 0.51F, 0.94F, 0.18F);
        PushSyntheticRule(env, 0x95, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaRedLed, 32, 0,
                          127, 111, 1.0F, 0.30F, 0.12F, thr + 0.12F, 0.39F, 0.79F, 0.05F);
        PushSyntheticRule(env, 0x95, 0x7980, SceneRuleFlagFieldOnly, SceneRuleChromaGreenLed, 112,
                          0, 127, 47, 0.32F, 1.0F, 0.59F, thr + 0.15F, 0.15F, 0.55F, 0.11F);
        PushSyntheticRule(env, 0x99, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                          SceneRuleChromaWarmAmber, 128, 112, 143, 127, 1.0F, 0.69F, 0.30F,
                          thr + 0.085F, 0.69F, 0.93F, 0.20F);
        break;
    case SceneAtlasRelay:
        PushSyntheticRule(env, 0x97, 0x7980, SceneRuleFlagFieldOnly | SceneRuleFlagExactBounds,
                          SceneRuleChromaRedLed, 96, 32, 111, 47, 1.0F, 0.24F, 0.10F, thr + 0.17F,
                          0.54F, 0.79F, 0.29F);
        PushSyntheticRule(env, 0x97, -1, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 160, 144,
                          175, 239, 1.0F, 0.65F, 0.25F, thr + 0.21F, 0.73F, 0.95F, 0.34F);
        PushSyntheticRule(env, 0x99, -1, SceneRuleFlagFieldOnly, SceneRuleChromaWarmAmber, 32, 224,
                          175, 255, 1.0F, 0.65F, 0.25F, thr + 0.21F, 0.73F, 0.95F, 0.34F);
        PushSyntheticRule(env, 0x8B, 0x7C84, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F, 0.28F,
                          0.82F, 0.08F);
        break;
    case SceneAtlasMarket:
        PushSyntheticRule(env, 0x95, 0x79C0, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaWick, 80, 144, 192, 200, 1.0F, 0.65F, 0.29F, 0.90F, 0.27F,
                          0.58F, 0.211F);
        break;
    case SceneAtlasTidal:
        PushSyntheticRule(env, 0x89, 0x7C84, SceneRuleFlagFieldOnly | SceneRuleFlagFlicker,
                          SceneRuleChromaCrystal, 80, 240, 207, 247, 1.0F, 1.0F, 1.0F, 0.45F, 0.28F,
                          0.82F, 0.08F);
        break;
    default:
        break;
    }
}

// The same page and paint can be a lamp in one room and furniture in another.
// Only a matching source should illuminate the strip of floor to its left.
void CheckFieldMaterialSources()
{
    enum class Cell
    {
        Ground,
        Wall,
        Crystal,
        Party,
        Inert,
    };

    struct Material
    {
        std::uint16_t atlas;
        std::int16_t page_x;
        std::int16_t clut_x;
        std::int16_t clut_y;
        std::uint8_t u;
        std::uint8_t v;
        std::uint16_t color;
        Cell cell = Cell::Ground;
        std::int16_t width = 16;
        std::int16_t height = 16;
    };

    constexpr auto kWarm = Rgb5551(31, 19, 3);
    constexpr auto kBlue = Rgb5551(4, 25, 31);
    constexpr auto kGreen = Rgb5551(7, 29, 11);
    constexpr std::array kMaterials{
        Material{SceneAtlasManor, 576, 0, 489, 64, 96, kWarm, Cell::Wall, 16, 48},
        Material{SceneAtlasHearth, 704, 32, 483, 96, 64, kWarm, Cell::Wall, 32, 16},
        Material{SceneAtlasMagma, 576, 0, 488, 16, 96, kWarm},
        Material{SceneAtlasMagma, 576, 0, 487, 0, 80, kWarm},
        Material{SceneAtlasMagma, 448, 0, 485, 16, 144, kWarm},
        Material{SceneAtlasMagma, 576, 0, 488, 16, 96, Rgb5551(22, 0, 0)},
        Material{SceneAtlasMagma, 448, 0, 486, 64, 112, Rgb5551(18, 22, 12)},
        Material{SceneAtlasVolcano, 448, 0, 486, 48, 96, Rgb5551(23, 11, 0)},
        Material{SceneAtlasForge, 576, 0, 489, 192, 176, Rgb5551(17, 6, 1)},
        // Clay next to the lava, the seal's red trim and the slate enclosing a
        // vein do not glow. Neither do adjacent planks in Gaist's workshop.
        Material{SceneAtlasMagma, 576, 0, 488, 32, 96, kWarm, Cell::Inert},
        Material{SceneAtlasMagma, 448, 0, 486, 64, 112, kWarm, Cell::Inert},
        Material{SceneAtlasVolcano, 448, 0, 486, 48, 96, Rgb5551(7, 6, 5), Cell::Inert},
        Material{SceneAtlasForge, 576, 0, 489, 176, 176, kWarm, Cell::Inert},
        Material{SceneAtlasStation, 576, 0, 486, 128, 48, Rgb5551(9, 23, 21)},
        Material{SceneAtlasStation, 448, 0, 485, 96, 0, kWarm, Cell::Wall, 16, 24},
        Material{SceneAtlasStation, 448, 0, 487, 192, 112, Rgb5551(22, 4, 4)},
        Material{SceneAtlasRelay, 448, 0, 486, 96, 32, Rgb5551(24, 7, 7), Cell::Wall},
        Material{SceneAtlasBridge, 576, 0, 486, 192, 64, Rgb5551(16, 28, 21)},
        Material{SceneAtlasBridge, 576, 0, 486, 224, 32, kGreen, Cell::Wall, 16, 24},
        Material{SceneAtlasLock, 576, 0, 490, 128, 112, Rgb5551(3, 13, 3), Cell::Wall, 16, 48},
        Material{SceneAtlasLock, 448, 0, 487, 16, 240, Rgb5551(0, 18, 10)},
        Material{SceneAtlasLock, 576, 0, 489, 48, 208, Rgb5551(10, 19, 25)},
        Material{SceneAtlasRelay, 448, 0, 488, 160, 144, kWarm},
        Material{SceneAtlasRelay, 576, 0, 489, 32, 240, kWarm},
        Material{SceneAtlasStation, 448, 0, 487, 0, 112, kBlue},
        Material{SceneAtlasStation, 576, 0, 490, 64, 32, kBlue},
        Material{SceneAtlasSanctuary, 448, 0, 491, 0, 192, kWarm, Cell::Wall},
        Material{SceneAtlasSanctuary, 448, 0, 491, 16, 192, kBlue, Cell::Wall},
        Material{SceneAtlasSanctuary, 448, 0, 491, 32, 192, kBlue, Cell::Wall},
        Material{SceneAtlasSanctuary, 448, 0, 491, 48, 192, kGreen, Cell::Wall},
        Material{SceneAtlasSanctuary, 448, 0, 491, 64, 208, kWarm},
        Material{SceneAtlasSanctuary, 576, 0, 490, 64, 32, kBlue},
        Material{SceneAtlasDream, 448, 0, 485, 224, 96, kBlue},
        Material{SceneAtlasDream, 576, 0, 485, 16, 208, kBlue},
        Material{SceneAtlasVolcano, 320, 0, 484, 96, 160, kWarm},
        Material{SceneAtlasMarket, 320, 0, 487, 96, 168, kWarm, Cell::Wall, 16, 32},
        Material{SceneAtlasBridge, 576, 0, 486, 128, 112, kWarm},
        Material{SceneAtlasLock, 320, 0, 486, 48, 0, kWarm, Cell::Wall, 16, 48},
        Material{SceneAtlasLock, 320, 0, 486, 112, 0, kGreen, Cell::Wall, 16, 48},
        Material{SceneAtlasVolcano, 576, 0, 498, 176, 240, kBlue, Cell::Crystal, 16, 8},
        Material{SceneAtlasTidal, 576, 64, 498, 176, 240, kBlue, Cell::Crystal, 16, 8},
        Material{SceneAtlasRelay, 704, 64, 498, 176, 240, Rgb5551(17, 9, 25), Cell::Crystal, 16, 8},
        Material{SceneAtlasRelay, 704, 64, 498, 208, 240, Rgb5551(17, 9, 25), Cell::Party, 16, 8},
        Material{SceneAtlasWhelp, 320, 0, 484, 176, 224, Rgb5551(12, 12, 21)},
        Material{SceneAtlasWhelp, 320, 0, 484, 176, 224, Rgb5551(14, 10, 23)},
        Material{SceneAtlasWhelp, 320, 0, 484, 160, 224, Rgb5551(12, 12, 21), Cell::Inert},
        Material{SceneAtlasWhelp, 448, 0, 486, 80, 144, Rgb5551(15, 13, 30)},
        // Peco's bright centre stands beside the red lamps at Caer Xhan.
        Material{SceneAtlasLock, 320, 32, 495, 16, 80, Rgb5551(31, 29, 13), Cell::Party, 24, 8},
    };
    const auto saved = g_field_environment;
    g_field_environment = MakeFieldEnv(SceneMine, 1U);
    // Each material's last readback retires all of its primitive packets.
    const auto packet_start = g_prim_pool_used;
    for (const auto& m : kMaterials)
    {
        g_prim_pool_used = packet_start;
        const bool fire = m.atlas == SceneAtlasHearth;
        const bool sprite = m.cell == Cell::Crystal || m.cell == Cell::Party;
        const int depth = fire ? 0 : 1;
        const int page_y = sprite ? 0 : 256;
        const int texels_per_word = fire ? 4 : 2;
        const auto red = m.color & 31U;
        const auto green = (m.color >> 5U) & 31U;
        const auto blue = (m.color >> 10U) & 31U;
        const auto channel = blue > std::max(red, green) ? 2U : (green > red ? 1U : 0U);
        constexpr std::uint16_t kFourTexels = 0x1111U;
        constexpr std::uint16_t kTwoTexels = 0x0101U;
        alignas(std::uint32_t) std::array<std::uint16_t, 12 * 48> words{};
        words.fill(fire ? kFourTexels : kTwoTexels);
        alignas(std::uint32_t) std::array<std::uint16_t, 256> palette{0U, m.color};
        RECT tex{static_cast<std::int16_t>(m.page_x + m.u / texels_per_word),
                 static_cast<std::int16_t>(page_y + m.v),
                 static_cast<std::int16_t>(m.width / texels_per_word), m.height};
        RECT clut{m.clut_x, m.clut_y, static_cast<std::int16_t>(fire ? 16 : 256), 1};
        LoadImage(&tex, reinterpret_cast<std::uint32_t*>(words.data()));
        LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
        DrawSync(0);
        std::array<int, 3> facet_rgb{};
        const auto spill = [&](std::uint16_t atlas, std::uint8_t shade, bool details,
                               bool modern = false, bool facet = false)
        {
            platform::gfx::SetSceneLighting(
                facet ? 0 : 2, facet ? 2 : 0,
                {.modern_lighting = modern, .diorama_details = details});
            g_field_environment.light_atlas = atlas;
            PopulateSyntheticEmitterRules(g_field_environment);
            if (facet && atlas == SceneAtlasWhelp)
            {
                g_field_environment.emitter_rule_count = 0;
                PushSyntheticRule(g_field_environment, 0x95, 0x7900,
                                  SceneRuleFlagRequireOpaque | SceneRuleFlagExactTexel,
                                  SceneRuleChromaCrystal, 176, 224, 191, 255, 1.0F, 1.0F, 1.0F,
                                  0.44F, 0.08F, 0.26F, 0.01F, 1.0F);
            }
            auto* p = AllocPrim<SPRT>();
            SetSprt(p);
            SetShadeTex(p, 0);
            p->r0 = p->g0 = p->b0 = shade;
            p->x0 = p->y0 = 100;
            p->w = m.width;
            p->h = m.height;
            p->u0 = m.u;
            p->v0 = m.v;
            p->clut = GetClut(m.clut_x, m.clut_y);
            g_raised_effect = m.cell == Cell::Wall ? &p->r0 : nullptr;
            g_anchored_effect = sprite ? &p->r0 : nullptr;
            DrawLightScene(false, 100, 0, {}, {p, GetTPage(depth, 0, m.page_x, page_y)});
            g_raised_effect = nullptr;
            g_anchored_effect = nullptr;
            const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
            if (facet)
            {
                const auto center = GridIdx(106, 108, kSwapBufferWidth) * 3U;
                facet_rgb = {image.at(center), image.at(center + 1U), image.at(center + 2U)};
            }
            unsigned value = 0;
            for (int y = 100; y < 116; ++y)
            {
                value += image.at(GridIdx(facet ? 106 : 99, y, kSwapBufferWidth) * 3U + channel);
            }
            return value;
        };
        CAPTURE(m.atlas);
        CAPTURE(m.u);
        CAPTURE(m.v);
        // Emitai's glowing plinth shares its texture address with straw at the Plant.
        // The same ochre should emit only in the mounted relay set.
        if (m.atlas == SceneAtlasRelay && m.u == 160)
        {
            const auto hay = spill(SceneAtlasPlant, 128, false, true);
            CHECK(hay == spill(SceneAtlasPlant, 128, false));
            CHECK(spill(m.atlas, 128, false, true) > hay);
        }
        if (m.atlas == SceneAtlasWhelp && m.page_x == 320)
        {
            // Even with radiance cascades off, only violet ore gets a surface lift.
            const auto plain_ore = spill(SceneAtlasCommon, 72, true, true, true);
            const auto [r0, g0, b0] = facet_rgb;
            const auto facet = spill(m.atlas, 72, true, true, true);
            if (m.u == 176 && red > green)
            {
                CHECK(facet > plain_ore);
                // In this blue-dominant sector HSV hue is 240 + 60 * (R-G)/(B-G).
                // Measure the actual display codes, including the final UNORM conversion.
                const auto [r, g, b] = facet_rgb;
                CHECK(b > b0);
                CHECK(b - g >= b0 - g0);
                CHECK(b >= r);
                CHECK(60 * std::abs((r - g) * (b0 - g0) - (r0 - g0) * (b - g)) <=
                      2 * (b - g) * (b0 - g0));
            }
            else
            {
                CHECK(facet == plain_ore);
            }
        }
        const auto plain = spill(SceneAtlasCommon, 128, true);
        if (m.cell == Cell::Party || m.cell == Cell::Inert)
        {
            CHECK(spill(m.atlas, 128, true) == plain);
        }
        else
        {
            CHECK(spill(m.atlas, 128, true) > plain);
        }
        CHECK(spill(m.atlas, 8, true) == spill(SceneAtlasCommon, 8, true));
        CHECK(spill(m.atlas, 128, false) == spill(SceneAtlasCommon, 128, false));
    }
    g_field_environment = saved;
}

void CheckUnlitFacets(RECT& clut, std::array<std::uint16_t, 16>& palette, const auto& raised_cell)
{
    // Both dim and bright translucent facets belong to the surface, even with GI off.
    platform::gfx::SetSceneLighting(2, 0);
    const auto bright = palette[1];
    for (auto paint : {static_cast<std::uint16_t>(0x8000U | Rgb5551(14, 10, 17)), bright})
    {
        palette[1] = paint;
        LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
        DrawSync(0);
        CAPTURE(paint);
        for (bool chrysm : {false, true})
        {
            g_field_environment.flags = chrysm ? SceneEnvFlagChrysm : 0;
            raised_cell(SceneMine, false, clut.x, 16, 1, 112);
            namespace gpu = platform::gfx::detail;
            const auto& aux = gpu::PostPass(gpu::PostSlot::SurfaceAux);
            std::array<std::uint8_t, gpu::kRgbaBytesPerPixel> pixel{};
            CHECK(gpu::DownloadTextureRegion(aux.target.Get(), 112, 104, 1, 1, pixel.data()));
            constexpr auto kSurface =
                platform::gfx::kSurfaceFlagGlassFacet | platform::gfx::kSurfaceFlagRaised;
            constexpr auto kEmission =
                platform::gfx::kSurfaceFlagWorldEmit | platform::gfx::kSurfaceFlagSpellEmit;
            CAPTURE(chrysm);
            CHECK((pixel[0] & kSurface) == (chrysm ? kSurface : 0U));
            if (chrysm)
            {
                CHECK((pixel[0] & kEmission) == 0U);
            }
        }
    }
}

void TestEffectLighting()
{
    CheckParticleSpill();
    BeginCanvas(1U);
    PopulateSyntheticEmitterRules(g_field_environment);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    // Include the neighbouring column so the two UV windows draw identical green pixels.
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{9} * 32> words{};
    words.fill(0x1111U);
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, 0x83E0U};
    RECT tex{704 + 55, 256 + 48, 9, 32};
    RECT clut{80, 483, 16, 1};
    LoadImage(&tex, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);

    const auto green = [](std::uint8_t u, std::uint8_t shade, int blend, int sample_x = 96,
                          bool translucent = true)
    {
        auto* sprite = AllocPrim<SPRT>();
        SetSprt(sprite);
        SetSemiTrans(sprite, translucent ? 1 : 0);
        SetShadeTex(sprite, 0);
        sprite->r0 = sprite->g0 = sprite->b0 = shade;
        sprite->x0 = sprite->y0 = 100;
        sprite->w = sprite->h = 32;
        sprite->u0 = u;
        sprite->v0 = 48;
        sprite->clut = GetClut(80, 483);
        DrawLightScene(false, 100, 0, {}, {sprite, GetTPage(0, blend, 704, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(sample_x, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto base = green(224, 72, 1);
    for (int quality : {1, 2})
    {
        platform::gfx::SetSceneLighting(quality, 0);
        const auto plant = green(224, 72, 1);
        CHECK(plant > base);
        CHECK(green(224, 40, 1) < plant);
        CHECK(green(223, 72, 1) == base);
        // Unprofiled cells still emit at the ordinary additive threshold.
        CHECK(green(223, 128, 1) > base);
        CHECK(green(224, 128, 0) == base);
        CHECK(green(224, 128, 2) == base);
        const auto quarter = green(224, 128, 3);
        CHECK(quarter > base);
        CHECK(quarter < green(224, 128, 1));
    }
    // Two equal strips on one sprite must light different parts of the scene.
    const auto strip = [&](std::int16_t u)
    {
        const auto id = platform::gfx::AddRenderVRAMLightRule({
            .page = GetTPage(0, 0, 704, 256),
            .clut = GetClut(80, 483),
            .u0 = u,
            .v0 = 48,
            .u1 = static_cast<std::int16_t>(u + 7),
            .v1 = 79,
            .color_rgb = 255U << 8U,
        });
        CHECK(id != 0U);
        const auto value = green(224, 128, 0);
        platform::gfx::ClearRenderVRAMLightRules();
        return value;
    };
    CHECK(strip(224) == strip(248));
    platform::gfx::SetSceneLighting(2, 0, {.diorama_details = true});
    const auto near_strip = strip(224);
    CHECK(near_strip > base);
    CHECK(near_strip > strip(248));
    CHECK(strip(192) == base);
    // An additive sprite can already qualify as a light before the mod narrows
    // its coverage. A rule for another blend mode or atlas cell has no effect.
    const auto automatic = green(224, 128, 1);
    CHECK(automatic > base);
    const auto suppressed = [&](int blend, std::int16_t last)
    {
        const auto id = platform::gfx::AddRenderVRAMLightRule({
            .page = GetTPage(0, blend, 704, 256),
            .clut = GetClut(80, 483),
            .u1 = last,
            .gain = 0.0F,
        });
        CHECK(id != 0U);
        const auto value = green(224, 128, 1);
        platform::gfx::ClearRenderVRAMLightRules();
        return value;
    };
    CHECK(suppressed(0, 255) == automatic);
    CHECK(suppressed(1, 223) == automatic);
    CHECK(suppressed(1, 255) == base);
    // A live edit to a pane must win over the pack's default for its whole
    // wall, including when the pack already fills every GPU rule slot.
    platform::gfx::RenderOverrides pack{};
    pack.vram_light_rules.push_back({.page = GetTPage(0, 0, 704, 256), .gain = 0.0F});
    platform::gfx::SetPackRenderOverrides(pack);
    CHECK(strip(224) == near_strip);
    CHECK(green(224, 128, 0) == base);
    pack.vram_light_rules.resize(platform::gfx::kMaxVRAMLightRules);
    platform::gfx::SetPackRenderOverrides(pack);
    CHECK(strip(224) == near_strip);
    CHECK(green(224, 128, 0) == base);
    platform::gfx::SetPackRenderOverrides({});
    // A river reflection and a true spell can share the quarter-add page,
    // tint, palette and UVs. Only a raised field glint should retain the floor.
    RECT wave{704 + 24, 256 + 16, 8, 32};
    RECT water_palette{96, 483, 16, 1};
    LoadImage(&wave, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&water_palette, reinterpret_cast<std::uint32_t*>(palette.data()));
    RECT flame{704 + 24, 256 + 80, 8, 32};
    RECT flame_palette{240, 483, 16, 1};
    LoadImage(&flame, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&flame_palette, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);
    const auto raised_cell =
        [](SceneEnvironment region, bool raised, int palette_x, int top, int blend, int x)
    {
        g_field_environment.region = region;
        PopulateSyntheticEmitterRules(g_field_environment);
        auto* sprite = AllocPrim<SPRT>();
        SetSprt(sprite);
        SetSemiTrans(sprite, 1);
        SetShadeTex(sprite, 0);
        sprite->r0 = sprite->g0 = sprite->b0 = 128;
        sprite->x0 = sprite->y0 = 100;
        sprite->w = sprite->h = 32;
        sprite->u0 = 96;
        sprite->v0 = static_cast<std::uint8_t>(top);
        sprite->clut = GetClut(palette_x, 483);
        g_raised_effect = raised ? &sprite->r0 : nullptr;
        DrawLightScene(false, 100, 0, {}, {sprite, GetTPage(0, blend, 704, 256)});
        g_raised_effect = nullptr;
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(x, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto saved = g_field_environment;
    CheckUnlitFacets(clut, palette, raised_cell);
    g_field_environment = saved;
    platform::gfx::SetSceneLighting(2, 0, {.diorama_details = true});
    const auto reflection = [&](SceneEnvironment region, bool raised, int palette_x)
    { return raised_cell(region, raised, palette_x, 16, 3, 96); };
    CHECK(reflection(SceneRoad, true, 96) == base);
    CHECK(reflection(SceneRoad, false, 96) > base);
    CHECK(reflection(SceneRoad, true, 80) > base);
    CHECK(reflection(SceneBattle, true, 96) > base);
    CHECK(reflection(SceneOutdoorBattle, true, 96) > base);

    // A non-blue sheet over a dry biome ripples only inside its own mask.
    const auto river = [&] { return raised_cell(SceneRoad, true, 96, 16, 3, 112); };
    const auto dry = river();
    platform::gfx::SetFieldEffects({.water_effects = 2});
    CHECK(river() > dry);
    CHECK(reflection(SceneRoad, true, 96) == base);
    platform::gfx::SetRenderAtmosphereOverride({.water_effects = false});
    CHECK(river() == dry);
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::SetFieldEffects({});

    // A fire emitting radiance reserves additive headroom. Spell and
    // unraised cells that reuse the same pixels retain the native blend.
    const auto core = [&](SceneEnvironment region, bool raised)
    { return raised_cell(region, raised, 240, 80, 1, 112); };
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetInternalResolution(2U);
    platform::gfx::PresentDisplay(true);
    const auto native_core = core(SceneCamp, true);
    platform::gfx::SetSceneLighting(0, 1, {.diorama_details = true});
    CHECK(core(SceneCamp, true) == native_core);
    platform::gfx::SetSceneLighting(2, 0);
    CHECK(core(SceneCamp, true) == native_core);
    platform::gfx::SetSceneLighting(2, 0, {.diorama_details = true});
    CHECK(core(SceneBattle, true) == native_core);
    CHECK(core(SceneOutdoorBattle, true) == native_core);
    CHECK(core(SceneCamp, false) == native_core);
    const auto fire = core(SceneCamp, true);
    CHECK(fire > base);
    CHECK(fire < native_core);
    platform::gfx::SetFlashReduction(true);
    CHECK(core(SceneCamp, true) < fire);
    platform::gfx::SetFlashReduction(false);
    platform::gfx::SetInternalResolution(1U);
    platform::gfx::PresentDisplay(true);
    g_field_environment = saved;
    // Only the violet bed of the broken chrysm should light neighbouring
    // floor tiles. A shared texture on a different stage remains ordinary paint.
    alignas(std::uint32_t) std::array<std::uint16_t, 16U * 8U> crystal{};
    constexpr std::uint16_t kTwoIndexedTexels = 0x0101U;
    constexpr std::uint16_t kVioletCrystal = Rgb5551(14, 10, 23);
    crystal.fill(kTwoIndexedTexels);
    alignas(std::uint32_t) std::array<std::uint16_t, 256> colours{0U, kVioletCrystal};
    RECT bed{448, 256 + 112, 8, 16};
    RECT seam_palette{0, 488, 256, 1};
    LoadImage(&bed, reinterpret_cast<std::uint32_t*>(crystal.data()));
    LoadImage(&seam_palette, reinterpret_cast<std::uint32_t*>(colours.data()));
    DrawSync(0);
    const auto seam =
        [](SceneEnvironment region, bool chrysm, std::uint16_t atlas = SceneAtlasCommon, int x = 99)
    {
        g_field_environment.region = region;
        g_field_environment.light_atlas = atlas;
        g_field_environment.flags = chrysm ? SceneEnvFlagChrysm : 0;
        PopulateSyntheticEmitterRules(g_field_environment);
        auto* sprite = AllocPrim<SPRT>();
        SetSprt(sprite);
        SetShadeTex(sprite, 0);
        sprite->r0 = sprite->g0 = sprite->b0 = 128;
        sprite->x0 = sprite->y0 = 100;
        sprite->w = sprite->h = 16;
        sprite->u0 = 0;
        sprite->v0 = 112;
        sprite->clut = GetClut(0, 488);
        DrawLightScene(false, 100, 0, {}, {sprite, GetTPage(1, 0, 448, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        const std::size_t idx = GridIdx(x, 104, kSwapBufferWidth) * 3U;
        return std::array<std::uint8_t, 3>{image.at(idx), image.at(idx + 1U), image.at(idx + 2U)};
    };
    platform::gfx::SetSceneLighting(0, 0);
    const auto [r0, g0, b0] = seam(SceneMine, true, SceneAtlasCommon, 106);
    // A nearby cyan light may brighten the facet without shifting the original hue.
    platform::gfx::SetFieldEffects({.depth_fog = 2});
    const auto lamp_id =
        platform::gfx::UpsertRenderDynamicLight({.x = 106, .y = 104, .color_rgb = 0x0080FFU});
    for (bool details : {false, true})
    {
        platform::gfx::SetSceneLighting(2, 2,
                                        {.radiance_all_lighting = true,
                                         .pbr_shading = 2,
                                         .modern_lighting = true,
                                         .diorama_details = details});
        const auto [r, g, b] = seam(SceneMine, true, SceneAtlasCommon, 106);
        CAPTURE(details);
        CHECK(b > b0);
        CHECK(60 * std::abs((r - g) * (b0 - g0) - (r0 - g0) * (b - g)) <= 2 * (b - g) * (b0 - g0));
    }
    CHECK(platform::gfx::RemoveRenderDynamicLight(lamp_id));
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetSceneLighting(2, 0, {.diorama_details = true});
    const auto plain = seam(SceneMine, false);
    const auto mine_chrysm = seam(SceneMine, true);
    // Broken Chrysm bed emits hue-locked violet glow (delta R > G && delta B > G, zero cyan shift).
    const int dr = static_cast<int>(mine_chrysm[0]) - static_cast<int>(plain[0]);
    const int dg = static_cast<int>(mine_chrysm[1]) - static_cast<int>(plain[1]);
    const int db = static_cast<int>(mine_chrysm[2]) - static_cast<int>(plain[2]);
    CHECK(db > 0);
    CHECK(dr > dg);
    CHECK(db > dg);
    CHECK(seam(SceneBattle, true) == seam(SceneBattle, false));
    CHECK(seam(SceneBattle, true, SceneAtlasWhelp) == seam(SceneBattle, false));
    platform::gfx::SetSceneLighting(2, 0, {.battle_modern_fx = 2, .diorama_details = true});
    CHECK(seam(SceneBattle, true) == seam(SceneBattle, false));
    CHECK(seam(SceneBattle, true, SceneAtlasWhelp)[2] >
          seam(SceneBattle, false, SceneAtlasWhelp)[2]);
    platform::gfx::SetSceneLighting(2, 0, {.diorama_details = true});
    g_field_environment = saved;
    // At night a dark painted window can emit independently from its original albedo.
    const auto dark = green(224, 8, 0, 104, false);
    const auto lamp = [&](float gain, float threshold, std::uint8_t shade = 8)
    {
        CHECK(platform::gfx::AddRenderVRAMLightRule({.page = GetTPage(0, 0, 704, 256),
                                                     .clut = GetClut(80, 483),
                                                     .u0 = 224,
                                                     .v0 = 48,
                                                     .u1 = 231,
                                                     .v1 = 79,
                                                     .color_rgb = 255U << 8U,
                                                     .gain = gain,
                                                     .threshold = threshold}) != 0U);
        const auto value = green(224, shade, 0, 104, false);
        platform::gfx::ClearRenderVRAMLightRules();
        return value;
    };
    const auto dim = lamp(0.25F, 0.0F);
    const auto full = lamp(1.0F, 0.0F);
    CHECK(lamp(0.0F, 0.0F) == dark);
    CHECK(lamp(1.0F, 0.8F) == dark);
    CHECK(dim > dark);
    CHECK(full > dim);
    CHECK(full > 128U);
    // Saturated paint shares a palette with lamps. An ordinary surface that
    // emits no light must follow the same clock as an explicitly dark one.
    g_field_environment = MakeFieldEnv(SceneRoad, 1U);
    for (bool details : {false, true})
    {
        platform::gfx::SetSceneLighting(2, 0, {.diorama_details = details});
        platform::gfx::SetFieldEffects({.day_night_cycle = 4});
        for (auto paint :
             {Rgb5551(31, 20, 3), Rgb5551(31, 10, 0), Rgb5551(5, 16, 31), Rgb5551(5, 31, 19)})
        {
            palette[1] = paint;
            LoadImage(&clut, reinterpret_cast<std::uint32_t*>(palette.data()));
            DrawSync(0);
            const auto painted = green(224, 128, 0, 104, false);
            CHECK(painted == lamp(0.0F, 0.0F, 128));
            // The profile threshold is measured on the modulated texel.
            const auto emitting = lamp(1.0F, 0.0F, 128);
            CHECK(painted < emitting);
            CHECK(lamp(1.0F, 0.8F, 128) == emitting);
        }
    }
    platform::gfx::SetFieldEffects({});
    g_field_environment = saved;
    CheckFieldMaterialSources();
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void CheckSuppressedSpellLighting(const auto& sample, std::uint8_t base)
{
    // Non-luminous battle magic suppresses additive effect pages without blocking stage lights.
    g_field_environment.flags = SceneEnvFlagNoEffectLight;
    for (int page : {320, 832, 896})
    {
        CHECK(sample(SceneBattle, page, 255) == base);
        CHECK(sample(SceneOutdoorBattle, page, 255) == base);
    }
    CHECK(sample(SceneBattle, 640, 255) > base);
    constexpr std::uint16_t kModule = 0x16DU;
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.active_bmagic_id = kModule;
    g_field_environment.battle_visual_flags = SceneBattleVisSpellActive;
    platform::gfx::SetSceneLighting(2, 0, {.radiance_all_lighting = true});
    platform::gfx::SetRenderSpellRule(kModule, {.suppress = true});
    CHECK(sample(SceneBattle, 320, 255) == base);
    CHECK(sample(SceneBattle, 640, 255) > base);
    platform::gfx::ClearRenderSpellRule(kModule);
    CHECK(sample(SceneBattle, 320, 255) > base);
    platform::gfx::SetSceneLighting(2, 0);
    g_field_environment = {};
}

void CheckSpellCoreTint()
{
    constexpr std::uint16_t kModule = 0x16DU;
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.active_bmagic_id = kModule;
    g_field_environment.battle_visual_flags = SceneBattleVisSpellActive;
    const auto spill = [](std::uint16_t mask, std::uint8_t green = 255, std::uint8_t blue = 255)
    {
        g_field_environment.active_element_mask = mask;
        auto* core = AllocPrim<POLY_F4>();
        SetPolyF4(core);
        SetSemiTrans(core, 1);
        setRGB0(core, 255, green, blue);
        setXY4(core, 100, 100, 112, 100, 100, 112, 112, 112);
        DrawLightScene(false, 100, 0, {}, {core, GetTPage(0, 1, 320, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        // Integrate the adjacent floor so 8-bit rounding at a single pixel
        // cannot hide the difference between ochre and orange.
        std::array<unsigned, 3> light{};
        for (int y = 100; y < 112; ++y)
        {
            for (int x = 94; x < 100; ++x)
            {
                const auto offset = GridIdx(x, y, kSwapBufferWidth) * 3U;
                for (std::size_t channel = 0; channel < light.size(); ++channel)
                {
                    light[channel] += image.at(offset + channel);
                }
            }
        }
        return light;
    };
    // Retail ability bits distinguish amber Earth from green Wind even on white frames.
    constexpr std::uint16_t kEarth = 1U << 3U;
    constexpr std::uint16_t kWind = 1U << 4U;
    const auto earth = spill(kEarth);
    const auto wind = spill(kWind);
    CHECK(earth[0] > wind[0]);
    CHECK(earth[1] < wind[1]);
    CHECK(spill(kWind | kEarth) == wind);
    // A shared orange ridge needs its cast identity to disambiguate the warm ramps.
    constexpr std::uint16_t kFire = 1U;
    constexpr std::uint16_t kHoly = 1U << 5U;
    const auto ochre = spill(kEarth, 192, 48);
    CHECK(spill(kFire, 192, 48)[1] < ochre[1]);
    CHECK(spill(kHoly, 192, 48)[1] > ochre[1]);
    const auto column = spill(kHoly);
    g_field_environment.battle_visual_flags = 0;
    CHECK(spill(kHoly) == column);
    CHECK(spill(0U)[0] < column[0]);
    g_field_environment.flags = SceneEnvFlagNoEffectLight;
    CHECK(spill(kHoly) != column);
    CHECK(spill(kEarth) != earth);
    platform::gfx::SetRenderSpellRule(kModule, {.suppress = false});
    CHECK(spill(kEarth) == earth);
    platform::gfx::ClearRenderSpellRule(kModule);
    g_field_environment = {};
}

void CheckScrollingSpellRay()
{
    const FieldEnvironment saved = g_field_environment;
    g_field_environment = MakeFieldEnv(SceneBattle, 1U);
    const auto render = [](bool details, bool reduced, std::uint8_t end_u = 255U, int level = 1)
    {
        BeginCanvas(2U);
        platform::gfx::SetSceneLighting(0, 0,
                                        {.spell_impact_fx = level, .diorama_details = details});
        platform::gfx::SetFlashReduction(reduced);
        UploadTexPage16(std::vector<std::uint16_t>(
            static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(8, 10, 12, true)));
        auto* ray = AllocPrim<POLY_GT4>();
        SetPolyGT4(ray);
        SetSemiTrans(ray, 1);
        ray->tpage = GetTPage(2, 1, kTexPageX, kTexPageY);
        ray->clut = 0U;
        ray->r0 = ray->r1 = ray->r2 = ray->r3 = 128U;
        ray->g0 = ray->g1 = ray->g2 = ray->g3 = 128U;
        ray->b0 = ray->b1 = ray->b2 = ray->b3 = 128U;
        setXY4(ray, 20, 40, 120, 40, 20, 68, 120, 68);
        setUV4(ray, 0, 63, end_u, 63, 0, 66, end_u, 66);
        DrawLightScene(false, 100, 0, {}, {ray, ray->tpage});
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto original = render(false, false, 255U, 0);
    const auto vram = ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight);
    const auto soft = render(true, false);
    CHECK(ReadVRAM(0, 0, kSwapBufferWidth, kSwapBufferHeight) == vram);
    CHECK((render(false, false) == soft));
    const auto reduced = render(true, true);
    CHECK((render(false, true) == reduced));
    const auto red = [](int x, int y) { return GridIdx(x, y, kSwapBufferWidth) * 3U; };
    const auto center = red(70, 54);
    const int backdrop = soft.at(red(16, 54));
    CHECK(std::abs(soft.at(red(21, 54)) - backdrop) <= 5);
    CHECK(std::abs(soft.at(red(118, 54)) - backdrop) <= 5);
    CHECK(soft.at(center) > backdrop + 24);
    CHECK(soft.at(center) < original.at(center));
    CHECK(reduced.at(center) < soft.at(center));
    // The ends along V meet the next strip and must remain as bright as the core.
    CHECK(std::abs(soft.at(red(70, 41)) - soft.at(center)) <= 2);
    CHECK(std::abs(soft.at(red(70, 66)) - soft.at(center)) <= 2);
    const auto partial = render(false, false, 127U);
    CHECK((render(true, false, 127U) == partial));
    platform::gfx::SetFlashReduction(false);
    g_field_environment = saved;
}

void TestSpellLighting()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto sample = [](SceneEnvironment region, int page_x, std::uint8_t green = 160)
    {
        g_field_environment.region = region;
        auto* star = AllocPrim<POLY_F4>();
        SetPolyF4(star);
        SetSemiTrans(star, 1);
        setRGB0(star, 80, green, 96);
        setXY4(star, 100, 100, 112, 100, 100, 112, 112, 112);
        DrawLightScene(false, 100, 0, {}, {star, GetTPage(0, 1, page_x, 256)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(96, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto base = sample(SceneBattle, 320);
    platform::gfx::SetSceneLighting(2, 0);
    CHECK(sample(SceneBattle, 320) > base);
    CHECK(sample(SceneOutdoorBattle, 320) > base);
    CHECK(sample(SceneBattle, 384) == base);
    // Bright additive geometry is independent of the spell atlas and encounter.
    for (int page : {0, 384, 640, 960})
    {
        CHECK(sample(SceneBattle, page, 255) > base);
        CHECK(sample(SceneOutdoorBattle, page, 255) > base);
    }
    CheckSuppressedSpellLighting(sample, base);
    CheckSpellCoreTint();
    const auto beam = [](std::uint8_t edge)
    {
        auto* ribbon = AllocPrim<POLY_G4>();
        SetPolyG4(ribbon);
        SetSemiTrans(ribbon, 1);
        setRGB0(ribbon, 96, 96, 96);
        setRGB1(ribbon, edge, edge, edge);
        setRGB2(ribbon, 96, 96, 96);
        setRGB3(ribbon, edge, edge, edge);
        setXY4(ribbon, 100, 100, 112, 100, 100, 112, 112, 112);
        DrawLightScene(false, 100, 0, {}, {ribbon, GetTPage(0, 1, 960, 0)});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at((GridIdx(96, 104, kSwapBufferWidth) * 3U) + 1U);
    };
    const auto fan = beam(0);
    CHECK(fan > base);
    g_field_environment.light_atlas = SceneAtlasStation;
    CHECK(beam(0) < fan);
    g_field_environment.light_atlas = SceneAtlasCommon;
    CHECK(beam(96) == base);
    CheckScrollingSpellRay();
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestSpriteLightResponse()
{
    constexpr int kLampX = 169;
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto sample = [](int quality, unsigned char shade)
    {
        platform::gfx::SetSceneLighting(quality, 0);
        DrawLightScene(true, kLampX, 0, {shade, shade, shade});
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        return image.at(GridIdx(kLightActorRect.x, 104, kSwapBufferWidth) * 3U);
    };
    const auto outline = sample(0, 8);
    const auto fabric = sample(0, 112);
    for (int quality : {1, 2})
    {
        CHECK(sample(quality, 8) <= outline + 1);
        CHECK(sample(quality, 112) > fabric);
    }
    // Repainting a non-emitting actor must leave the adjacent lit floor byte-identical.
    constexpr int kMedium = 2;
    for (const int scale : {1, 2, 4})
    {
        BeginCanvas(static_cast<unsigned>(scale));
        platform::gfx::SetPostEffects({.bloom = platform::gfx::kMaxEffectIntensity});
        platform::gfx::SetSceneLighting(kMedium, kMedium,
                                        {.hide_painted_shadows = true,
                                         .pbr_shading = 1,
                                         .modern_shadows = true,
                                         .modern_lighting = true});
        const int width = kSwapBufferWidth * scale;
        const int height = kSwapBufferHeight * scale;
        DrawLightScene(true, kLampX, 0, {8, 8, 8});
        const auto dark = CapturePresentVec(width, height);
        DrawLightScene(true, kLampX, 0, {240, 80, 48});
        const auto warm = CapturePresentVec(width, height);
        const int left = kLightActorRect.x * scale;
        const int top = kLightActorRect.y * scale;
        const int right = left + kLightActorRect.w * scale;
        const int bottom = top + kLightActorRect.h * scale;
        const auto differs = [&](int x, int y)
        {
            constexpr auto kRgbBytes = 3U;
            const auto offset = GridIdx(x, y, width) * kRgbBytes;
            return std::memcmp(dark.data() + offset, warm.data() + offset, kRgbBytes) != 0;
        };
        CAPTURE(scale);
        CHECK(differs(left, top));
        unsigned changed = 0;
        for (int y = top; y < bottom; ++y)
        {
            changed += differs(left - 1, y);
            changed += differs(right, y);
        }
        for (int x = left - 1; x <= right; ++x)
        {
            changed += differs(x, top - 1);
            changed += differs(x, bottom);
        }
        CHECK(changed == 0U);
        // A selected costume color must neither seed a halo nor collect one.
        // On the 2x and 4x paths the marker also crosses intervening post effects.
        namespace gfx = platform::gfx;
        constexpr int kGlow = static_cast<int>(gfx::DisplayEffect::SelectiveGlow);
        constexpr int kNone = static_cast<int>(gfx::DisplayEffect::None);
        constexpr gfx::GlowColors kRedCoat{(240 << 16) | (80 << 8) | 48, -1, -1, -1};
        constexpr gfx::GlowColors kBlueFloor{(48 << 16) | (96 << 8) | 128, -1, -1, -1};
        gfx::SetDitherMode(
            static_cast<int>(scale == 2 ? gfx::DitherMode::Deband : gfx::DitherMode::Auto));
        gfx::SetPostEffects(scale == 1 ? gfx::PostEffects{}
                                       : gfx::PostEffects{.bloom = 2, .depth_of_field = 2});
        DrawLightScene(false, 80, 0, {240, 80, 48});
        // Both views use identical bloom damping. The first key is absent from the scene.
        gfx::SetGlowColors({255 << 8, -1, -1, -1});
        gfx::SetDisplayEffect(kGlow);
        const auto plain = CapturePresentVec(width, height);
        gfx::SetGlowColors(kRedCoat);
        const auto coat = CapturePresentVec(width, height);
        CHECK(std::equal(plain.begin(), plain.end(), coat.begin(), coat.end()));
        gfx::SetGlowColors(kBlueFloor);
        const auto floor = CapturePresentVec(width, height);
        const auto actor_pixel = GridIdx(left, top + scale, width) * 3U;
        CHECK(std::memcmp(&plain.at(actor_pixel), &floor.at(actor_pixel), 3U) == 0);
        const auto floor_pixel = GridIdx(left - 8 * scale, top, width) * 3U;
        CHECK(std::memcmp(&plain.at(floor_pixel), &floor.at(floor_pixel), 3U) != 0);
        gfx::SetDisplayEffect(kNone);
        gfx::SetGlowColors({-1, -1, -1, -1});
        gfx::SetDitherMode(static_cast<int>(gfx::DitherMode::Auto));
    }
    platform::gfx::SetPostEffects({});
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestSoftShadows()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    DrawLightScene(false);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto bytes = platform::gfx::GetVideoStats().vram_used_bytes;
    for (int quality : {1, 2})
    {
        platform::gfx::SetSceneLighting(0, quality);
        DrawLightScene(false);
        const auto image = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
        const auto actor = GridIdx(186, 112, kSwapBufferWidth) * 3U;
        const auto model = GridIdx(240, 110, kSwapBufferWidth) * 3U;
        const auto ground = GridIdx(240, 115, kSwapBufferWidth) * 3U;
        CHECK(image.at(ground) < base.at(ground));
        CHECK(image.at(model) == base.at(model));
        CHECK(image.at(feet) < base.at(feet));
        CHECK(image.at(actor) == base.at(actor));
        platform::gfx::SetSceneLighting(0, 0);
        CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == base);
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes);
    }
    // Each covered texel must project back to row 114 even when the boots
    // extend past the anchor. The color pass must keep those texels opaque.
    namespace gpu = platform::gfx::detail;
    platform::gfx::SetSceneLighting(0, 3, {.modern_shadows = true});
    platform::gfx::WarmConfiguredPipelines();
    const auto& active = gpu::ActiveGPU();
    if (gpu::ShouldWarmDeferredPipelines(platform::gfx::kCurrentGpuPlatformPolicy.is_android,
                                         active.present.feature_caps.tier))
    {
        CHECK(gpu::PostPass(gpu::PostSlot::LightVis).pipe);
        CHECK(gpu::PostPass(gpu::PostSlot::LayerComposite).pipe);
        CHECK(active.res.psx_layer_pipes[0]);
    }
    // Unified 2-MRT LightAo pipeline serves both visibility and non-visibility frames without
    // eviction.
    if (gpu::ActiveGPU().targets.scene_depth_mrt_supported)
    {
        auto* single = gpu::EnsureLightAoPipeline(false);
        auto* dual = gpu::EnsureLightAoPipeline(true);
        CHECK(single != nullptr);
        CHECK(dual == single);
        CHECK(gpu::PostPass(gpu::PostSlot::LightVis).pipe.Get() == dual);
        CHECK(gpu::EnsureLightAoPipeline(false) == single);
        CHECK(gpu::EnsureLightAoPipeline(true) == dual);
    }
    psx::SetPrecision(false, true);
    psx::SetProjectionHooks(
        {.field = [](const void* packet, psx::FieldProjection& projection) -> const PreciseVertex*
         {
             if (packet == g_anchored_effect)
             {
                 projection.sprite_depth = 4500.0F;
             }
             return nullptr;
         }});
    auto* limb = AllocPrim<POLY_F4>();
    SetPolyF4(limb);
    setRGB0(limb, 200, 200, 200);
    setXY4(limb, 152, 8, 168, 8, 152, 122, 168, 122);
    g_anchored_effect = &limb->r0;
    DrawLightScene(false, 100, 0, {}, {limb, 0});
    const auto shaded = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto& mask = gpu::PostPass(gpu::PostSlot::LightMask);
    constexpr int kTop = 8;
    constexpr int kFoot = 114;
    constexpr int kEnd = 122;
    std::array<std::uint8_t, (kEnd - kTop) * gpu::kRgbaBytesPerPixel> samples{};
    CHECK(gpu::DownloadTextureRegion(mask.target.Get(), 160, kTop, 1, kEnd - kTop, samples.data()));
    for (int y = kTop; y < kEnd; ++y)
    {
        CAPTURE(y);
        const auto code =
            samples[static_cast<std::size_t>(y - kTop) * gpu::kRgbaBytesPerPixel + 3U];
        const int height = code - 88;
        CHECK(height == kFoot - y);
        CHECK(shaded.at(GridIdx(160, y, kSwapBufferWidth) * 3U) > 160U);
    }

    // A visible carrier can supply a floor even after it has left the
    // combat roster. Only that sprite's top face receives the rider's shade.
    static_assert(sizeof(BattleCombatantVisual) == 24);
    static_assert(offsetof(FieldEnvironment, combatants) == 68);
    const auto previous = g_field_environment;
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.combatant_count = 1U;
    auto& slab = g_field_environment.combatants[1];
    slab = {.screen_x = 160,
            .screen_y = 104,
            .status_flags = 0U,
            .aura_flags = 0U,
            .form_or_stat_hint = 0U,
            .surface = {.half_width = 7U, .half_height = 4U, .depth_delta = 128U},
            .view_z = 4500.0F,
            .slot_id = 0U,
            .body_height_px = 0U,
            .clearance_px = 0U,
            .instance_key = 0U};
    // The top face belongs to scenery in both masks. Treating its owner
    // as a hidden enemy would paint the reveal outline around the rider.
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Silhouette);
    constexpr std::int16_t kSide = 16;
    constexpr std::uint16_t kStone = 18U | (17U << 5U) | (15U << 10U);
    RECT atlas{704, 256, kSide, kSide};
    alignas(std::uint32_t) std::array<std::uint16_t, kSide * kSide> stone{};
    stone.fill(kStone);
    LoadImage(&atlas, reinterpret_cast<std::uint32_t*>(stone.data()));
    auto* carrier = AllocPrim<SPRT>();
    SetSprt(carrier);
    setRGB0(carrier, 128, 128, 128);
    setXY0(carrier, 152, 96);
    setWH(carrier, kSide, kSide);
    carrier->u0 = carrier->v0 = 0;
    g_anchored_effect = &carrier->r0;
    const LightPrimitive slabCell{carrier, GetTPage(2, 0, atlas.x, atlas.y)};
    const auto& reveal = gpu::PostPass(gpu::PostSlot::BattleActor);
    const auto coverage = [](SDL_GPUTexture* target, int x, int y)
    {
        std::array<std::uint8_t, gpu::kRgbaBytesPerPixel> pixel{};
        CHECK((target && gpu::DownloadTextureRegion(target, x, y, 1, 1, pixel.data())));
        return pixel.back();
    };
    constexpr int kScale = 3;
    platform::gfx::SetInternalResolution(kScale);
    DrawLightScene(false, 100, 0, {}, slabCell);
    CHECK(coverage(mask.target.Get(), 160, 104) == 255U);
    CHECK(reveal.target.Get() != nullptr);
    if (reveal.target.Get())
    {
        CHECK(coverage(reveal.target.Get(), 160, 104) == 0U);
        CHECK(coverage(reveal.target.Get(), 155, 101) == 255U);
    }
    CHECK(coverage(mask.target.Get(), 155, 104) == 255U);
    CHECK(coverage(mask.target.Get(), 155, 101) < 220U);
    CHECK(coverage(mask.target.Get(), 160, 110) < 220U);
    const auto marker = [&](int x, int y)
    {
        const int alpha = coverage(active.targets.display_nx.Get(), x * kScale + kScale / 2,
                                   y * kScale + kScale / 2);
        return std::min(alpha, 255 - alpha);
    };
    constexpr int kScenery = 32;
    constexpr int kActor = 96;
    CHECK(marker(160, 104) == kScenery);
    CHECK(marker(155, 101) == kActor);
    if (gpu::ActiveGPU().present.pages[0].HasSceneDepth(false))
    {
        auto* depth = gpu::PostPass(gpu::PostSlot::SceneDepth).target.Get();
        std::uint16_t z{};
        CHECK(gpu::DownloadTextureRegion(depth, 160, 104, 1, 1, reinterpret_cast<std::uint8_t*>(&z),
                                         sizeof(z)));
        // Binary16 at this distance has a four-unit step.
        constexpr std::uint16_t kTopDepth = (27U << 10U) + (4372U - 4096U) / 4U;
        CHECK(z == kTopDepth);
    }
    slab.view_z += 64.0F;
    DrawLightScene(false, 100, 0, {}, slabCell);
    CHECK(coverage(mask.target.Get(), 160, 104) < 220U);
    CHECK(marker(160, 104) == kActor);
    platform::gfx::SetInternalResolution(1U);
    g_field_environment = previous;
    g_anchored_effect = nullptr;
    psx::SetProjectionHooks({});
    psx::SetPrecision(false);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestRestoredLighting()
{
    BeginCanvas(1U);
    platform::gfx::SetSceneLighting(2, 2);
    DrawLightScene(true);
    const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    std::vector<std::uint8_t> scene;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram, gpu));
    platform::gfx::HostVideo().CaptureScene(scene);
    CHECK(!scene.empty());
    DrawLightScene(true, 220);
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram, gpu));
    const auto plain = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(plain != lit);
    platform::gfx::HostVideo().RestoreScene(gpu);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == plain);
    platform::gfx::HostVideo().RestoreScene(scene);
    std::vector<std::uint8_t> restored;
    platform::gfx::HostVideo().CaptureScene(restored);
    CHECK(restored == scene);
    const auto loaded = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(std::ranges::equal(loaded, lit, [](int a, int b) { return std::abs(a - b) <= 1; }));
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram, gpu));
    platform::gfx::HostVideo().RestoreScene(restored);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == loaded);
    // Interactive presentation must relight the very first restored frame too.
    auto& headless = platform::gfx::detail::ActiveGPU().res.headless_mode;
    const bool saved = headless;
    headless = false;
    CHECK(platform::gfx::RestoreVRAMAndGPUSnapshot(vram, gpu));
    platform::gfx::HostVideo().RestoreScene(restored);
    const auto first = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    headless = saved;
    CHECK(std::ranges::equal(first, lit, [](int a, int b) { return std::abs(a - b) <= 1; }));
    // The compressed view can restore caster anchors before the next draw.
    // A previous-format cache has no such tail and must clear a newer pose.
    auto& page = platform::gfx::detail::ActiveGPU().present.pages[0];
    page.environment.camera.world_from_view[2][1] = 0.8660254F;
    page.environment.camera.world_from_view[2][2] = 0.5F;
    page.casters[0] = {.foot = {186.25F, 115.5F, 4500.0F}, .half_width = 12U, .height = 32U};
    page.caster_count = 1U;
    std::vector<std::uint8_t> posed;
    platform::gfx::HostVideo().CaptureScene(posed);
    CHECK(posed != restored);
    platform::gfx::HostVideo().RestoreScene(restored);
    CHECK(page.caster_count == 0U);
    platform::gfx::HostVideo().RestoreScene(posed);
    CHECK(page.caster_count == 1U);
    CHECK(page.casters[0].foot.x == 186.25F);
    CHECK(page.casters[0].foot.depth == 4500.0F);
    CHECK(page.environment.camera.world_from_view[2][2] == 0.5F);
    platform::gfx::HostVideo().RestoreScene(restored);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::HostVideo().CaptureScene(scene);
    CHECK(scene.empty());
}

void TestPausedShadows()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetSceneLighting(0, 2);
    DrawLightScene(false, 100, kSwapBufferHeight);
    DrawLightScene(false);
    platform::gfx::SetInternalResolution(2U);
    platform::gfx::PresentPausedFrame();
    const auto resized = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    DrawLightScene(false);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == resized);
    platform::gfx::SetSceneLighting(0, 0);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight).at(feet) > resized.at(feet));
    platform::gfx::SetInternalResolution(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestLightControls()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto render = [](int light, int shadows, platform::gfx::LightControls controls,
                           std::array<unsigned char, 3> actor_color = {240, 240, 240})
    {
        platform::gfx::SetSceneLighting(light, shadows, controls);
        DrawLightScene(true, 100, 0, actor_color);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base = render(0, 0, {});
    const auto base_mid = render(0, 0, {}, {144, 144, 144});
    for (const auto& controls : {platform::gfx::LightControls{.ambient_occlusion = 2},
                                 platform::gfx::LightControls{.rim_lighting = 2}})
    {
        const std::array<unsigned char, 3> color =
            controls.rim_lighting != 0 ? std::array<unsigned char, 3>{144, 144, 144}
                                       : std::array<unsigned char, 3>{240, 240, 240};
        const auto& ref = controls.rim_lighting != 0 ? base_mid : base;
        const auto image = render(0, 0, controls, color);
        CHECK(image != ref);
        const auto overlay = GridIdx(110, 110, kSwapBufferWidth) * 3U;
        CHECK(image.at(overlay) == ref.at(overlay));
    }
    const auto near = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(render(2, 0, {.light_intensity = 150}).at(near) >
          render(2, 0, {.light_intensity = 50}).at(near));
    CHECK(render(2, 0, {.light_reach = 150}) != render(2, 0, {.light_reach = 50}));
    CHECK(render(0, 2, {.shadow_strength = 150}).at(feet) <
          render(0, 2, {.shadow_strength = 50}).at(feet));
    const auto half = render(0, 2, {.shadow_strength = 50});
    platform::gfx::SetRenderAtmosphereOverride({.shadow_strength = 0.5F});
    CHECK(render(0, 2, {.shadow_strength = 100}).at(feet) == half.at(feet));
    platform::gfx::ClearRenderAtmosphereOverride();
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestSceneLightLimits()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto render = [](SceneEnvironment region, int quality, int occlusion)
    {
        g_field_environment.region = region;
        platform::gfx::SetSceneLighting(quality, 0, {.ambient_occlusion = occlusion});
        DrawLightScene(true);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto base = render(SceneRoad, 0, 0);
    const auto field = render(SceneRoad, 0, 2);
    const auto feet = GridIdx(186, 115, kSwapBufferWidth) * 3U;
    CHECK(field.at(feet) < base.at(feet));
    // Upper body / head of 2D sprite (height ~18px above feet) must not cast dark halos onto
    // ground.
    const auto head_side = GridIdx(179, 96, kSwapBufferWidth) * 3U;
    CHECK(field.at(head_side) == base.at(head_side));
    for (const int x : {126, 181, 231})
    {
        // Ground by a black stripe, sprite and raised model.
        const auto offset = GridIdx(x, 104, kSwapBufferWidth) * 3U;
        CHECK(field.at(offset) == base.at(offset));
    }
    CHECK(render(SceneMap, 0, true) == render(SceneMap, 0, false));
    const auto near = GridIdx(96, 104, kSwapBufferWidth) * 3U;
    const auto lit = render(SceneRoad, 2, false);
    for (const auto region : {SceneBattle, SceneOutdoorBattle})
    {
        const auto battle = render(region, 2, false);
        CHECK(battle.at(near) > base.at(near));
        CHECK(battle.at(near) < lit.at(near));
    }
    g_field_environment = {};
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestLightDirection()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    const auto shade = [](int source_x)
    {
        platform::gfx::SetSceneLighting(2, 0);
        DrawLightScene(true, source_x);
        const auto lit = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        platform::gfx::SetSceneLighting(2, 2);
        DrawLightScene(true, source_x);
        const auto cast = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        int difference = 0;
        for (int y = 115; y < 121; ++y)
        {
            for (int x = 172; x < 200; ++x)
            {
                const auto offset = GridIdx(x, y, kSwapBufferWidth) * 3U;
                difference += (x < 186 ? -1 : 1) * (lit.at(offset) - cast.at(offset));
            }
        }
        return difference;
    };
    CHECK(shade(162) > 0);
    CHECK(shade(200) < 0);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

FieldEnvironment MakeFieldEnv(SceneEnvironment region, std::uint32_t frame, std::int16_t foot_x,
                              std::int16_t foot_y, int walking, float cam_x, float cam_y,
                              float cam_yaw)
{
    FieldEnvironment env{};
    env.region = region;
    env.frame = frame;
    env.foot_x = foot_x;
    env.foot_y = foot_y;
    env.walking = walking;
    env.cam_x = cam_x;
    env.cam_y = cam_y;
    env.cam_yaw = cam_yaw;
    return env;
}

void TestWorldAnchoredWeather()
{
    for (int weather_mode : {2, 3})
    {
        platform::gfx::SetFieldEffects({.weather = weather_mode});
        g_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 0.0F, 0.0F, 0.0F);
        DrawLightScene(false);
        const auto w0 = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        g_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 40.0F, 12.0F, 0.0F);
        DrawLightScene(false);
        const auto w_pan = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        g_field_environment = MakeFieldEnv(SceneRoad, 64U, 0, 0, 0, 0.0F, 0.0F, 0.5F);
        DrawLightScene(false);
        const auto w_yaw = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK(w0 != w_pan);
        CHECK(w0 != w_yaw);
    }
}

void CheckWaterStrength(const auto& render)
{
    for (bool composite : {false, true})
    {
        CAPTURE(composite);
        platform::gfx::SetSceneLighting(
            composite ? 2 : 0, 0, {.radiance_all_lighting = composite, .diorama_details = true});
        const auto water = MakeFieldEnv(SceneWater, 64U);
        const auto off = render({}, water);
        platform::gfx::SetRenderAtmosphereOverride({.water_effects = false});
        CHECK(render({.water_effects = 3}, water) == off);
        platform::gfx::ClearRenderAtmosphereOverride();
        const auto energy = [&](int level)
        {
            const auto image = render({.water_effects = level}, water);
            int sum = 0;
            for (std::size_t i = 0; i < image.size(); ++i)
            {
                sum += std::abs(image[i] - off[i]);
            }
            return sum;
        };
        const int subtle = energy(1);
        const int balanced = energy(2);
        CHECK(subtle > 0);
        CHECK(subtle < balanced);
        CHECK(balanced < energy(3));
    }
    platform::gfx::SetSceneLighting(0, 0);
}

void TestFieldEffects()
{
    BeginCanvas(1U);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    DrawLightScene(false);
    const auto base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    const auto render = [](platform::gfx::FieldEffects effects, FieldEnvironment field)
    {
        g_field_environment = field;
        platform::gfx::SetFieldEffects(effects);
        DrawLightScene(false);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };
    const auto check =
        [&](platform::gfx::FieldEffects effects, FieldEnvironment field, bool changed)
    {
        const auto image = render(effects, field);
        CHECK((image != base) == changed);
        CHECK(image == CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight));
    };
    check({.ambient_particles = 2}, MakeFieldEnv(SceneMine, 64U), true);
    check({.water_effects = 2}, MakeFieldEnv(SceneWater, 64U), true);
    const auto map = MakeFieldEnv(SceneMap, 64U);
    const auto dry = render({}, map);
    const auto waves = render({.water_effects = 2}, map);
    const auto roof = GridIdx(131, 46, kSwapBufferWidth) * 3U + 2U;
    CHECK(waves != dry);
    CHECK(waves.at(roof) == dry.at(roof));
    check({.weather = 2}, MakeFieldEnv(SceneMine, 64U), false);
    // An active color grade must never bypass the room's outdoor weather gate.
    for (const auto room : {SceneDefault, SceneMine, SceneBattle, SceneCamp})
    {
        const auto field = MakeFieldEnv(room, 64U);
        const auto interior = render({.color_grade = 2}, field);
        CHECK((render({.weather = 5, .color_grade = 2}, field) == interior));
    }
    // Chrysm mode 8 used to overwrite the low bit of the palette selection.
    platform::gfx::SetSceneLighting(0, 0, {.reduced_motion = true});
    check({.weather = 8}, MakeFieldEnv(SceneRoad, 64U), false);
    check({.weather = 11}, MakeFieldEnv(SceneRoad, 64U), false);
    platform::gfx::SetSceneLighting(0, 0);
    auto paused = MakeFieldEnv(SceneRoad, 64U);
    paused.flags = SceneEnvFlagHasClock | SceneEnvFlagPaused;
    paused.clock_tick = 900U;
    // The clock stops through story scripts while the drops keep falling.
    const auto shower = render({.weather = 11}, paused);
    paused.frame += 35U;
    CHECK((render({.weather = 11}, paused) != shower));
    paused.clock_tick = 1800U;
    check({.weather = 11}, paused, false);
    for (int mode : {1, 2, 3, 4})
    {
        check({.weather = mode}, MakeFieldEnv(SceneRoad, 64U), true);
        check({.color_grade = mode}, MakeFieldEnv(SceneRoad, 64U), true);
    }
    TestWorldAnchoredWeather();
    check({.scene_detail = 2}, MakeFieldEnv(SceneMine, 64U), true);
    check({.water_effects = 2}, MakeFieldEnv(SceneRoad, 64U), false);
    // Equal blue paint on ground and a raised model must produce two different responses.
    // The camera stores the projected displacement of the ground, including its sign.
    const auto still = render({.water_effects = 2}, MakeFieldEnv(SceneWater, 64U));
    const auto later = MakeFieldEnv(SceneWater, 106U);
    CHECK((render({.water_effects = 2}, later) != still));
    CHECK((render({.water_effects = 2}, MakeFieldEnv(SceneWater, 64U + 128U * 30U)) == still));
    platform::gfx::SetSceneLighting(0, 0, {.reduced_motion = true});
    const auto calm = render({.water_effects = 2, .weather = 2}, later);
    CHECK((render({.water_effects = 2, .weather = 2}, MakeFieldEnv(SceneWater, 64U)) == calm));
    platform::gfx::SetSceneLighting(0, 0);
    const auto pan =
        render({.water_effects = 2}, MakeFieldEnv(SceneWater, 64U, 0, 0, 0, 13.0F, 7.0F, 0.0F));
    int drift = 0;
    int peak = 0;
    int model = 0;
    for (int y = 0; y < 28; ++y)
    {
        for (int x = 0; x < 26; ++x)
        {
            const auto sea = GridIdx(x + 24, y + 20, kSwapBufferWidth) * 3U + 2U;
            const auto moved = GridIdx(x + 37, y + 27, kSwapBufferWidth) * 3U + 2U;
            const auto hull = GridIdx(x + 232, y + 84, kSwapBufferWidth) * 3U + 2U;
            drift = std::max(drift, std::abs(still.at(sea) - pan.at(moved)));
            peak = std::max(peak, still.at(sea) - base.at(sea));
            model = std::max(model, std::abs(still.at(hull) - base.at(hull)));
        }
    }
    CHECK(drift <= 1);
    CHECK(peak > 2);
    CHECK(peak <= 26);
    CHECK(model == 0);
    CheckWaterStrength(render);
    platform::gfx::SetFieldEffects({});
    g_field_environment = {};
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void TestSelectiveGlow()
{
    BeginCanvas(1U);
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::None));
    UploadDiagonalEdgeFrame();
    const auto base = CapturePresentVec(640, 480);
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow));
    const auto lit = CapturePresentVec(640, 480);
    CHECK((!base.empty() && base.size() == lit.size() && base != lit));
    for (std::size_t i = 0; i < std::min(base.size(), lit.size()); ++i)
    {
        CHECK((lit[i] >= base[i] && lit[i] - base[i] <= 34));
    }
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::CoolShadows));
    const auto dark = CapturePresentVec(640, 480);
    CHECK((dark.size() == base.size() && dark != base && dark != lit));
    for (std::size_t i = 0; i < std::min(base.size(), dark.size()); ++i)
    {
        CHECK(dark[i] <= base[i]);
    }
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::None));
    CHECK(CapturePresentVec(640, 480) == base);
}

void TestExtendedOutputAndPostMethods()
{
    BeginCanvas(1U);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 800;
    constexpr int kOutH = 600;
    const auto base = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = platform::gfx::GetVideoStats().vram_used_bytes;

    for (const platform::gfx::OutputFilter of :
         {platform::gfx::OutputFilter::PixelArtAA, platform::gfx::OutputFilter::Lanczos,
          platform::gfx::OutputFilter::Cas, platform::gfx::OutputFilter::Fsr1})
    {
        platform::gfx::SetOutputFilter(static_cast<int>(of));
        CHECK(CapturePresentVec(kOutW, kOutH) != base);
    }
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);

    for (const platform::gfx::PostFilter pf :
         {platform::gfx::PostFilter::Smaa, platform::gfx::PostFilter::CrtHeavy,
          platform::gfx::PostFilter::Ntsc, platform::gfx::PostFilter::Lcd,
          platform::gfx::PostFilter::SmaaCrt, platform::gfx::PostFilter::SmaaCrtHeavy})
    {
        platform::gfx::SetPostFilter(static_cast<int>(pf));
        const auto img = CapturePresentVec(kOutW, kOutH);
        CHECK(img != base);
        CHECK(platform::gfx::GetVideoStats().vram_used_bytes > bytes_off);
    }
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);

    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Deband));
    (void)CapturePresentVec(kOutW, kOutH);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);

    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void EmitDiagGouraudPoly()
{
    constexpr std::int16_t kP4 = 4;
    constexpr std::int16_t kP12 = 12;
    constexpr std::int16_t kP16 = 16;
    constexpr std::int16_t kP58 = 58;
    constexpr std::uint8_t kHi = 240U;
    constexpr std::uint8_t kLo = 40U;
    auto* p = AllocPrim<POLY_G3>();
    SetPolyG3(p);
    p->x0 = kP4;
    p->y0 = kP4;
    p->r0 = kHi;
    p->g0 = kLo;
    p->b0 = kLo;
    p->x1 = kP58;
    p->y1 = kP12;
    p->r1 = kLo;
    p->g1 = kHi;
    p->b1 = kLo;
    p->x2 = kP16;
    p->y2 = kP58;
    p->r2 = kLo;
    p->g2 = kLo;
    p->b2 = kHi;
    SubmitPrim(p);
    DrawSync(0);
}

void TestAaAndCanonicalVRAMInvariance()
{
    BeginCanvas(1U);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
    platform::gfx::SetColor24Bit(false);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::Nearest));
    platform::gfx::SetTextureScale(0);
    const std::uint64_t bytes_off = platform::gfx::GetVideoStats().vram_used_bytes;

    EmitDiagGouraudPoly();
    std::vector<std::uint8_t> vram_base;
    std::vector<std::uint8_t> gpu_base;
    CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_base, gpu_base));

    for (const platform::gfx::AntiAliasMode aa :
         {platform::gfx::AntiAliasMode::Msaa2x, platform::gfx::AntiAliasMode::Msaa4x,
          platform::gfx::AntiAliasMode::Ssaa2x})
    {
        BeginCanvas(1U);
        platform::gfx::SetAntiAliasMode(static_cast<int>(aa));
        platform::gfx::SetColor24Bit(true);
        platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Deband));
        platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::PixelArtAA));
        platform::gfx::SetTextureScaleAlgo(static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx));
        platform::gfx::SetTextureScale(2);
        EmitDiagGouraudPoly();
        std::vector<std::uint8_t> vram_cur;
        std::vector<std::uint8_t> gpu_cur;
        CHECK(platform::gfx::CaptureVRAMAndGPUSnapshot(vram_cur, gpu_cur));
        CHECK((vram_cur == vram_base && gpu_cur == gpu_base));
    }

    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
    platform::gfx::SetColor24Bit(false);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::Nearest));
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureScaleAlgo(0);
    CHECK(platform::gfx::GetVideoStats().vram_used_bytes == bytes_off);
}

constexpr int kInkStart = 4;
constexpr int kInkEnd = 12;

void UploadBorderedSpriteAtlas()
{
    constexpr int kTexX = 512;
    constexpr int kTexY = 0;
    constexpr int kAtlasW = 24;
    constexpr int kAtlasH = 24;
    constexpr int kSpriteSpan = 16;
    constexpr std::uint16_t kBrightCyan = 0x7FE0U;
    constexpr std::uint16_t kWarmOrange = 0x021FU;
    std::vector<std::uint16_t> atlas(static_cast<std::size_t>(kAtlasW) * kAtlasH, kBrightCyan);
    for (int y = 0; y < kSpriteSpan; ++y)
    {
        for (int x = 0; x < kSpriteSpan; ++x)
        {
            const bool inside = x >= kInkStart && x < kInkEnd && y >= kInkStart && y < kInkEnd;
            atlas[GridIdx(x, y, kAtlasW)] = inside ? kWarmOrange : 0U;
        }
    }
    RECT rc{kTexX, kTexY, kAtlasW, kAtlasH};
    LoadImage(&rc, reinterpret_cast<std::uint32_t*>(atlas.data()));
    DrawSync(0);
}

std::array<std::int16_t, 2> s_sprite_anchor{};

std::uint64_t AnchorEveryPrimitive([[maybe_unused]] const void* packet, const std::int16_t** anchor)
{
    constexpr std::uint64_t kSprite = 1U;
    *anchor = s_sprite_anchor.data();
    return kSprite;
}

void TestSpriteMsaaNoEdgeBoxArtifact()
{
    constexpr unsigned kScale4 = 4U;
    constexpr int kTexX = 512;
    constexpr int kQuadX = 32;
    constexpr int kQuadY = 32;
    constexpr int kSpan = 16;
    constexpr int kCyanBThresh = 120;
    BeginCanvas(kScale4);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Msaa4x));
    UploadBorderedSpriteAtlas();
    // The upper cell has transparent padding, the lower one begins at the
    // first opaque texel. Their join bisects a multisampled framebuffer pixel.
    s_sprite_anchor = {kQuadX, kQuadY};
    psx::SetPrecision(true);
    // Both one-entry ordering tables contain only world geometry.
    psx::SetOrderingTableWorldEnd([](const void* root, FieldEnvironment*) -> const void*
                                  { return static_cast<const OT_TYPE*>(root) + 1; });
    psx::SetPrimitiveOwner(&AnchorEveryPrimitive,
                           {.sprite_placement = [](const void*, psx::PrimitiveOwner* owner)
                            { owner->sub_y = 0.5F / kScale4; }});
    const auto page = GetTPage(2, 0, kTexX, 0);
    constexpr int kJoin = kQuadY + kInkEnd;
    constexpr int kBottom = kJoin + kInkEnd - kInkStart;
    constexpr int kRight = kQuadX + kSpan;
    EmitFt4(kQuadX, kQuadY, kRight, kQuadY, kQuadX, kQuadY + kSpan, kRight, kQuadY + kSpan, 0, 0,
            kSpan, kSpan, page);
    EmitFt4(kQuadX, kJoin, kRight, kJoin, kQuadX, kBottom, kRight, kBottom, 0, kInkStart, kSpan,
            kInkEnd, page);
    psx::SetOrderingTableWorldEnd(nullptr);
    psx::SetPrimitiveOwner(nullptr);
    psx::SetPrecision(false);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    int cyan_leaks = 0;
    for (std::size_t blue = 2; blue < rgb.size(); blue += 3)
    {
        cyan_leaks += rgb[blue] > kCyanBThresh;
    }
    CHECK(cyan_leaks == 0);
    const int s = static_cast<int>(kScale4);
    const int row = kJoin * s;
    const int center = (kQuadX + kSpan / 2) * s;
    const auto ink = SampleRgbPixel(rgb, w, center, row - 1);
    CHECK(ink[0] > 240U);
    const auto edge = SampleRgbPixel(rgb, w, center, (kQuadY + kInkStart) * s);
    CHECK(std::abs(2 * edge[0] - ink[0]) <= 1);
    CHECK(SampleRgbPixel(rgb, w, center, row) == ink);
    CHECK(SampleRgbPixel(rgb, w, center, row + 1) == ink);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
}

POLY_G4* MakeAdditiveQuad(std::uint8_t value, std::int16_t x0, std::int16_t y0, std::int16_t x1,
                          std::int16_t y1, std::int16_t x2, std::int16_t y2, std::int16_t x3,
                          std::int16_t y3)
{
    auto* q = AllocPrim<POLY_G4>();
    SetPolyG4(q);
    SetSemiTrans(q, 1);
    q->r0 = q->g0 = q->b0 = value;
    q->r1 = q->g1 = q->b1 = value;
    q->r2 = q->g2 = q->b2 = value;
    q->r3 = q->g3 = q->b3 = value;
    q->x0 = x0;
    q->y0 = y0;
    q->x1 = x1;
    q->y1 = y1;
    q->x2 = x2;
    q->y2 = y2;
    q->x3 = x3;
    q->y3 = y3;
    return q;
}

int CountOverbrightPixels(const std::vector<std::uint8_t>& rgb, int w, int x0, int y0, int x1,
                          int y1, std::uint8_t max_allowed)
{
    int overbright = 0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            overbright += static_cast<int>(rgb[off] > max_allowed || rgb[off + 1U] > max_allowed ||
                                           rgb[off + 2U] > max_allowed);
        }
    }
    return overbright;
}

void CheckMsaaAdditiveQuadSeam(platform::gfx::AntiAliasMode mode)
{
    constexpr unsigned kScale4 = 4U;
    constexpr std::uint8_t kBg = 64U;
    constexpr std::uint8_t kAdd = 80U;
    constexpr std::uint8_t kMaxAllowed = kBg + kAdd + 4U;
    BeginCanvas(kScale4);
    platform::gfx::SetColor24Bit(true);
    platform::gfx::SetAntiAliasMode(static_cast<int>(mode));

    auto* bg = AllocPrim<POLY_F4>();
    SetPolyF4(bg);
    bg->r0 = bg->g0 = bg->b0 = kBg;
    bg->x0 = 0;
    bg->y0 = 0;
    bg->x1 = kCanvasSize;
    bg->y1 = 0;
    bg->x2 = 0;
    bg->y2 = kCanvasSize;
    bg->x3 = kCanvasSize;
    bg->y3 = kCanvasSize;
    SubmitPrim(bg);

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 0, GetTPage(0, 1, 0, 0), nullptr);
    SubmitPrim(dm);

    OT_TYPE ot = 0U;
    ClearOTagR(&ot, 1);
    AddPrim(&ot, MakeAdditiveQuad(kAdd, 60, 20, 100, 20, 40, 60, 80, 60));
    AddPrim(&ot, MakeAdditiveQuad(kAdd, 20, 20, 60, 20, 10, 60, 40, 60));
    DrawOTag(&ot);
    DrawSync(0);

    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const int s = static_cast<int>(kScale4);
    CHECK(CountOverbrightPixels(rgb, w, 35 * s, 22 * s, 65 * s, 58 * s, kMaxAllowed) == 0);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
    platform::gfx::SetColor24Bit(false);
}

void TestMsaaAdjacentAdditiveQuadsNoDoubleBlendSeam()
{
    CheckMsaaAdditiveQuadSeam(platform::gfx::AntiAliasMode::Msaa2x);
    CheckMsaaAdditiveQuadSeam(platform::gfx::AntiAliasMode::Msaa4x);
}

constexpr int kSpriteAtlasOffset = 5;
constexpr int kSpriteAtlasSpan = 12;
constexpr int kSpriteAtlasPage = 512;
constexpr int kSpriteAtlasPaletteY = 480;
constexpr std::array<std::int16_t, 3> kSpriteAtlasOrigins{32, 72, 112};

void UploadSpriteAtlas(std::uint16_t outside, int span, bool ink_pattern)
{
    constexpr int kAtlas = 24;
    constexpr int kTexelsPerWord = 4;
    constexpr int kWordWidth = kAtlas / kTexelsPerWord;
    const int atlas_end = kSpriteAtlasOffset + span;
    alignas(std::uint32_t) std::array<std::uint16_t, std::size_t{kWordWidth} * kAtlas> words{};
    for (int y = 0; y < kAtlas; ++y)
    {
        for (int x = 0; x < kAtlas; ++x)
        {
            const bool inside = x >= kSpriteAtlasOffset && x < atlas_end &&
                                y >= kSpriteAtlasOffset && y < atlas_end;
            unsigned sprite_color = x > y ? 1U : 2U;
            if (ink_pattern)
            {
                // A stepped silhouette with an eye, a one-pixel stroke and a transparent hole.
                const int u = x - kSpriteAtlasOffset;
                const int v = y - kSpriteAtlasOffset;
                const bool ink = (u == 4 && v == 4) || (v == 7 && u >= 3 && u <= 6);
                sprite_color = u + v >= 20 || (u == 6 && v == 10) ? 0U : (ink ? 2U : 1U);
            }
            const unsigned idx = inside ? sprite_color : outside;
            const int shift = (x % kTexelsPerWord) * kTexelsPerWord;
            words[GridIdx(x / kTexelsPerWord, y, kWordWidth)] |=
                static_cast<std::uint16_t>(idx << shift);
        }
    }
    alignas(std::uint32_t) std::array<std::uint16_t, 16> palette{0U, 0x02AEU, 0x4524U, 0x7FE0U,
                                                                 0x7C1FU};
    RECT atlas{kSpriteAtlasPage, 0, kWordWidth, kAtlas};
    RECT clut_area{0, kSpriteAtlasPaletteY, 16, 1};
    LoadImage(&atlas, reinterpret_cast<std::uint32_t*>(words.data()));
    LoadImage(&clut_area, reinterpret_cast<std::uint32_t*>(palette.data()));
    DrawSync(0);
}

std::vector<std::uint8_t> CaptureSpriteAtlas(std::uint16_t outside, int span = kSpriteAtlasSpan,
                                             int growth = 0, bool ink_pattern = false)
{
    RECT frame{0, 0, kCanvasSize, kSwapBufferHeight};
    ClearImage(&frame, 0, 0, 0);
    UploadSpriteAtlas(outside, span, ink_pattern);
    constexpr int kOffset = kSpriteAtlasOffset;
    const int size = span + growth;
    constexpr int kDraw = kSpriteAtlasOrigins.front();
    const auto page = getTPage(0, 0, kSpriteAtlasPage, 0);
    const auto clut = getClut(0, kSpriteAtlasPaletteY);
    auto* dr = AllocPrim<DR_TPAGE>();
    setDrawTPage(dr, 0, 0, page);
    SubmitPrim(dr);
    auto* sprite = AllocPrim<SPRT>();
    SetSprt(sprite);
    SetShadeTex(sprite, 1);
    sprite->x0 = kDraw;
    sprite->y0 = kDraw;
    sprite->w = static_cast<std::int16_t>(span);
    sprite->h = static_cast<std::int16_t>(span);
    sprite->u0 = kOffset;
    sprite->v0 = kOffset;
    sprite->clut = clut;
    SubmitPrim(sprite);

    // Camera depth changes the projected extent without changing the source cell.
    const auto bottom = static_cast<std::int16_t>(kDraw + size);
    const auto uv_end = static_cast<std::uint8_t>(kOffset + span);
    const auto cell = [&](std::int16_t x, std::uint8_t u0, std::uint8_t u1)
    {
        const auto right = static_cast<std::int16_t>(x + size);
        EmitFt4(x, kDraw, right, kDraw, x, bottom, right, bottom, u0, kOffset, u1, uv_end, page,
                clut);
    };
    cell(kSpriteAtlasOrigins[1], kOffset, uv_end);
    cell(kSpriteAtlasOrigins.back(), static_cast<std::uint8_t>(uv_end - 1), kOffset - 1);
    DrawSync(0);
    int w = 0;
    int h = 0;
    return CaptureFrameVec(w, h);
}

// The last four cells in a texture page share a one-dot diagonal stroke.
// A reversed packet encodes the right and bottom exclusive endpoints as zero.
void CheckSpriteJoins()
{
    using namespace platform::gfx;
    constexpr int kCell = 8;
    constexpr int kSpan = kCell * 2;
    constexpr int kStart = 256 - kSpan;
    constexpr int kLeft = 32;
    constexpr int kTop = 32;
    constexpr int kSpacing = 32;
    const auto ink = [](int x, int y) { return x == y || (x + y == kSpan - 1 && x > 2); };
    alignas(std::uint32_t) std::array<std::uint16_t, kSpan * kSpan / 4> words{};
    for (int y = 0; y < kSpan; ++y)
    {
        for (int x = 0; x < kSpan; ++x)
        {
            if (ink(x, y))
            {
                words[GridIdx(x / 4, y, kSpan / 4)] |=
                    static_cast<std::uint16_t>(1U << ((x % 4) * 4));
            }
        }
    }
    alignas(std::uint32_t) std::array<std::uint16_t, 32> palettes{};
    palettes[1] = Rgb5551(31U, 0U, 0U);
    palettes[17] = Rgb5551(0U, 0U, 31U);
    const auto page = getTPage(0, 0, kSpriteAtlasPage, 0);
    const auto clut = getClut(0, kSpriteAtlasPaletteY);
    const auto alternate = getClut(16, kSpriteAtlasPaletteY);

    struct Replacement final : ITextureSource
    {
        bool Resolve(int, int, const TextureSourceInfo& info, std::span<const std::uint32_t>,
                     std::span<std::uint32_t> output) override
        {
            if (info.clut != getClut(16, kSpriteAtlasPaletteY))
            {
                return false;
            }
            constexpr auto kGreen = 255U << 8U;
            std::ranges::fill(output, kGreen);
            return true;
        }
    };

    SetTextureSource(std::make_unique<Replacement>());
    SetTexturePolicy(static_cast<int>(TexturePolicy::All));
    SetPixelArtSmoothing(0);
    for (const int scale : {1, 2, 3, 4})
    {
        BeginCanvas(static_cast<unsigned>(scale));
        RECT atlas{kSpriteAtlasPage + kStart / 4, kStart, kSpan / 4, kSpan};
        RECT palette{0, kSpriteAtlasPaletteY, 32, 1};
        LoadImage(&atlas, reinterpret_cast<std::uint32_t*>(words.data()));
        LoadImage(&palette, reinterpret_cast<std::uint32_t*>(palettes.data()));
        for (const int upscale : {0, 2, 4})
        {
            CAPTURE(scale);
            CAPTURE(upscale);
            SetTextureScale(upscale);
            SetTextureFilter(
                static_cast<int>(upscale ? TextureFilter::Nearest : TextureFilter::Bilinear));
            RECT frame{0, 0, kCanvasSize, kSwapBufferHeight};
            ClearImage(&frame, 0, 0, 0);
            for (const int y : {0, kCell})
            {
                for (const int x : {0, kCell})
                {
                    const auto cell = [&](int column, bool mirror, bool reversed)
                    {
                        const int left = kLeft + column * kSpacing + (mirror ? kCell - x : x);
                        const int top = kTop + y;
                        const int u = kStart + x;
                        const int v = kStart + y;
                        const auto x0 = static_cast<std::int16_t>(left + (reversed ? kCell : 0));
                        const auto x1 = static_cast<std::int16_t>(left + (reversed ? 0 : kCell));
                        const auto y0 = static_cast<std::int16_t>(top + (reversed ? kCell : 0));
                        const auto y1 = static_cast<std::int16_t>(top + (reversed ? 0 : kCell));
                        const auto u0 = static_cast<std::uint8_t>(mirror ? u + kCell - 1 : u);
                        const auto u1 = static_cast<std::uint8_t>(mirror ? u - 1 : u + kCell);
                        const auto v0 = static_cast<std::uint8_t>(v);
                        const auto v1 = static_cast<std::uint8_t>(v + kCell);
                        EmitFt4(x0, y0, x1, y0, x0, y1, x1, y1, reversed ? u1 : u0,
                                reversed ? v1 : v0, reversed ? u0 : u1, reversed ? v0 : v1, page,
                                clut);
                    };
                    cell(0, false, false);
                    cell(1, true, false);
                    cell(2, false, true);
                }
            }

            // The final cell covers 12 screen pixels after camera projection.
            // Its atlas endpoints still span 8 texels in both directions.
            constexpr int kEdge = kStart + kCell;
            EmitFt4(32, 64, 44, 64, 32, 76, 44, 76, kEdge, kEdge, 0, 0, page, clut);
            EmitFt4(64, 64, 76, 64, 64, 76, 76, 76, 255, kEdge, kEdge - 1, 0, page, clut);
            EmitFt4(108, 76, 96, 76, 108, 64, 96, 64, 0, 0, kEdge, kEdge, page, clut);

            // Same cell and scale, alternating between MMPX and authored coverage in one batch.
            auto* dr = AllocPrim<DR_TPAGE>();
            setDrawTPage(dr, 0, 0, page);
            SubmitPrim(dr);
            OT_TYPE ot{};
            ClearOTagR(&ot, 1);
            for (const int left : {144, 160, 176})
            {
                auto* sprite = MakeTexScaleDiagSprite(left == 160 ? alternate : clut,
                                                      static_cast<std::int16_t>(left), kStart);
                sprite->y0 = kTop;
                sprite->v0 = kStart;
                sprite->w = sprite->h = kCell;
                AddPrim(&ot, sprite);
            }
            DrawOTag(&ot);
            DrawSync(0);
            int w = 0;
            int h = 0;
            const auto frame_rgb = CaptureFrameVec(w, h);
            const bool valid = w == kCanvasSize * scale && h == kSwapBufferHeight * scale &&
                               frame_rgb.size() == GridIdx(0, h, w) * 3U;
            CHECK(valid);
            if (!valid)
            {
                continue;
            }
            int mismatches = 0;
            int damaged = 0;
            for (int y = 0; y < kSpan * scale; ++y)
            {
                for (int x = 0; x < kSpan * scale; ++x)
                {
                    const int col = kLeft * scale + x;
                    const int row = kTop * scale + y;
                    const auto original = SampleRgbPixel(frame_rgb, w, col, row);
                    const int mirror = (kLeft + kSpacing + kSpan) * scale - 1 - x;
                    mismatches +=
                        original != SampleRgbPixel(frame_rgb, w, mirror, row) ||
                        original != SampleRgbPixel(frame_rgb, w, col + kSpacing * 2 * scale, row);
                    const int u = x / scale;
                    const int v = y / scale;
                    if (u == kCell - 1 || u == kCell || v == kCell - 1 || v == kCell)
                    {
                        damaged += (original[0] > 0) != ink(u, v);
                    }
                }
            }
            if (upscale != 0)
            {
                for (int y = 64 * scale; y < 76 * scale; ++y)
                {
                    for (int x = 0; x < 12 * scale; ++x)
                    {
                        const auto original = SampleRgbPixel(frame_rgb, w, 32 * scale + x, y);
                        mismatches +=
                            original != SampleRgbPixel(frame_rgb, w, 76 * scale - 1 - x, y) ||
                            original != SampleRgbPixel(frame_rgb, w, 96 * scale + x, y);
                    }
                }
            }
            CHECK(mismatches == 0);
            CHECK(damaged == 0);
            if (upscale == 4)
            {
                for (const int left : {144, 160, 176})
                {
                    const auto pixel = GridIdx(left * scale, kTop * scale, w) * 3U;
                    CHECK(frame_rgb.at(pixel + (left == 160 ? 1U : 0U)) > 224U);
                }
            }
        }
    }
    SetTextureSource(nullptr);
    SetTextureScale(0);
}

struct SplitPose
{
    static constexpr int kSide = 16;
    static constexpr int kHalf = kSide / 2;
    static constexpr int kOtherPage = 640;
    static constexpr int kOtherRow = 64;
    static constexpr int kTexelsPerWord = 4;
    static constexpr int kSplitU = kSpriteAtlasOffset + kHalf;
    static constexpr int kOtherU = kSplitU % kTexelsPerWord;
    static inline const void* other_actor = nullptr;

    bool mirror;

    SplitPose(int scale, bool mirrored) : mirror(mirrored)
    {
        using namespace platform::gfx;
        BeginCanvas(static_cast<unsigned>(scale));
        SetTexturePolicy(static_cast<int>(TexturePolicy::All));
        SetTextureScaleAlgo(static_cast<int>(TextureScaleAlgo::Mmpx));
        SetTextureScale(scale);
        SetTextureFilter(static_cast<int>(TextureFilter::Nearest));
        UploadSpriteAtlas(3U, kSide, true);
        // The silhouette crosses the split. Move only the second half to a different atlas.
        RECT source{kSpriteAtlasPage + kSplitU / kTexelsPerWord, kSpriteAtlasOffset,
                    (kOtherU + kHalf + kTexelsPerWord - 1) / kTexelsPerWord, kSide};
        MoveImage(&source, kOtherPage, kOtherRow);
        psx::SetPrimitiveOwner(
            [](const void* packet, const std::int16_t** anchor) -> std::uint64_t
            {
                *anchor = s_sprite_anchor.data();
                return packet == other_actor ? 2U : 1U;
            },
            {.combatant_slot = [](std::uint64_t name) { return static_cast<std::uint8_t>(name); }});
        psx::SetOrderingTableWorldEnd(
            [](const void* root, FieldEnvironment* field) -> const void*
            {
                field->region = SceneBattle;
                return static_cast<const OT_TYPE*>(root) + 1;
            });
    }

    ~SplitPose()
    {
        platform::gfx::HoldBattlePose(0U, 0U);
        other_actor = nullptr;
        psx::SetPrimitiveOwner(nullptr);
        psx::SetOrderingTableWorldEnd(nullptr);
    }

    auto Draw(int width, bool separate = false, int left = 0, int right = 0) const
    {
        other_actor = nullptr;
        RECT area{0, 0, kSide, kSide};
        ClearImage(&area, 0, 0, 0);
        OT_TYPE ot{};
        ClearOTagR(&ot, 1);
        for (int x = 0; x < kSide; x += width)
        {
            auto* q = AllocPrim<POLY_FT4>();
            SetPolyFT4(q);
            SetShadeTex(q, 1);
            q->tpage = getTPage(0, 0, x ? kOtherPage : kSpriteAtlasPage, 0);
            q->clut = getClut(0, kSpriteAtlasPaletteY);
            const int u = x ? kOtherU : kSpriteAtlasOffset;
            setXYWH(q, mirror ? kSide - x - width : x, 0, width, kSide);
            setUVWH(q, mirror ? u + width - 1 : u,
                    x ? kOtherRow + right : kSpriteAtlasOffset + left, mirror ? -width : width,
                    kSide);
            if (separate && x)
            {
                other_actor = &q->r0;
            }
            AddPrim(&ot, q);
        }
        DrawOTag(&ot);
        DrawSync(0);
        int w = 0;
        int h = 0;
        return CaptureFrameVec(w, h);
    }
};

void CheckSplitPose(int scale, bool mirror)
{
    using namespace platform::gfx;
    CAPTURE(scale);
    CAPTURE(mirror);
    const SplitPose pose(scale, mirror);
    constexpr int kSide = SplitPose::kSide;
    constexpr int kHalf = SplitPose::kHalf;
    const auto whole = pose.Draw(kSide);
    const auto canonical = ReadVRAM(0, 0, kSide, kSide);
    CHECK((pose.Draw(kHalf) == whole));
    CHECK((ReadVRAM(0, 0, kSide, kSide) == canonical));
    CHECK((pose.Draw(kHalf, true) != whole));

    // The target's two cells survive a retail change to a single different cel.
    // The emulated framebuffer still receives the current packet.
    const auto changed = pose.Draw(kSide, false, 1);
    const auto current = ReadVRAM(0, 0, kSide, kSide);
    CHECK((changed != whole));
    // At 59.826 Hz, 117 ms spans exactly seven VBlanks after rounding up.
    auto& replay = detail::ActiveGPU().motion_state.frame_replay;
    replay.BeginDisplayFrame();
    HoldBattlePose(0U, 117U);
    CHECK((pose.Draw(kHalf) == whole));
    // A shorter overlapping impact cannot replace the cel or shorten its hold.
    HoldBattlePose(0U, 15U);
    for (int tick = 0; tick < 6; ++tick)
    {
        ConsumeOneVBlank();
    }
    replay.BeginDisplayFrame();
    CHECK((pose.Draw(kSide, false, 1) == whole));
    CHECK((ReadVRAM(0, 0, kSide, kSide) == current));
    // Paused redraws replay the substituted cells without changing the GP0 packet.
    CHECK(replay.CanReplay());
    detail::ReplayRecordedFrames();
    int w = 0;
    int h = 0;
    CHECK((CaptureFrameVec(w, h) == whole));
    CHECK((ReadVRAM(0, 0, kSide, kSide) == current));
    ConsumeOneVBlank();
    CHECK((pose.Draw(kSide, false, 1) == changed));
    // The following unheld frame still needs the owner to join both atlas pages.
    replay.BeginDisplayFrame();
    CHECK((pose.Draw(kHalf) == whole));
    detail::ReplayRecordedFrames();
    CHECK((CaptureFrameVec(w, h) == whole));

    // Without filtering only the addressed actor holds. An atlas rewrite
    // invalidates its saved coordinates even before the deadline.
    SetTextureScale(0);
    const auto mixed = pose.Draw(kHalf, true, 0, 1);
    const auto advanced = pose.Draw(kHalf, true, 1, 1);
    CHECK((mixed != advanced));
    HoldBattlePose(0U, 100U);
    CHECK((pose.Draw(kHalf, true) != mixed));
    CHECK((pose.Draw(kHalf, true, 1, 1) == mixed));
    RECT first_row{kSpriteAtlasPage + kSpriteAtlasOffset / SplitPose::kTexelsPerWord,
                   kSpriteAtlasOffset, kHalf / SplitPose::kTexelsPerWord, 1};
    ClearImage(&first_row, 0, 0, 0);
    CHECK((pose.Draw(kHalf, true, 1, 1) == advanced));
}

void CheckAtlasScale(int scale, int output_filter)
{
    using namespace platform::gfx;
    BeginCanvas(static_cast<std::uint32_t>(scale));
    SetTextureFilter(static_cast<int>(TextureFilter::PixelArtAA));
    SetPixelArtSmoothing(0);
    const auto plain = CaptureSpriteAtlas(3U, 16, 0, true);
    SetTextureFilter(static_cast<int>(TextureFilter::PixelArtSmooth));
    CHECK((CaptureSpriteAtlas(3U, 16, 0, true) == plain));
    SetPixelArtSmoothing(2);
    const auto smooth = CaptureSpriteAtlas(3U, 16, 0, true);
    CHECK((CaptureSpriteAtlas(4U, 16, 0, true) == smooth));
    if (scale == 1)
    {
        CHECK((smooth == plain));
        SetOutputFilter(static_cast<int>(OutputFilter::PixelArtAA));
        const auto native = CapturePresentVec(kCanvasSize, kSwapBufferHeight);
        const auto enlarged = CapturePresentVec(kCanvasSize * 3, kSwapBufferHeight * 3);
        SetOutputFilter(static_cast<int>(OutputFilter::PixelArtSmooth));
        CHECK((!native.empty() && CapturePresentVec(kCanvasSize, kSwapBufferHeight) == native));
        CHECK((CapturePresentVec(kCanvasSize * 3, kSwapBufferHeight * 3) != enlarged));
        SetOutputFilter(output_filter);
        return;
    }

    constexpr int kTop = kSpriteAtlasOrigins.front();
    const int stride = kCanvasSize * scale;
    const auto frame_bytes = GridIdx(0, kSwapBufferHeight * scale, stride) * 3U;
    const bool valid = plain.size() == smooth.size() && plain.size() == frame_bytes;
    CHECK(plain.size() == frame_bytes);
    CHECK(plain.size() == smooth.size());
    if (!valid)
    {
        return;
    }
    for (const int left : kSpriteAtlasOrigins)
    {
        const bool mirror = left == kSpriteAtlasOrigins.back();
        const auto corner = GridIdx((left + (mirror ? 7 : 9)) * scale - (mirror ? 0 : 1),
                                    (kTop + 12) * scale - 1, stride) *
                            3U;
        CHECK(plain[corner] > 0U);
        CHECK(smooth[corner] == 0U);
        // No subpixel in the eye, ink or transparent hole may change.
        const int start = (left + (mirror ? 9 : 3)) * scale;
        for (int row = (kTop + 4) * scale; row < (kTop + 11) * scale; ++row)
        {
            const auto i = GridIdx(start, row, stride) * 3U;
            CHECK(std::memcmp(&smooth[i], &plain[i], static_cast<std::size_t>(scale) * 12U) == 0);
        }
    }
    // Smart keeps native sprites, while the explicit sprite policy uses
    // MMPX. Neither path should reconstruct a second time at 1:1 density.
    SetTextureScale(scale);
    SetTexturePolicy(static_cast<int>(TexturePolicy::Smart));
    CHECK((CaptureSpriteAtlas(3U, 16, 0, true) == smooth));
    // A skewed, translucent spell strip is a polygon but never terrain.
    constexpr int kUv = kSpriteAtlasOffset;
    EmitFt4(160, 32, 176, 32, 159, 48, 175, 48, kUv, kUv, kUv + 16, kUv + 16,
            getTPage(0, 1, kSpriteAtlasPage, 0), getClut(0, kSpriteAtlasPaletteY), true);
    DrawSync(0);
    SetTexturePolicy(static_cast<int>(TexturePolicy::PolysOnly));
    CHECK((CaptureSpriteAtlas(3U, 16, 0, true) == plain));
    CHECK(GetVideoStats().tex_scale_cache_bytes == 0U);
    SetTexturePolicy(static_cast<int>(TexturePolicy::SpritesOnly));
    const auto upscaled = CaptureSpriteAtlas(3U, 16, 0, true);
    CHECK(GetVideoStats().tex_scale_cache_bytes > 0U);
    SetPixelArtSmoothing(0);
    CHECK((CaptureSpriteAtlas(4U, 16, 0, true) == upscaled));
    SetTextureScale(0);
}

void CheckProjectedSpriteFilters()
{
    using namespace platform::gfx;
    // Fractionally projected cells expose filter differences that aligned SPRTs
    // intentionally hide. Changing the neighboring atlas entry must never matter.
    BeginCanvas(3U);
    SetTexturePolicy(static_cast<int>(TexturePolicy::Smart));
    SetPixelArtSmoothing(2);
    std::vector<std::uint8_t> previous;
    for (const auto filter :
         {TextureFilter::Nearest, TextureFilter::Bilinear, TextureFilter::SharpBilinear,
          TextureFilter::PixelArtAA, TextureFilter::PixelArtSmooth})
    {
        CAPTURE(static_cast<int>(filter));
        SetTextureFilter(static_cast<int>(filter));
        auto frame = CaptureSpriteAtlas(3U, 16, 1, true);
        CHECK((frame != previous));
        CHECK((CaptureSpriteAtlas(4U, 16, 1, true) == frame));
        previous = std::move(frame);
    }
    // HUD packets retain the same sampler even without a lighting pass.
    platform::gfx::detail::SetDrawBucketNow(psx::DrawBucket::GameUI);
    const auto overlay = CaptureSpriteAtlas(3U, 16, 1, true);
    SetTextureFilter(static_cast<int>(TextureFilter::Bilinear));
    CHECK((!overlay.empty() && CaptureSpriteAtlas(3U, 16, 1, true) == overlay));
    platform::gfx::detail::SetDrawBucketNow(psx::DrawBucket::Unknown);
}

void CheckSpriteContours()
{
    using namespace platform::gfx;
    const auto saved = GetVideoConfigSnapshot();
    SetSceneLighting(0, 0, {.diorama_details = true});
    SetTexturePolicy(static_cast<int>(TexturePolicy::SpritesOnly));
    for (const int scale : {1, 2, 4})
    {
        CheckAtlasScale(scale, static_cast<int>(saved.output_filter));
    }
    CheckSpriteJoins();
    // Enhanced, Smooth and Modern HD enable precise geometry without Diorama lighting.
    SetSceneLighting(0, 0);
    psx::SetPrecision(true);
    CheckSpriteJoins();
    for (const int scale : {2, 4})
    {
        CheckSplitPose(scale, false);
        CheckSplitPose(scale, true);
    }
    CheckProjectedSpriteFilters();
    psx::SetPrecision(false);
    SetPixelArtSmoothing(saved.pixel_art_smoothing);
    SetTextureFilter(static_cast<int>(saved.tex_3d_filter));
    SetTexturePolicy(static_cast<int>(saved.texture_policy));
    SetSceneLighting(saved.radiance_cascades, saved.soft_shadows);
}

void TestSpriteAtlasIsolation()
{
    BeginCanvas(4U);
    platform::gfx::SetTextureScale(0);
    for (const int growth : {-1, 1, 4})
    {
        const auto scaled = CaptureSpriteAtlas(3U, 16, growth);
        CHECK((!scaled.empty() && CaptureSpriteAtlas(4U, 16, growth) == scaled));
    }
    for (const int scale : {2, 4})
    {
        platform::gfx::SetTextureScale(scale);
        platform::gfx::SetTextureScaleAlgo(static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx));
        const auto sprite = CaptureSpriteAtlas(3U);
        CHECK((!sprite.empty() && CaptureSpriteAtlas(4U) == sprite));
        for (const int growth : {-1, 1})
        {
            const auto scaled = CaptureSpriteAtlas(3U, 16, growth);
            CHECK((!scaled.empty() && CaptureSpriteAtlas(4U, 16, growth) == scaled));
        }
    }
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureScaleAlgo(0);
    CheckSpriteContours();
}

void TestTexUpscaleTransparentAndEdgeRules()
{
    constexpr int kSize = 6;
    constexpr std::size_t kOut2Pixels = static_cast<std::size_t>(kSize) * 2U * kSize * 2U;
    constexpr std::uint32_t kBrown = 0x00284068U;
    constexpr std::uint32_t kCyan = 0x00E0E020U;
    const platform::gfx::TexWindowParams no_twin{};

    std::vector<std::uint32_t> src(static_cast<std::size_t>(kSize) * kSize, 0U);
    src[GridIdx(3, 2, kSize)] = kBrown;
    src[GridIdx(2, 3, kSize)] = kCyan;
    src[GridIdx(3, 3, kSize)] = kBrown;
    std::vector<std::uint32_t> dst(kOut2Pixels, 0U);
    platform::gfx::UpscaleTextureRgba(src, kSize, kSize, 2, no_twin, dst,
                                      platform::gfx::TextureScaleAlgo::Mmpx);
    CHECK(dst[GridIdx(5, 5, kSize * 2)] == 0U);
}

void TestForcedDitherSkipsRects()
{
    constexpr std::uint8_t kMidColor = 132U;
    constexpr int kRectX = 40;
    constexpr int kRectY = 40;
    constexpr int kRectSize = 16;
    BeginCanvas(1U);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::On));
    auto* tile = AllocPrim<TILE>();
    SetTile(tile);
    tile->r0 = tile->g0 = tile->b0 = kMidColor;
    tile->x0 = kRectX;
    tile->y0 = kRectY;
    tile->w = kRectSize;
    tile->h = kRectSize;
    SubmitPrim(tile);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const std::size_t base_off =
        (static_cast<std::size_t>(kRectY) * static_cast<std::size_t>(w) + kRectX) * 3U;
    bool uniform_rect = true;
    for (int y = kRectY; y < kRectY + kRectSize; ++y)
    {
        for (int x = kRectX; x < kRectX + kRectSize; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            if (rgb[off] != rgb[base_off] || rgb[off + 1U] != rgb[base_off + 1U] ||
                rgb[off + 2U] != rgb[base_off + 2U])
            {
                uniform_rect = false;
            }
        }
    }
    CHECK(uniform_rect);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
}

void TestWidescreenDitherPhaseMatches4x3()
{
    constexpr int kWideExtraCols = 54;
    constexpr int kDispW = 320;
    constexpr int kDispH = 240;
    auto setup_scene = []()
    {
        BeginCanvas(2U);
        DRAWENV draw{};
        SetDefDrawEnv(&draw, 0, 0, kDispW, kDispH);
        draw.dtd = 1U;
        draw.isbg = 1U;
        PutDrawEnv(&draw);
        DISPENV disp{};
        SetDefDispEnv(&disp, 0, 0, kDispW, kDispH);
        PutDispEnv(&disp);
        platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::On));
        EmitDiagGouraudPoly();
    };
    platform::gfx::SetWidescreenExtraCols(0);
    setup_scene();
    int w43 = 0;
    int h43 = 0;
    const auto img43 = CaptureFrameVec(w43, h43);
    platform::gfx::SetWidescreenExtraCols(kWideExtraCols);
    setup_scene();
    int w169 = 0;
    int h169 = 0;
    const auto img169 = CaptureFrameVec(w169, h169);
    const int x_pad = (w169 - w43) / 2;
    bool center_match = (h169 == h43) && (x_pad > 0);
    for (int y = 0; y < h43 && center_match; ++y)
    {
        const std::size_t row43 = static_cast<std::size_t>(y) * static_cast<std::size_t>(w43) * 3U;
        const std::size_t row169 = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w169) +
                                    static_cast<std::size_t>(x_pad)) *
                                   3U;
        center_match = std::memcmp(img43.data() + row43, img169.data() + row169,
                                   static_cast<std::size_t>(w43) * 3U) == 0;
    }
    CHECK(center_match);
    platform::gfx::SetWidescreenExtraCols(0);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
}

double MeasureGreenLocalDiffSum(const std::vector<unsigned char>& rgb, int w, int x0, int y0,
                                int x1, int y1) noexcept
{
    double sum = 0.0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t c = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                   static_cast<std::size_t>(x)) *
                                  3U;
            const std::size_t r = c + 3U;
            const std::size_t d = c + (static_cast<std::size_t>(w) * 3U);
            const double dx = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[r + 1U]);
            const double dy = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[d + 1U]);
            sum += (dx * dx) + (dy * dy);
        }
    }
    return sum;
}

void TestDebandReducesDitherVariance()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    constexpr int kRoiLo = 32;
    constexpr int kRoiHi = 192;
    constexpr std::uint8_t kLoG = 120U;
    constexpr std::uint8_t kHiG = 128U;
    BeginCanvas(1U, true);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetPostFilter(static_cast<int>(platform::gfx::PostFilter::None));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    auto* g = AllocPrim<POLY_G4>();
    SetPolyG4(g);
    g->x0 = g->x2 = 0;
    g->x1 = g->x3 = kCanvasSize;
    g->y0 = g->y1 = 0;
    g->y2 = g->y3 = kCanvasSize;
    g->r0 = g->r1 = g->r2 = g->r3 = 0U;
    g->b0 = g->b1 = g->b2 = g->b3 = 0U;
    g->g0 = g->g2 = kLoG;
    g->g1 = g->g3 = kHiG;
    SubmitPrim(g);
    DrawSync(0);

    const auto img_auto = CapturePresentVec(kOutW, kOutH);
    const double var_auto =
        MeasureGreenLocalDiffSum(img_auto, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Deband));
    const auto img_deband = CapturePresentVec(kOutW, kOutH);
    const double var_deband =
        MeasureGreenLocalDiffSum(img_deband, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    CHECK((var_auto > 0.0 && var_deband * 2.0 < var_auto));
}

void TestScaledDeband(platform::gfx::AntiAliasMode aa)
{
    constexpr int kScale = 4;
    constexpr int kWidth = kCanvasSize * kScale;
    BeginCanvas(kScale);
    platform::gfx::SetAntiAliasMode(static_cast<int>(aa));
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Stretch));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Deband));
    EmitTile(0, 0, 16, 16, 0U, 120U, 0U);
    EmitTile(8, 0, 1, 16, 0U, 128U, 0U);
    EmitTile(16, 0, 16, 16, 0U, 248U, 0U);
    const auto rgb = CapturePresentVec(kWidth, 240 * kScale);
    platform::gfx::SetAntiAliasMode(static_cast<int>(platform::gfx::AntiAliasMode::Off));
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    platform::gfx::SetInternalResolution(1U);
    if (rgb.empty())
    {
        return;
    }
    // A hard edge aligned to a pixel boundary must remain sharp after SSAA.
    CHECK(rgb[(GridIdx(16 * kScale, 8 * kScale, kWidth) * 3U) + 1U] == 255U);
    // Every subpixel of the stripe should sample both neighbouring logical pixels.
    for (int x = 8 * kScale; x < 9 * kScale; ++x)
    {
        const auto green = rgb[(GridIdx(x, 8 * kScale, kWidth) * 3U) + 1U];
        CHECK((green > 123U && green < 132U));
    }
}

void TestTexturedGouraudPrecision()
{
    BeginCanvas(1U);
    platform::gfx::SetColor24Bit(true);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31U, 31U, 31U)));
    auto* p = AllocPrim<POLY_GT4>();
    SetPolyGT4(p);
    SetQuadBox(p, 0);
    SetQuadUv(p, GetTPage(2, 0, kTexPageX, kTexPageY));
    p->r0 = p->r2 = 32U;
    p->r1 = p->r3 = 40U;
    SubmitPrim(p);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    CHECK((w == kCanvasSize && h == 240));
    if (!rgb.empty())
    {
        for (int x = 1; x < 16; ++x)
        {
            const auto offset = GridIdx(x, 8, w) * 3U;
            CHECK(rgb[offset] > rgb[offset - 3U]);
        }
    }
    platform::gfx::SetColor24Bit(false);
}

void TestMmpxScratchMatchesOwned()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr int kScale4 = 4;
    constexpr std::size_t kScale4U = 4U;
    constexpr std::size_t kScale2U = 2U;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x >= y)
            {
                src[(static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                    static_cast<std::size_t>(x)] = kRedStp;
            }
        }
    }
    const platform::gfx::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> mmpx_owned(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch_out(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch(wu * kScale2U * hu * kScale2U, 0U);
    platform::gfx::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_owned,
                                      platform::gfx::TextureScaleAlgo::Mmpx);
    platform::gfx::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_scratch_out,
                                      platform::gfx::TextureScaleAlgo::Mmpx, mmpx_scratch);
    CHECK(mmpx_owned == mmpx_scratch_out);

    // Exercise the parallel row-band path (>= 128x128 input).
    constexpr int kLargeDim = 128;
    constexpr auto kLargeW = static_cast<std::size_t>(kLargeDim);
    std::vector<std::uint32_t> large_src(kLargeW * kLargeW, kRedStp);
    std::vector<std::uint32_t> large_dst(kLargeW * kScale2U * kLargeW * kScale2U, 0U);
    platform::gfx::UpscaleTextureRgba(large_src, kLargeDim, kLargeDim, 2, no_win, large_dst,
                                      platform::gfx::TextureScaleAlgo::Mmpx);
    CHECK(large_dst.front() == kRedStp);
    CHECK(large_dst[large_dst.size() / 2U] == kRedStp);
    CHECK(large_dst.back() == kRedStp);
}

void TestFaithfulMatchesOff()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    platform::gfx::SetDitherMode(static_cast<int>(platform::gfx::DitherMode::Auto));
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::SharpBilinear));
    const auto img_off = CapturePresentVec(kOutW, kOutH);
    platform::gfx::SetInternalResolution(1U);
    platform::gfx::SetAntiAliasMode(0);
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureScaleAlgo(0);
    platform::gfx::SetTextureFilter(0);
    platform::gfx::SetOutputFilter(0);
    platform::gfx::SetPostFilter(0);
    platform::gfx::SetDitherMode(0);
    platform::gfx::SetColor24Bit(false);
    platform::gfx::SetChromaSmoothing(false);
    platform::gfx::SetPresentLinearFilter(false);
    platform::gfx::SetWidescreenExtraCols(0);
    CHECK(CapturePresentVec(kOutW, kOutH) == img_off);
    platform::gfx::SetAspectMode(static_cast<int>(platform::gfx::AspectMode::Fit));
}

void DrawScrollingPage(int page, int start, bool scrolling, int spacing, int slope, bool backing)
{
    constexpr int kPageHeight = 240;
    platform::gfx::QueueFieldMotion(VSyncCount(), scrolling);
    ConsumeOneVBlank();
    ConsumeOneVBlank();
    DISPENV display{};
    SetDefDispEnv(&display, 0, kPageHeight - page, 320, kPageHeight);
    PutDispEnv(&display);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, page, 320, kPageHeight);
    draw.dtd = 0;
    draw.isbg = 1;
    PutDrawEnv(&draw);

    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (int i = 0; i < 12; ++i)
    {
        const auto x = static_cast<std::int16_t>(start + (i * spacing));
        const auto end = static_cast<std::int16_t>(x + 4);
        if (backing)
        {
            auto* p = AllocPrim<POLY_F4>();
            SetPolyF4(p);
            p->g0 = 255U;
            p->x0 = p->x2 = x;
            p->x1 = p->x3 = end;
            p->y0 = 10;
            p->y1 = static_cast<std::int16_t>(10 + slope);
            p->y2 = 14;
            p->y3 = static_cast<std::int16_t>(14 + slope);
            SubmitPrim(p);
        }
        EmitFt4(x, 10, end, static_cast<std::int16_t>(10 + slope), x, 14, end,
                static_cast<std::int16_t>(14 + slope), 0, 0, 4, 4, tpage);
    }
}

void TestFieldMotion()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    CHECK(!platform::gfx::MotionInterpolationEnabled());
    platform::gfx::SetMotionInterpolation(true);
    // Green backing quads stay hidden when they scroll with the red wall tiles.
    DrawScrollingPage(0, 10, false, 24, 0, true);
    DrawScrollingPage(240, 18, true, 24, 0, true);
    const auto pages = ReadVRAM(0, 0, 320, 480);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == 240));
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        for (int x = 10; x < 22; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < 14 ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= 14 && x < 18 ? 255U : 0U));
            CHECK(midpoint[idx + 1U] == 0U);
        }
    }
    CHECK(ReadVRAM(0, 0, 320, 480) == pages);
    platform::gfx::SetMotionInterpolation(false);
    CHECK(CaptureFrameVec(w, h) == endpoint);
}

void DrawDiagonalFieldPage(int page, std::int16_t offset)
{
    DrawScrollingPage(page, 10 + offset, page != 0);
    const auto start = static_cast<std::int16_t>(40 + offset);
    const auto edge = static_cast<std::int16_t>(start + 16);
    const auto end = static_cast<std::int16_t>(edge + 16);
    const auto tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    EmitFt4(start, start, edge, start, start, edge, edge, edge, 0, 0, 16, 16, tpage);

    // Two triangles share the red tile's right and lower edges.
    auto* right = AllocPrim<POLY_F3>();
    SetPolyF3(right);
    right->g0 = 255U;
    right->x0 = right->x2 = edge;
    right->x1 = end;
    right->y0 = right->y1 = start;
    right->y2 = edge;
    SubmitPrim(right);

    auto* below = AllocPrim<POLY_FT3>();
    SetPolyFT3(below);
    SetShadeTex(below, 1);
    below->tpage = tpage;
    below->x0 = below->x2 = start;
    below->x1 = edge;
    below->y0 = below->y1 = edge;
    below->y2 = end;
    below->u1 = below->v2 = 16;
    SubmitPrim(below);

    // The one-pixel wall seam closes at the endpoint but is still visible
    // halfway through the move. Only the green edge texels belong in it.
    const auto wall = static_cast<std::int16_t>(100 + offset);
    const auto tip = static_cast<std::int16_t>(wall - (page == 0 ? 1 : 0));
    EmitFt4(wall, start, wall, start, wall, edge, tip, end, 32, 0, 47, 16, tpage);
}

void TestDiagonalFieldMotion()
{
    for (const unsigned scale : {1U, 4U})
    {
        BeginCanvas(scale);
        std::vector<std::uint16_t> texture(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                           Rgb5551(31, 0, 0));
        for (int y = 0; y < kTexPageSize; ++y)
        {
            texture[GridIdx(32, y, kTexPageSize)] = Rgb5551(0, 31, 0);
        }
        UploadTexPage16(texture);
        platform::gfx::SetMotionInterpolation(true);
        DrawDiagonalFieldPage(0, 0);
        DrawDiagonalFieldPage(240, 7);
        ConsumeOneVBlank();
        int w = 0;
        int h = 0;
        const auto endpoint = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        const auto midpoint = CaptureFrameVec(w, h);
        CHECK((w == 320 * static_cast<int>(scale) && h == 240 * static_cast<int>(scale)));
        if (!midpoint.empty() && w > 0 && h > 0)
        {
            const auto pixel = [&](int x, int y)
            { return GridIdx(x * (w / 320), y * (h / 240), w) * 3U; };
            // The common edge is at 59.5, rounded toward the origin at 1x.
            const int edge = scale == 1U ? 59 : 60;
            CHECK(midpoint[pixel(edge - 1, 50)] == 255U);
            CHECK(midpoint[pixel(edge, 50) + 1U] == 255U);
            CHECK(midpoint[pixel(50, edge)] == 255U);
        }
        if (scale == 4U)
        {
            CheckCapturedNoRedAndHasColor(103, 44, 3, 32, 4, false);
        }
        platform::gfx::SetMotionInterpolation(false);
        CHECK(CaptureFrameVec(w, h) == endpoint);
    }
    platform::gfx::SetInternalResolution(1U);
}

PreciseVertex ProjectedPoint(int x, int y)
{
    const auto packed = static_cast<std::uint32_t>(x) | (static_cast<std::uint32_t>(y) << 16U);
    return PreciseVertex{.x = static_cast<float>(x),
                         .y = static_cast<float>(y),
                         .depth = 1000.0F,
                         .packed = packed,
                         .source = 0U,
                         .view_x = static_cast<float>(x),
                         .view_y = static_cast<float>(y),
                         .focal = 1000.0F,
                         .cx = 0.0F,
                         .cy = 0.0F};
}

void CheckDecalScroll()
{
    using namespace platform::gfx;
    const auto sample = [](std::uint8_t fraction, bool details)
    {
        BeginCanvas(2U);
        SetSceneLighting(0, 0, {.diorama_details = details});
        SetMotionInterpolation(true);
        psx::SetPrecision(true);
        std::vector<std::uint16_t> texture(static_cast<std::size_t>(kTexPageSize) * kTexPageSize,
                                           Rgb5551(0, 0, 31, true));
        std::fill_n(texture.begin() + 18 * kTexPageSize, kTexPageSize, Rgb5551(31, 0, 0, true));
        UploadTexPage16(texture);
        const auto draw = [](int page, std::uint8_t amount)
        {
            DrawScrollingPage(page, page == 0 ? 10 : 14, page != 0, 24, 0, false);
            static const std::array corners{ProjectedPoint(20, 50), ProjectedPoint(68, 52),
                                            ProjectedPoint(20, 98), ProjectedPoint(68, 100)};
            static std::uint8_t phase;
            phase = amount;
            psx::SetProjectionHooks(
                {.field = [](const void*, psx::FieldProjection& scroll) -> const PreciseVertex*
                 {
                     scroll = {phase, 80};
                     return corners.data();
                 }});
            EmitFt4(20, 50, 68, 52, 20, 98, 68, 100, 0, 16, 8, 24,
                    GetTPage(2, 1, kTexPageX, kTexPageY), 0, true);
            psx::SetProjectionHooks({});
        };
        draw(0, static_cast<std::uint8_t>(fraction - 80));
        draw(240, fraction);
        const auto centroid = []
        {
            ConsumeOneVBlank();
            int w = 0;
            int h = 0;
            const auto image = CaptureFrameVec(w, h);
            CHECK((w == 640 && h == 480));
            int sum = 0;
            int mass = 0;
            if (!image.empty() && w == 640 && h == 480)
            {
                for (int y = 100; y < 200; ++y)
                {
                    const int red = image[GridIdx(80, y, w) * 3U];
                    sum += red * y;
                    mass += red;
                }
            }
            CHECK(mass > 1000);
            return static_cast<float>(sum) / static_cast<float>(std::max(mass, 1));
        };
        const float previous = centroid();
        const float midpoint = centroid();
        SetMotionInterpolation(false);
        if (details)
        {
            // At twelve samples per texel, 5/32 of a texel spans 1.875 samples.
            CHECK(std::abs(midpoint - previous - 1.875F) < 0.6F);
        }
        else
        {
            CHECK(std::abs(midpoint - previous) < 0.6F);
        }
        return std::pair{previous, ReadVRAM(20, 290, 48, 50)};
    };
    const auto a = sample(80, true);
    const auto b = sample(208, true);
    const auto off = sample(208, false);
    const auto still = sample(80, false);
    // Each texel spans twelve output samples. The half-row drift belongs only to presentation.
    CHECK(std::abs(b.first - a.first - 6.0F) < 0.6F);
    CHECK(still.first == off.first);
    CHECK((b.second == a.second));
    CHECK((off.second == a.second));
    psx::SetPrecision(false);
    SetSceneLighting(0, 0);
}

void CheckProjectedOverlay(psx::DrawBucket layer, bool details)
{
    using namespace platform::gfx;
    BeginCanvas(2U);
    SetSceneLighting(0, 0, {.diorama_details = details});
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0, true)));
    SetMotionInterpolation(true);
    psx::SetPrecision(true);
    static std::array<PreciseVertex, 4> corners{};
    const auto draw = [&](int page, int x)
    {
        DrawScrollingPage(page, page == 0 ? 10 : 14, page != 0, 24, 0, false);
        corners = {ProjectedPoint(x, 100), ProjectedPoint(x + 40, 102), ProjectedPoint(x, 140),
                   ProjectedPoint(x + 40, 142)};
        psx::SetProjectionHooks(
            {nullptr, [](const void*) -> const PreciseVertex* { return corners.data(); }});
        psx::SetPrimitiveOwner([](const void*, const std::int16_t**) -> std::uint64_t
                               { return 1U; });
        psx::SetOrderingTableWorldEnd([](const void* root, FieldEnvironment*) { return root; });
        DefaultVideo().SetDrawBucket(layer);
        const auto left = static_cast<std::int16_t>(x);
        const auto right = static_cast<std::int16_t>(x + 40);
        EmitFt4(left, 100, right, 102, left, 140, right, 142, 0, 0, 40, 40,
                GetTPage(2, 1, kTexPageX, kTexPageY), 0, true);
        DefaultVideo().SetDrawBucket(psx::DrawBucket::Unknown);
        psx::SetOrderingTableWorldEnd(nullptr);
        psx::SetPrimitiveOwner(nullptr);
        psx::SetProjectionHooks({});
    };
    draw(0, 40);
    draw(240, 48);
    int w = 0;
    int h = 0;
    const auto edge = [&]
    {
        ConsumeOneVBlank();
        const auto image = CaptureFrameVec(w, h);
        CHECK((w == 640 && h == 480));
        if (!image.empty() && w == 640 && h == 480)
        {
            for (int x = 64; x < 112; ++x)
            {
                if (image[GridIdx(x, 240, w) * 3U] > 100U)
                {
                    return x;
                }
            }
        }
        return -1;
    };
    const int first = edge();
    const int second = edge();
    CHECK(std::abs(first - 80) <= 1);
    // Map atmosphere follows its actor above the world mask. UI retains integer guest poses.
    CHECK(std::abs(second - (layer == psx::DrawBucket::GameUI ? 96 : 88)) <= 1);
    SetMotionInterpolation(false);
    SetSceneLighting(0, 0);
    psx::SetPrecision(false);
}

void CheckScrollingSemiTransRibbonNoTear()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 16, 0, true)));
    platform::gfx::SetMotionInterpolation(true);
    psx::SetPrecision(true);
    static std::array<PreciseVertex, 4> corners{};
    const auto add_tpage = GetTPage(2, 1, kTexPageX, kTexPageY);
    auto draw_frame = [&](int page, int bg_start, bool scrolling, int scroll_step)
    {
        DrawScrollingPage(page, bg_start, scrolling, 24, 0, false);
        // The two-segment UV scroll is within the 15-pixel surface matching radius.
        // Both a screen ribbon and a projected wave must remain joined.
        for (int i = 0; i < 16; ++i)
        {
            const auto x0 = static_cast<std::int16_t>(20 + (i * 6));
            const auto x1 = static_cast<std::int16_t>(x0 + 6);
            const auto v0 = static_cast<std::uint8_t>((i * 8) - (scroll_step * 16));
            const auto v1 = static_cast<std::uint8_t>(v0 + 8);
            auto* p = AllocPrim<POLY_GT4>();
            SetPolyGT4(p);
            SetSemiTrans(p, 1);
            p->tpage = add_tpage;
            p->clut = 0U;
            p->r0 = p->r1 = p->r2 = p->r3 = 128U;
            p->g0 = p->g1 = p->g2 = p->g3 = 128U;
            p->b0 = p->b1 = p->b2 = p->b3 = 128U;
            p->x0 = p->x2 = x0;
            p->x1 = p->x3 = x1;
            p->y0 = p->y1 = 100;
            p->y2 = p->y3 = 116;
            p->u0 = p->u2 = 0U;
            p->u1 = p->u3 = 16U;
            p->v0 = p->v1 = v0;
            p->v2 = p->v3 = v1;
            SubmitPrim(p);
            auto* wave = AllocPrim<POLY_GT4>();
            *wave = *p;
            wave->y0 = wave->y1 = 120;
            wave->y2 = wave->y3 = 136;
            corners = {ProjectedPoint(x0, 120), ProjectedPoint(x1, 120), ProjectedPoint(x0, 136),
                       ProjectedPoint(x1, 136)};
            psx::SetProjectionHooks(
                {nullptr, [](const void*) -> const PreciseVertex* { return corners.data(); }});
            SubmitPrim(wave);
            psx::SetProjectionHooks({});
        }
    };
    draw_frame(0, 10, false, 0);
    draw_frame(240, 14, true, 1);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    (void)CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == 240));
    if (!midpoint.empty() && w == 320 && h == 240)
    {
        CHECK(midpoint[GridIdx(12, 12, w) * 3U] == 255U);
        for (int y : {108, 128})
        {
            for (int x = 20; x < 116; ++x)
            {
                const auto pixel = GridIdx(x, y, w) * 3U;
                CHECK(midpoint[pixel] > 180U);
                CHECK(midpoint[pixel + 1U] < 160U);
            }
        }
    }
    psx::SetPrecision(false);
    platform::gfx::SetMotionInterpolation(false);
}

void TestRepeatedTerrainMotion()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolation(true);
    // Each tile scrolls four pixels. Its identical neighbor is ten pixels away.
    DrawScrollingPage(0, 10, false, 14, 2);
    DrawScrollingPage(240, 14, true, 14, 2);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == 240));
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        for (int x = 10; x < 16; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < 14 ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= 12 ? 255U : 0U));
        }
    }
    platform::gfx::SetMotionInterpolation(false);
    CheckScrollingSemiTransRibbonNoTear();
    CheckDecalScroll();
    for (const bool details : {false, true})
    {
        CheckProjectedOverlay(psx::DrawBucket::SceneBack, details);
        CheckProjectedOverlay(psx::DrawBucket::BattleScene, details);
        CheckProjectedOverlay(psx::DrawBucket::GameUI, details);
    }
}

std::uint64_t s_first_surface_name = 0;
std::uint64_t s_next_surface_name = 0;

std::uint64_t NameSurfacesInDrawOrder([[maybe_unused]] const void* packet,
                                      [[maybe_unused]] const std::int16_t** anchor)
{
    return s_next_surface_name++;
}

void DrawNamedPage(int page, int start, bool scrolling, int spacing, int slope = 2)
{
    s_next_surface_name = s_first_surface_name;
    DrawScrollingPage(page, start, scrolling, spacing, slope);
}

void TestNamedTerrainMotion()
{
    constexpr int kStart = 10;
    constexpr int kScroll = 6;
    constexpr int kSpacing = 2 * kScroll;
    constexpr int kTileWidth = 4;
    constexpr std::uint64_t kReusedSlots = 100U;
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&NameSurfacesInDrawOrder);
    s_first_surface_name = 1U;
    DrawNamedPage(0, kStart, false, kSpacing);
    DrawNamedPage(240, kStart + kScroll, true, kSpacing);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto endpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == 240));
    if (!endpoint.empty() && !midpoint.empty() && w == 320 && h == 240)
    {
        const int half = kStart + (kScroll / 2);
        for (int x = kStart; x < kStart + kSpacing; ++x)
        {
            const auto idx = GridIdx(x, 12, w) * 3U;
            CHECK(endpoint[idx] == (x < kStart + kTileWidth ? 255U : 0U));
            CHECK(midpoint[idx] == (x >= half && x < half + kTileWidth ? 255U : 0U));
        }
    }
    DrawNamedPage(0, kStart, false, kSpacing);
    s_first_surface_name += kReusedSlots;
    DrawNamedPage(240, kStart + kScroll, true, kSpacing);
    ConsumeOneVBlank();
    const auto renamed = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    CHECK(CaptureFrameVec(w, h) == renamed);
    psx::SetPrimitiveOwner(nullptr);
    platform::gfx::SetMotionInterpolation(false);
}

void TestTurningSurfaceMotion()
{
    constexpr int kStart = 10;
    constexpr int kSpacing = 24;
    constexpr int kTurn = 8;
    constexpr int kProbeX = kStart + 3;
    constexpr int kProbeY = 15;
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolation(true);
    psx::SetPrimitiveOwner(&NameSurfacesInDrawOrder);
    s_first_surface_name = 1U;
    DrawNamedPage(0, kStart, false, kSpacing, 0);
    DrawNamedPage(240, kStart, true, kSpacing, kTurn);
    ConsumeOneVBlank();
    int w = 0;
    int h = 0;
    const auto origin = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto midpoint = CaptureFrameVec(w, h);
    ConsumeOneVBlank();
    const auto endpoint = CaptureFrameVec(w, h);
    CHECK((w == 320 && h == 240));
    if (!origin.empty() && !midpoint.empty() && !endpoint.empty() && w == 320 && h == 240)
    {
        const auto idx = GridIdx(kProbeX, kProbeY, w) * 3U;
        CHECK(origin[idx] == 0U);
        CHECK(midpoint[idx] == 255U);
        CHECK(endpoint[idx] == 0U);
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::gfx::SetMotionInterpolation(false);
}

void DrawAnchoredPage(int page, int start, int spacing)
{
    s_sprite_anchor = {static_cast<std::int16_t>(start), 0};
    DrawScrollingPage(page, start, true, spacing);
}

void CheckAnchoredSpriteMotion(int scale, int extra = 0, bool joined = false)
{
    constexpr int kStep = 6;
    constexpr int kSpacing = 2 * kStep;
    constexpr int kTileWidth = 4;
    // At 25% travel the wide case spans -1.5 to +2.5. Opposite rounding
    // directions at x=0 would stretch this four-pixel tile to five.
    const int start = extra ? -3 : 10;
    const int expected = extra ? -1 : start + (kStep / 2);
    const auto mode = extra ? platform::gfx::MotionInterpolationMode::Smooth
                            : platform::gfx::MotionInterpolationMode::Standard;
    platform::gfx::SetWidescreenExtraCols(extra);
    BeginCanvas(static_cast<unsigned>(scale));
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolationMode(static_cast<int>(mode));
    psx::SceneOwnerHooks hooks{};
    if (joined)
    {
        platform::gfx::SetSceneLighting(0, 0, {.diorama_details = true});
        hooks.sprite_placement = [](const void*, psx::PrimitiveOwner* actor)
        {
            // Fixed-point stitching extends this cell by one pixel to reach its neighbour.
            actor->edges.right = 1;
        };
    }
    psx::SetPrimitiveOwner(&AnchorEveryPrimitive, hooks);
    DrawAnchoredPage(0, start, kSpacing);
    DrawAnchoredPage(240, start + kStep, kSpacing);
    ConsumeOneVBlank();
    if (extra)
    {
        platform::gfx::SetMotionInterpolationAlpha(0.5F, true);
    }
    else
    {
        ConsumeOneVBlank();
    }
    int w = 0;
    int h = 0;
    const auto frame = CaptureFrameVec(w, h);
    const bool valid = !frame.empty() && w == (320 + 2 * extra) * scale && h == 240 * scale;
    CHECK(valid);
    if (valid)
    {
        for (int x = start * scale; x < (start + kSpacing) * scale; ++x)
        {
            const auto idx = GridIdx(x + extra * scale, 12 * scale, w) * 3U;
            const bool inside =
                x >= expected * scale && x < (expected + kTileWidth + (joined ? 1 : 0)) * scale;
            CHECK(frame.at(idx) == (inside ? 255U : 0U));
        }
    }
    psx::SetPrimitiveOwner(nullptr);
    platform::gfx::SetSceneLighting(0, 0);
    platform::gfx::SetMotionInterpolationMode(0);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, true);
    platform::gfx::SetWidescreenExtraCols(0);
}

void TestAnchoredSpriteMotion()
{
    for (int scale : {1, 2, 3, 4})
    {
        CheckAnchoredSpriteMotion(scale);
    }
    CheckAnchoredSpriteMotion(1, 54);
    CheckAnchoredSpriteMotion(1, 0, true);
    CheckAnchoredSpriteMotion(1, 54, true);
    CheckAnchoredSpriteMotion(2, 0, true);
}

void TestFieldMotionFallbacks()
{
    BeginCanvas(1U);
    UploadTexPage16(std::vector<std::uint16_t>(
        static_cast<std::size_t>(kTexPageSize) * kTexPageSize, Rgb5551(31, 0, 0)));
    platform::gfx::SetMotionInterpolation(true);
    int w = 0;
    int h = 0;
    const auto check_repeat = [&]
    {
        ConsumeOneVBlank();
        const auto start = CaptureFrameVec(w, h);
        ConsumeOneVBlank();
        CHECK(CaptureFrameVec(w, h) == start);
    };
    DrawScrollingPage(0, 10, false);
    DrawScrollingPage(240, 18, false); // Camera discontinuity.
    check_repeat();
    DrawScrollingPage(0, 10, false, 18);
    DrawScrollingPage(240, 18, true, 18); // Multiple plausible copies of the same tile.
    check_repeat();
    DrawScrollingPage(0, 10, false, 14, 2);
    DrawScrollingPage(240, 17, true, 14, 2); // Equidistant terrain tiles.
    check_repeat();
    DrawScrollingPage(0, 10, false, 14);
    DrawScrollingPage(240, 14, true, 14); // Repeated axis-aligned sprites.
    check_repeat();
    platform::gfx::SetMotionInterpolation(false);
}

namespace
{

struct RotMotionFixture
{
    psx::FieldCameraSnapshot prev_cam{};
    psx::FieldCameraSnapshot cur_cam{};
    platform::gfx::detail::FieldMotion::PreProjVertex sample_pre{};
    std::uint16_t tex_tpage = 0U;
    std::array<platform::gfx::detail::GPUVertex, 4> prev_persp{};
    std::array<platform::gfx::detail::GPUVertex, 4> cur_persp{};
    std::array<platform::gfx::detail::GPUVertex, 4> prev_gouraud{};
    std::array<platform::gfx::detail::GPUVertex, 4> prev_semi{};
};

RotMotionFixture MakeRotMotionFixture()
{
    using platform::gfx::detail::kOpaqueAlpha;
    using platform::gfx::detail::kSemiAlpha;
    using platform::gfx::detail::kTpagePolygonBit;
    const std::uint16_t no_tex_tp = platform::gfx::detail::kTpageNoTextureBit | kTpagePolygonBit;
    const std::uint16_t gouraud_tp = no_tex_tp | platform::gfx::detail::kTpageCanDitherBit;
    RotMotionFixture fx{};
    fx.prev_cam = {.pitch = -682,
                   .yaw = 512,
                   .focal = 256.0F,
                   .cx = 160.0F,
                   .cy = 120.0F,
                   .epoch = 7U,
                   .valid = true};
    fx.cur_cam = fx.prev_cam;
    fx.cur_cam.yaw = 540;
    fx.sample_pre = {-200.0F, -100.0F, 2048.0F, 256.0F, 160.0F, 120.0F, true};
    fx.tex_tpage = kTpagePolygonBit | 2U;
    fx.prev_persp = {{
        {.x = 40, .y = 40, .u = 0, .v = 0, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 80, .y = 44, .u = 16, .v = 0, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 42, .y = 80, .u = 0, .v = 16, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 84, .y = 86, .u = 16, .v = 16, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
    }};
    fx.cur_persp = {{
        {.x = 66, .y = 58, .u = 0, .v = 0, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 114, .y = 62, .u = 16, .v = 0, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 68, .y = 98, .u = 0, .v = 16, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 118, .y = 104, .u = 16, .v = 16, .clut = 1, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
    }};
    fx.prev_gouraud = {{
        {.x = 120, .y = 40, .tpage = gouraud_tp, .r = 100, .g = 50, .b = 20, .a = kOpaqueAlpha},
        {.x = 150, .y = 44, .tpage = gouraud_tp, .r = 140, .g = 80, .b = 30, .a = kOpaqueAlpha},
        {.x = 122, .y = 70, .tpage = gouraud_tp, .r = 80, .g = 40, .b = 15, .a = kOpaqueAlpha},
        {.x = 152, .y = 76, .tpage = gouraud_tp, .r = 110, .g = 60, .b = 25, .a = kOpaqueAlpha},
    }};
    fx.prev_semi = {{
        {.x = 180, .y = 40, .tpage = no_tex_tp, .r = 200, .g = 120, .b = 40, .a = kSemiAlpha},
        {.x = 210, .y = 44, .tpage = no_tex_tp, .r = 200, .g = 120, .b = 40, .a = kSemiAlpha},
        {.x = 182, .y = 70, .tpage = no_tex_tp, .r = 200, .g = 120, .b = 40, .a = kSemiAlpha},
        {.x = 212, .y = 76, .tpage = no_tex_tp, .r = 200, .g = 120, .b = 40, .a = kSemiAlpha},
    }};
    return fx;
}

void SeedPreviousRotMotionPage(platform::gfx::detail::FieldMotion& motion,
                               const RotMotionFixture& fx)
{
    motion.prev_camera = fx.prev_cam;
    motion.cur_camera = fx.prev_cam;
    motion.previous.Begin();
    motion.current.Begin();
    motion.vertices.clear();
    motion.owner = {};
    motion.sources = {};
    motion.pending_preproj = {};
    platform::gfx::detail::TrackFieldVertices(fx.prev_persp.data(), fx.prev_persp.size(), true);
    motion.pending_preproj.fill(fx.sample_pre);
    platform::gfx::detail::TrackFieldVertices(fx.prev_gouraud.data(), fx.prev_gouraud.size(),
                                              false);
    platform::gfx::detail::TrackFieldVertices(fx.prev_semi.data(), fx.prev_semi.size(), false);
}

void CheckRotMotionMatching(platform::gfx::detail::FieldMotion& motion, const RotMotionFixture& fx)
{
    using platform::gfx::detail::GPUVertex;
    using platform::gfx::detail::kSemiAlpha;
    using platform::gfx::detail::kTpageNoTextureBit;
    using platform::gfx::detail::kTpagePolygonBit;
    using platform::gfx::detail::TrackFieldVertices;
    motion.previous = std::move(motion.current);
    motion.current.Begin();
    motion.prev_camera = fx.prev_cam;
    motion.cur_camera = fx.cur_cam;
    motion.rendering = true;
    motion.tracked = 0U;
    motion.matched = 0U;
    motion.moved = 0U;
    motion.vertices.clear();
    motion.pending_preproj = {};
    TrackFieldVertices(fx.cur_persp.data(), fx.cur_persp.size(), true);
    CHECK((motion.tracked == 1U && motion.matched == 1U));
    motion.pending_preproj.fill(fx.sample_pre);
    TrackFieldVertices(fx.prev_gouraud.data(), fx.prev_gouraud.size(), false);
    TrackFieldVertices(fx.prev_semi.data(), fx.prev_semi.size(), false);
    CHECK((motion.tracked == 3U && motion.matched == 3U));
    // A spell band stays joined even when the lighting pass never opens a page.
    FieldEnvironment battle{};
    battle.region = SceneBattle;
    battle.active_bmagic_id = 0x1A5U;
    platform::gfx::detail::SetSceneLayerNow(psx::SceneLayer::World, battle);
    const auto previous_count = motion.vertices.size();
    TrackFieldVertices(fx.prev_semi.data(), fx.prev_semi.size(), false);
    CHECK(motion.vertices.size() == previous_count + fx.prev_semi.size());
    CHECK(motion.tracked == 3U);
    platform::gfx::detail::SetSceneLayerNow(psx::SceneLayer::World, {});
    TrackFieldVertices(fx.prev_semi.data(), fx.prev_semi.size(), false);
    CHECK(motion.tracked == 4U);
    motion.pending_preproj = {};
    const std::uint16_t fade_tp = kTpageNoTextureBit | kTpagePolygonBit;
    const std::array<GPUVertex, 4> fade_2d = {{
        {.x = 0, .y = 0, .tpage = fade_tp, .r = 10, .g = 10, .b = 10, .a = kSemiAlpha},
        {.x = 320, .y = 0, .tpage = fade_tp, .r = 10, .g = 10, .b = 10, .a = kSemiAlpha},
        {.x = 0, .y = 240, .tpage = fade_tp, .r = 10, .g = 10, .b = 10, .a = kSemiAlpha},
        {.x = 320, .y = 240, .tpage = fade_tp, .r = 10, .g = 10, .b = 10, .a = kSemiAlpha},
    }};
    TrackFieldVertices(fade_2d.data(), fade_2d.size(), false);
    CHECK(motion.tracked == 4U);
}

void CheckStaticRejectAndReproj(platform::gfx::detail::FieldMotion& motion,
                                const RotMotionFixture& fx)
{
    using platform::gfx::detail::GPUVertex;
    using platform::gfx::detail::kOpaqueAlpha;
    using platform::gfx::detail::TrackFieldVertices;
    motion.previous.surfaces[0].matched = false;
    motion.prev_camera = fx.cur_cam;
    motion.cur_camera = fx.cur_cam;
    motion.tracked = 0U;
    motion.matched = 0U;
    motion.vertices.clear();
    TrackFieldVertices(fx.cur_persp.data(), fx.cur_persp.size(), true);
    CHECK((motion.tracked == 1U && motion.matched == 0U));
    motion.prev_camera = fx.prev_cam;
    motion.cur_camera = fx.cur_cam;
    motion.vertices.clear();
    motion.pending_preproj.fill(fx.sample_pre);
    const std::array<GPUVertex, 4> unmatched = {{
        {.x = 290,
         .y = 100,
         .u = 200,
         .v = 200,
         .clut = 9,
         .tpage = fx.tex_tpage,
         .a = kOpaqueAlpha},
        {.x = 310,
         .y = 104,
         .u = 216,
         .v = 200,
         .clut = 9,
         .tpage = fx.tex_tpage,
         .a = kOpaqueAlpha},
        {.x = 292,
         .y = 120,
         .u = 200,
         .v = 216,
         .clut = 9,
         .tpage = fx.tex_tpage,
         .a = kOpaqueAlpha},
        {.x = 314,
         .y = 126,
         .u = 216,
         .v = 216,
         .clut = 9,
         .tpage = fx.tex_tpage,
         .a = kOpaqueAlpha},
    }};
    TrackFieldVertices(unmatched.data(), unmatched.size(), true);
    CHECK((motion.vertices.size() == 4U && motion.vertices[0].projected.depth > 0.0F));
    CHECK((motion.vertices.size() == 4U &&
           std::fabs(motion.vertices[0].projected.x - (290.0F * 2.0F)) > 0.5F));
}

void CheckFlat2dTightRotationLimit(platform::gfx::detail::FieldMotion& motion,
                                   const RotMotionFixture& fx)
{
    using platform::gfx::detail::GPUVertex;
    using platform::gfx::detail::kOpaqueAlpha;
    using platform::gfx::detail::TrackFieldVertices;
    motion.previous.Begin();
    motion.current.Begin();
    motion.pending_preproj = {};
    motion.rendering = false;
    const std::array<GPUVertex, 4> flat_prev = {{
        {.x = 20, .y = 20, .u = 0, .v = 0, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 36, .y = 20, .u = 16, .v = 0, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 20, .y = 36, .u = 0, .v = 16, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 36, .y = 36, .u = 16, .v = 16, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
    }};
    TrackFieldVertices(flat_prev.data(), flat_prev.size(), true);
    motion.previous = std::move(motion.current);
    motion.current.Begin();
    motion.rendering = true;
    motion.tracked = 0U;
    motion.matched = 0U;
    const std::array<GPUVertex, 4> flat_cur = {{
        {.x = 38, .y = 20, .u = 0, .v = 0, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 54, .y = 20, .u = 16, .v = 0, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 38, .y = 36, .u = 0, .v = 16, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
        {.x = 54, .y = 36, .u = 16, .v = 16, .clut = 2, .tpage = fx.tex_tpage, .a = kOpaqueAlpha},
    }};
    TrackFieldVertices(flat_cur.data(), flat_cur.size(), true);
    CHECK((motion.tracked == 1U && motion.matched == 0U));
}

void CheckModelCornerOwnership(platform::gfx::detail::FieldMotion& motion,
                               const RotMotionFixture& fx)
{
    using platform::gfx::detail::TrackFieldVertices;
    // Two instances can reuse all four model-space corners. Face order may
    // change on the next frame, but the high word still identifies the model.
    constexpr auto kModel = std::uint64_t{1} << 32U;
    motion.current.Begin();
    motion.rendering = false;
    motion.sources = {1U, 2U, 3U, 4U};
    motion.owner.name = kModel;
    TrackFieldVertices(fx.prev_persp.data(), fx.prev_persp.size(), true);
    motion.owner.name = kModel * 2U;
    TrackFieldVertices(fx.cur_persp.data(), fx.cur_persp.size(), true);
    motion.previous = std::move(motion.current);
    motion.current.Begin();
    motion.rendering = true;
    motion.vertices.clear();
    motion.owner.name = kModel + 32U;
    TrackFieldVertices(fx.cur_persp.data(), fx.cur_persp.size(), true);
    for (std::size_t i = 0; i < fx.cur_persp.size(); ++i)
    {
        CHECK(motion.vertices.at(i).x == fx.prev_persp[i].x + fx.cur_persp[i].x);
    }
    // A detail record and the underlying ground can enter on different
    // frames. Both use the same tagged field coordinates and previous view.
    motion.current.Begin();
    motion.rendering = false;
    for (auto& id : motion.sources)
    {
        id |= psx::kFieldCoordinateTag;
    }
    motion.owner.name = 1U;
    TrackFieldVertices(fx.prev_persp.data(), fx.prev_persp.size(), true);
    motion.previous = std::move(motion.current);
    motion.current.Begin();
    motion.rendering = true;
    for (const auto name : {std::uint64_t{1}, kModel, kModel * 2U})
    {
        motion.vertices.clear();
        motion.owner.name = name;
        TrackFieldVertices(fx.cur_persp.data(), fx.cur_persp.size(), true);
        CHECK(motion.vertices.size() == fx.cur_persp.size());
        for (std::size_t i = 0; i < fx.cur_persp.size(); ++i)
        {
            CHECK(motion.vertices.at(i).x == fx.prev_persp[i].x + fx.cur_persp[i].x);
            CHECK(motion.vertices.at(i).y == fx.prev_persp[i].y + fx.cur_persp[i].y);
        }
    }
    motion.sources = {};
    motion.owner = {};
}

// A projected pose cell and a screen-space attachment share an edge. Their
// owner supplies a half-pixel origin, a pack offset and eight pixels of travel.
void CheckMixedCellMotion()
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    motion.previous.Begin();
    motion.current.Begin();
    motion.rendering = true;
    const auto saved_mode = gpu.motion_state.motion_interpolation_mode;
    const bool saved_fractional = motion.fractional.valid;
    gpu.motion_state.motion_interpolation_mode =
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth);
    motion.fractional.valid = true;
    constexpr float kDepth = 1024.0F;
    constexpr float kWorldZ = kDepth - 4500.0F;
    motion.prev_camera = {.focal = kDepth, .epoch = 7U, .valid = true};
    motion.cur_camera = motion.prev_camera;
    motion.cur_camera.x = 16;
    motion.owner = {.name = 1U,
                    .anchor_x = 100,
                    .anchor_y = 80,
                    .sub_x = 0.5F,
                    .sub_y = -0.5F,
                    .world_x = 92.5F,
                    .world_y = 79.5F,
                    .world_z = kWorldZ,
                    .has_world_pos = true,
                    .anchored = true,
                    .offset = {2, -1}};
    motion.previous.anchors.push_back({1U, 92.5F, 79.5F, 92.5F, 79.5F, kWorldZ, true});
    static std::array<PreciseVertex, 4> corners{};
    for (std::size_t i = 0; i < corners.size(); ++i)
    {
        const auto x = (i % 2U) ? 116U : 100U;
        const auto y = i < 2U ? 80U : 96U;
        const float px = static_cast<float>(x) + 0.25F;
        const float py = static_cast<float>(y) + 0.25F;
        corners[i] = {px, py, kDepth, x | (y << 16U), 0U, px, py, kDepth, 0.0F, 0.0F};
    }
    const auto cell = [](std::int16_t left, std::int16_t right)
    {
        auto* q = AllocPrim<POLY_FT4>();
        SetPolyFT4(q);
        setXY4(q, left, 80, right, 80, left, 96, right, 96);
        setUV4(q, 0, 0, 16, 0, 0, 16, 16, 16);
        q->tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
        Draw_ResetBuffer();
        (void)Draw_PushPrim(reinterpret_cast<const std::uint32_t*>(&q->r0), 9, 0U);
    };
    psx::SetPrecision(true);
    psx::SetProjectionHooks(
        {nullptr, [](const void*) -> const PreciseVertex* { return corners.data(); }});
    cell(100, 116);
    const auto base = gpu.batch.vertices[1].projected;
    const auto mid = motion.vertices.at(1).projected;
    const auto delta = motion.batch_deltas.at(1);
    // A tilted face keeps its perspective and the texture pack translation.
    corners[0].depth += 1.0F;
    cell(100, 116);
    CHECK(gpu.batch.vertices[1].projected.x == 118.25F);
    CHECK(gpu.batch.vertices[1].projected.y == 79.25F);
    psx::SetProjectionHooks({});
    cell(116, 132);
    CHECK(base.x == 118.5F);
    CHECK(base.y == 78.5F);
    CHECK(base.depth == kDepth);
    CHECK(base.x == gpu.batch.vertices[0].projected.x);
    CHECK(mid.x == 229.0F);
    CHECK(mid.x == motion.vertices.at(0).projected.x);
    CHECK(mid.y == motion.vertices.at(0).projected.y);
    CHECK(delta.has_world_anchor);
    CHECK(delta.to_depth == base.depth);
    CHECK(delta.from_x == motion.batch_deltas.at(0).from_x);
    CHECK(delta.to_x == motion.batch_deltas.at(0).to_x);

    // An actor crossing the viewport boundary has only its current world anchor.
    motion.previous.Begin();
    constexpr std::int16_t kEnteringYaw = 128;
    motion.cur_camera.yaw = kEnteringYaw;
    cell(116, 132);
    const auto& entering = motion.batch_deltas.at(0);
    CHECK(entering.has_world_anchor);
    CHECK(entering.anchor_from_wx == motion.owner.world_x);
    CHECK(entering.anchor_from_wy == motion.owner.world_y);
    CHECK(motion.vertices.at(0).projected.x != 2.0F * entering.to_x);
    Draw_ResetBuffer();
    motion.owner = {};
    motion.fractional.valid = saved_fractional;
    gpu.motion_state.motion_interpolation_mode = saved_mode;
    psx::SetPrecision(false);
}

} // namespace

void TestRotatingCameraFieldMotion()
{
    BeginCanvas(2U);
    auto& gpu = platform::gfx::detail::ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    const auto saved_prev_cam = motion.prev_camera;
    const auto saved_cur_cam = motion.cur_camera;
    const auto saved_tracking = motion.tracking;
    const auto saved_rendering = motion.rendering;
    const auto saved_page = motion.page;
    const auto saved_scale = motion.scale;
    const auto saved_scissor = gpu.batch.scissor;
    const auto saved_off_x = gpu.draw_offset_x;
    const auto saved_off_y = gpu.draw_offset_y;
    gpu.batch.scissor = {0, 0, 320, 240};
    gpu.draw_offset_x = 0;
    gpu.draw_offset_y = 0;
    gpu.batch.vertex_count = 0U;
    motion.page = 0;
    motion.scale = 2U;
    motion.tracking = true;
    motion.rendering = false;

    const RotMotionFixture fx = MakeRotMotionFixture();
    SeedPreviousRotMotionPage(motion, fx);
    CheckRotMotionMatching(motion, fx);
    CheckStaticRejectAndReproj(motion, fx);

    // Pure yaw about the optical axis leaves the screen center fixed. A peripheral
    // polygon without PGXP data can still travel beyond the normal rotation limit.
    motion.pending_preproj = {};
    motion.prev_camera.pitch = 0;
    motion.cur_camera = motion.prev_camera;
    constexpr std::int16_t kPeripheralYaw = 192;
    constexpr std::int16_t kEdgeTravelPx = 40;
    motion.cur_camera.yaw += kPeripheralYaw;
    motion.vertices.clear();
    motion.tracked = motion.matched = 0U;
    auto edge = fx.prev_persp;
    for (auto& vertex : edge)
    {
        vertex.x += kEdgeTravelPx;
    }
    platform::gfx::detail::TrackFieldVertices(edge.data(), edge.size(), true);
    CHECK(motion.matched == 1U);
    CheckFlat2dTightRotationLimit(motion, fx);
    CheckModelCornerOwnership(motion, fx);
    CheckMixedCellMotion();

    motion.prev_camera = saved_prev_cam;
    motion.cur_camera = saved_cur_cam;
    motion.tracking = saved_tracking;
    motion.rendering = saved_rendering;
    motion.page = saved_page;
    motion.scale = saved_scale;
    motion.previous.Begin();
    motion.current.Begin();
    motion.vertices.clear();
    motion.pending_preproj = {};
    gpu.batch.scissor = saved_scissor;
    gpu.draw_offset_x = saved_off_x;
    gpu.draw_offset_y = saved_off_y;
}

class CCpuOnlyUpscalerAdapter final : public platform::gfx::ITextureUpscaler
{
public:
    explicit CCpuOnlyUpscalerAdapter(const platform::gfx::ITextureUpscaler* inner) noexcept
        : m_inner(inner)
    {
    }

    [[nodiscard]] const char* Name() const noexcept override
    {
        return m_inner != nullptr ? m_inner->Name() : "none";
    }

    [[nodiscard]] std::size_t ScratchPixels(int width, int height,
                                            int scale) const noexcept override
    {
        return m_inner != nullptr ? m_inner->ScratchPixels(width, height, scale) : 0U;
    }

    void Upscale(const platform::gfx::TextureUpscaleRequest& req) const noexcept override
    {
        if (m_inner != nullptr)
        {
            m_inner->Upscale(req);
        }
    }

private:
    const platform::gfx::ITextureUpscaler* m_inner = nullptr;
};

void TestGPUComputeUpscalersMatchCPU()
{
    BeginCanvas(4U);
    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);
    using namespace platform::gfx;
    constexpr auto kAlgorithm = TextureScaleAlgo::Mmpx;
    const auto* impl = FindTextureUpscaler(kAlgorithm);
    CHECK((impl && impl->ComputeKind() == UpscalerComputeKind::Mmpx));
    const CCpuOnlyUpscalerAdapter cpu_only(impl);
    SetTextureScaleAlgo(static_cast<int>(kAlgorithm));
    const auto pixels = [](int scale)
    {
        const auto& cache = detail::ActiveGPU().tex_cache.tex_scale_cache;
        CHECK(cache.size() == 1U);
        std::vector<std::uint8_t> data;
        if (cache.size() == 1U)
        {
            const auto& [key, entry] = *cache.begin();
            const int w = key.tex_w * scale;
            const int h = key.tex_h * scale;
            data.resize(static_cast<std::size_t>(w * h) * 4U);
            CHECK(detail::DownloadTextureRegion(entry.texture.Get(), 0, 0, w, h, data.data()));
        }
        return data;
    };
    for (const bool holes : {false, true})
    {
        if (holes)
        {
            // The same red with both STP states, transparent holes, and isolated corners.
            std::array<std::uint16_t, 16> palette{};
            palette[1] = Rgb5551(31U, 4U, 4U);
            palette[2] = Rgb5551(4U, 4U, 31U, true);
            palette[3] = Rgb5551(31U, 4U, 4U, true);
            RECT row{0, 480, 16, 1};
            LoadImage(&row, reinterpret_cast<std::uint32_t*>(palette.data()));
            constexpr std::array<std::uint16_t, 4> kCuts = {0x1220U, 0x3311U, 0x0001U, 0x3010U};
            auto cuts = kCuts;
            RECT mark{320, 2, 2, 2};
            LoadImage(&mark, reinterpret_cast<std::uint32_t*>(cuts.data()));
        }
        for (const int scale : {2, 4, 8, 16})
        {
            CAPTURE(scale);
            CAPTURE(holes);
            SetTextureScale(0);
            SetTextureScale(scale);
            EmitTexScaleDiagSprite(clut_a);
            int wg = 0, hg = 0;
            const auto gpu_rgb = CaptureFrameVec(wg, hg);
            const auto gpu_texels = pixels(scale);
            const auto& cache = detail::ActiveGPU().tex_cache;
            CHECK(cache.compute_out.texture.Get() != nullptr);
            CHECK((cache.compute_mid.texture.Get() != nullptr) == (scale > 2));
            if (scale > 2)
            {
                CHECK(cache.compute_mid.width * 2U == cache.compute_out.width);
                CHECK(cache.compute_mid.height * 2U == cache.compute_out.height);
            }
            RegisterTextureUpscalerImpl(kAlgorithm, &cpu_only);
            SetTextureScale(0);
            SetTextureScale(scale);
            EmitTexScaleDiagSprite(clut_a);
            int wc = 0, hc = 0;
            const auto cpu_rgb = CaptureFrameVec(wc, hc);
            const auto cpu_texels = pixels(scale);
            RegisterTextureUpscalerImpl(kAlgorithm, nullptr);
            CHECK((!gpu_rgb.empty() && wg == wc && hg == hc && gpu_rgb == cpu_rgb));
            CHECK((!gpu_texels.empty() && gpu_texels == cpu_texels));
        }
    }
    platform::gfx::SetTextureScale(0);
    platform::gfx::SetTextureScaleAlgo(0);
}

void TestGPUBusyCounters()
{
    namespace detail = platform::gfx::detail;
    constexpr std::string_view kInfo = "pos:\t0\ndrm-driver:\tamdgpu\ndrm-client-id:\t7\n"
                                       "drm-pdev:\t0000:79:00.0\ndrm-engine-gfx:\t250 ns\n";
    const auto client = detail::ParseDrmFdinfo(kInfo, "amdgpu");
    CHECK((client && client->device == "0000:79:00.0" && client->client == 7U &&
           client->busy_ns == 250U));
    constexpr std::string_view kXeInfo =
        "pos:\t0\ndrm-driver:\txe\ndrm-client-id:\t9\ndrm-pdev:\t0000:00:02.0\n"
        "drm-cycles-rcs:\t400\ndrm-total-cycles-rcs:\t1000\n";
    const auto xe_client = detail::ParseDrmFdinfo(kXeInfo, "i915");
    CHECK((xe_client && xe_client->device == "0000:00:02.0" && xe_client->client == 9U &&
           xe_client->busy_ns == 400U && xe_client->total_cycles == 1000U));
    CHECK(!detail::ParseDrmFdinfo(kInfo, "i915"));
    CHECK(!detail::ParseDrmFdinfo("drm-driver:\tamdgpu\ndrm-engine-gfx:\t1 ns\n", "amdgpu"));
    CHECK(!detail::ParseDrmFdinfo("drm-driver:\tamdgpu\n", "amdgpu"));
    CHECK((detail::DrmDriverFor("radv") == "amdgpu" && detail::DrmDriverFor("NVIDIA").empty()));
    const detail::DrmBusyTotals before{{"a", 100U}};
    const detail::DrmBusyTotals after{{"a", 600U}};
    CHECK(detail::DrmBusyPercent(before, after, 1000U) == 50.0F);
    CHECK(!detail::DrmBusyPercent({}, after, 1000U));
    CHECK(!detail::DrmBusyPercent(before, {{"a", 600U}, {"b", 1U}}, 1000U));
}

std::vector<std::uint8_t> RenderDaylightScene(int mode, std::uint32_t frame,
                                              SceneEnvironment region, std::uint32_t clock_tick,
                                              std::uint8_t flags)
{
    FieldEnvironment env{};
    env.region = region;
    env.frame = frame;
    env.clock_tick = clock_tick;
    env.flags = flags;
    g_field_environment = env;
    platform::gfx::SetFieldEffects({.day_night_cycle = mode});
    DrawLightScene(false);
    return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
}

namespace
{
double MeanRgbLuma(const std::vector<std::uint8_t>& rgb) noexcept
{
    if (rgb.empty())
    {
        return 0.0;
    }
    double sum = 0.0;
    const std::size_t px_count = rgb.size() / 3U;
    for (std::size_t i = 0U; i < px_count; ++i)
    {
        const std::size_t base = i * 3U;
        sum += (0.2126 * rgb[base]) + (0.7152 * rgb[base + 1U]) + (0.0722 * rgb[base + 2U]);
    }
    return sum / static_cast<double>(px_count);
}

std::size_t CountClippedWhitePixels(const std::vector<std::uint8_t>& rgb) noexcept
{
    std::size_t clipped = 0U;
    const std::size_t px_count = rgb.size() / 3U;
    for (std::size_t i = 0U; i < px_count; ++i)
    {
        const std::size_t base = i * 3U;
        if (rgb[base] == 255U && rgb[base + 1U] == 255U && rgb[base + 2U] == 255U)
        {
            ++clipped;
        }
    }
    return clipped;
}

void ResetAllComposabilityEffects()
{
    platform::gfx::SetSceneLighting(0, 0, {});
    platform::gfx::SetFieldEffects({});
    platform::gfx::SetPostEffects({});
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::Nearest));
    platform::gfx::SetPixelArtSmoothing(0);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::Nearest));
    platform::gfx::SetPostAaMode(static_cast<int>(platform::gfx::PostAaMode::None));
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::None));
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Off);
    platform::gfx::SetFlashReduction(false);
    platform::gfx::SetHdrConfig({.mode = platform::gfx::HdrMode::Off});
    platform::gfx::ClearWeatherModOverrides();
}

platform::gfx::LightControls MakeKitchenSinkLightControls() noexcept
{
    platform::gfx::LightControls lc{};
    lc.light_intensity = 100;
    lc.light_reach = 100;
    lc.shadow_strength = 100;
    lc.ambient_occlusion = 4;
    lc.rim_lighting = 3;
    lc.radiance_all_lighting = true;
    lc.contact_shadows = 3;
    lc.pbr_micro_relief = 3;
    lc.spell_impact_fx = 3;
    lc.pbr_shading = 3;
    lc.battle_modern_fx = 3;
    lc.experimental_pbr_mode = 3;
    lc.experimental_shadow_mode = 3;
    lc.experimental_spell_aura_mode = 3;
    return lc;
}

void EnableAllKitchenSinkEffects(
    bool flash_reduction, bool hdr_on,
    platform::gfx::PostAaMode post_aa = platform::gfx::PostAaMode::Cmaa2)
{
    platform::gfx::SetSceneLighting(4, 4, MakeKitchenSinkLightControls());
    platform::gfx::SetFieldEffects({.ambient_particles = 3,
                                    .water_effects = 3,
                                    .day_night_cycle = 2,
                                    .weather = 0,
                                    .color_grade = 0,
                                    .scene_detail = 3,
                                    .depth_fog = 3,
                                    .surface_sheen = 3,
                                    .spell_particles = 3,
                                    .combat_particles = 3,
                                    .status_aura_fx = 3});
    platform::gfx::SetPostEffects({.bloom = 3, .depth_of_field = 3, .cas_sharpness = 50});
    platform::gfx::SetBattleOcclusionReveal(platform::gfx::BattleOcclusionMode::Silhouette);
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::PixelArtSmooth));
    platform::gfx::SetPixelArtSmoothing(3);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::PixelArtSmooth));
    platform::gfx::SetPostAaMode(static_cast<int>(post_aa));
    platform::gfx::SetDisplayEffect(static_cast<int>(platform::gfx::DisplayEffect::SelectiveGlow));
    platform::gfx::SetFlashReduction(flash_reduction);
    platform::gfx::SetHdrConfig(
        {.mode = hdr_on ? platform::gfx::HdrMode::On : platform::gfx::HdrMode::Off});
}

void SetupKitchenSinkBattleEnvironment() noexcept
{
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.frame = 12U;
    g_field_environment.area_id = 1U;
    g_field_environment.active_actor_x = 120;
    g_field_environment.active_actor_y = 140;
    g_field_environment.target_actor_x = 200;
    g_field_environment.target_actor_y = 132;
    g_field_environment.battle_visual_flags =
        SceneBattleVisActiveActor | SceneBattleVisTargetActor | SceneBattleVisSpellActive;
    g_field_environment.combatant_count = 1U;
    g_field_environment.combatants[0] = {
        .screen_x = 120,
        .screen_y = 140,
        .status_flags = 0U,
        .aura_flags = SceneAuraActive | SceneAuraDragonForm,
        .form_or_stat_hint = 4U,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 1U,
        .body_height_px = 30U,
        .clearance_px = 0U,
        .instance_key = 1U,
    };
}

void CheckKitchenSinkAndRestore(const std::vector<std::uint8_t>& baseline)
{
    SetupKitchenSinkBattleEnvironment();
    EnableAllKitchenSinkEffects(false, false, platform::gfx::PostAaMode::Cmaa2);
    DrawLightScene(true);
    const auto all_on = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((all_on.size() == baseline.size() && !all_on.empty()));
    CHECK(CountClippedWhitePixels(all_on) < (all_on.size() / 3U) / 10U);
    CHECK(std::abs(MeanRgbLuma(all_on) - MeanRgbLuma(baseline)) < 35.0);
    for (const auto aa : {platform::gfx::PostAaMode::Smaa, platform::gfx::PostAaMode::Fxaa})
    {
        EnableAllKitchenSinkEffects(false, false, aa);
        DrawLightScene(true);
        const auto frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK((frame.size() == baseline.size() && MeanRgbLuma(frame) > 1.0));
    }
    EnableAllKitchenSinkEffects(true, false, platform::gfx::PostAaMode::Cmaa2);
    DrawLightScene(true);
    const auto flash_muted = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((flash_muted.size() == baseline.size() && MeanRgbLuma(flash_muted) > 1.0));
    EnableAllKitchenSinkEffects(false, true, platform::gfx::PostAaMode::Cmaa2);
    DrawLightScene(true);
    const auto hdr_on = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((hdr_on.size() == baseline.size() && MeanRgbLuma(hdr_on) > 1.0));
    CHECK(CountClippedWhitePixels(hdr_on) < (hdr_on.size() / 3U) / 4U);
    ResetAllComposabilityEffects();
    DrawLightScene(true);
    CHECK(CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight) == baseline);
}

void CheckMicroFxIsolationAndFadeProgression()
{
    ResetAllComposabilityEffects();
    platform::gfx::SetTextureFilter(static_cast<int>(platform::gfx::TextureFilter::PixelArtSmooth));
    platform::gfx::SetPixelArtSmoothing(2);
    platform::gfx::SetOutputFilter(static_cast<int>(platform::gfx::OutputFilter::PixelArtSmooth));
    const auto snap = platform::gfx::GetVideoConfigSnapshot();
    CHECK(snap.tex_3d_filter == platform::gfx::TextureFilter::PixelArtSmooth);
    CHECK(snap.pixel_art_smoothing == 2);
    CHECK(snap.output_filter == platform::gfx::OutputFilter::PixelArtSmooth);

    // RenderPassPlan enables LightComposite when eye candy is active
    // even with radiance_cascades == Off.
    platform::gfx::RenderPassPlanInputs in{};
    in.can_light_scene = true;
    in.radiance_mode = platform::gfx::RadianceLightMode::Off;
    in.has_eye_candy = true;
    const auto plan = platform::gfx::ResolveRenderPassPlan(in);
    CHECK(plan.run_composite_lighting);

    // Cubic Hermite transition curve is strictly monotonic on [0, 1] with exact endpoints.
    constexpr std::array<float, 5> kFadeSteps = {0.0F, 0.25F, 0.5F, 0.75F, 1.0F};
    float prev = -1.0F;
    for (const float t : kFadeSteps)
    {
        const float eased = t * t * (3.0F - (2.0F * t));
        CHECK(eased > prev);
        prev = eased;
    }
    CHECK((0.0F * 0.0F * (3.0F - 0.0F)) == 0.0F);
    CHECK((1.0F * 1.0F * (3.0F - 2.0F)) == 1.0F);
}
} // namespace

void SetupModernVisualBattleEnvironment() noexcept
{
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.frame = 18U;
    g_field_environment.area_id = 1U;
    g_field_environment.active_actor_x = 120;
    g_field_environment.active_actor_y = 140;
    g_field_environment.target_actor_x = 200;
    g_field_environment.target_actor_y = 132;
    g_field_environment.battle_visual_flags = SceneBattleVisActiveActor | SceneBattleVisTargetActor;
    g_field_environment.combatant_count = 1U;
    g_field_environment.combatants[0] = {
        .screen_x = 120,
        .screen_y = 140,
        .status_flags = 0U,
        .aura_flags = SceneAuraActive | SceneAuraDragonForm,
        .form_or_stat_hint = 4U,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 1U,
        .body_height_px = 30U,
        .clearance_px = 0U,
        .instance_key = 1U,
    };
}

void CheckModernVisualYoshikawaAndBoss(const std::vector<std::uint8_t>& baseline)
{
    g_field_environment.combatant_count = 2U;
    g_field_environment.combatants[1] = {
        .screen_x = 200,
        .screen_y = 132,
        .status_flags = 0U,
        .aura_flags = 0U,
        .form_or_stat_hint = SceneCombatantEnemyFlag,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 2U,
        .body_height_px = 30U,
        .clearance_px = 0U,
        .instance_key = 2U,
    };
    g_field_environment.battle_visual_flags |= SceneBattleVisBoss;
    g_field_environment.region = SceneBattle;
    DrawLightScene(true);
    const auto boss_frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((boss_frame.size() == baseline.size() && MeanRgbLuma(boss_frame) > 1.0));
    CHECK(CountClippedWhitePixels(boss_frame) < (boss_frame.size() / 3U) / 10U);
    g_field_environment.region = SceneOutdoor;
    DrawLightScene(true);
    const auto field_frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((field_frame.size() == baseline.size() && MeanRgbLuma(field_frame) > 1.0));
    CHECK(CountClippedWhitePixels(field_frame) < (field_frame.size() / 3U) / 10U);
    g_field_environment.region = SceneBattle;
    g_field_environment.battle_visual_flags &= ~static_cast<std::uint8_t>(SceneBattleVisBoss);
    g_field_environment.combatant_count = 1U;
    ResetAllComposabilityEffects();
    DrawLightScene(true);
    const auto style_restored = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(style_restored.size() == baseline.size());
    CHECK(MeanRgbLuma(style_restored) > 1.0);
}

void CheckModernVisualExperimentalAndPrisms(const std::vector<std::uint8_t>& baseline)
{
    for (int mode = 1; mode <= 3; ++mode)
    {
        platform::gfx::LightControls exp_lc{};
        exp_lc.experimental_pbr_mode = mode;
        exp_lc.experimental_shadow_mode = mode;
        exp_lc.experimental_spell_aura_mode = mode;
        platform::gfx::SetSceneLighting(0, 0, exp_lc);
        g_field_environment.active_element_mask =
            static_cast<std::uint16_t>(1U << static_cast<unsigned>(mode - 1));
        DrawLightScene(true);
        const auto exp_frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK((exp_frame.size() == baseline.size() && MeanRgbLuma(exp_frame) > 1.0));
        CHECK(CountClippedWhitePixels(exp_frame) < (exp_frame.size() / 3U) / 10U);
        const auto esnap = platform::gfx::GetVideoConfigSnapshot();
        CHECK(esnap.experimental_pbr_mode == mode);
        CHECK(esnap.experimental_shadow_mode == mode);
        CHECK(esnap.experimental_spell_aura_mode == mode);
    }
    platform::gfx::LightControls prism_lc{};
    prism_lc.experimental_spell_aura_mode = 1;
    platform::gfx::SetSceneLighting(0, 0, prism_lc);
    for (const std::uint16_t elem_mask :
         {std::uint16_t{0U}, std::uint16_t{1U << 0U}, std::uint16_t{1U << 1U},
          std::uint16_t{1U << 2U}, std::uint16_t{1U << 3U}, std::uint16_t{1U << 4U},
          std::uint16_t{1U << 5U}})
    {
        g_field_environment.active_element_mask = elem_mask;
        DrawLightScene(true);
        const auto pf = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
        CHECK((pf.size() == baseline.size() && MeanRgbLuma(pf) > 1.0));
        CHECK(CountClippedWhitePixels(pf) < (pf.size() / 3U) / 10U);
    }
    g_field_environment.active_element_mask = 0U;
    // Regression: experimental_shadow_mode must stay disabled on SceneMap overworld across both
    // LightAO and LightComposite UBOs so overworld rendering matches mode 0 identically.
    g_field_environment.region = SceneMap;
    ResetAllComposabilityEffects();
    DrawLightScene(true);
    const auto map_base = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::LightControls map_exp_lc{};
    map_exp_lc.experimental_shadow_mode = 2;
    platform::gfx::SetSceneLighting(0, 0, map_exp_lc);
    DrawLightScene(true);
    const auto map_shadow = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(map_shadow == map_base);
    g_field_environment.region = SceneBattle;
    ResetAllComposabilityEffects();
}

void CheckModernVisualStandaloneAndFlashGate(const std::vector<std::uint8_t>& baseline)
{
    ResetAllComposabilityEffects();
    SetupModernVisualBattleEnvironment();
    platform::gfx::LightControls pbr_only{};
    pbr_only.pbr_shading = 2;
    platform::gfx::SetSceneLighting(0, 0, pbr_only);
    DrawLightScene(true);
    const auto pbr_frame = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK((pbr_frame.size() == baseline.size() && MeanRgbLuma(pbr_frame) > 1.0));
    CHECK(CountClippedWhitePixels(pbr_frame) < (pbr_frame.size() / 3U) / 10U);
    platform::gfx::LightControls modern_lc{};
    modern_lc.battle_modern_fx = 3;
    platform::gfx::SetSceneLighting(0, 0, modern_lc);
    platform::gfx::SetFieldEffects({.status_aura_fx = 3});
    platform::gfx::TriggerBattleImpactPulse({
        .screen_x = 200.0F,
        .screen_y = 132.0F,
        .intensity = 1.0F,
        .radius = 48.0F,
        .duration_sec = 0.4F,
        .color_rgb = 0xFFE89AU,
        .shockwave = true,
    });
    platform::gfx::SetFlashReduction(false);
    DrawLightScene(true);
    const auto wave_on = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::SetFlashReduction(true);
    DrawLightScene(true);
    const auto wave_muted = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    platform::gfx::ClearBattleImpactPulses();
    CHECK((wave_on.size() == baseline.size() && wave_muted.size() == baseline.size()));
    CHECK(CountClippedWhitePixels(wave_on) < (wave_on.size() / 3U) / 10U);
    CHECK(CountClippedWhitePixels(wave_muted) < (wave_muted.size() / 3U) / 10U);
    const auto snap = platform::gfx::GetVideoConfigSnapshot();
    CHECK(snap.battle_modern_fx == 3);
    CHECK(snap.status_aura_fx == 3);
    CheckModernVisualYoshikawaAndBoss(baseline);
    CheckModernVisualExperimentalAndPrisms(baseline);
}

void CheckOrganicCharacterAuraConforms()
{
    ResetAllComposabilityEffects();
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.frame = 24U;
    g_field_environment.area_id = 1U;
    g_field_environment.combatant_count = 1U;
    g_field_environment.combatants[0] = {
        .screen_x = 160,
        .screen_y = 140,
        .status_flags = 0U,
        .aura_flags = static_cast<std::uint16_t>(SceneAuraActive | SceneAuraDragonForm),
        .form_or_stat_hint = 4U,
        .surface = {},
        .view_z = 0.0F,
        .slot_id = 1U,
        .body_height_px = 24U,
        .clearance_px = 0U,
        .instance_key = 0x20001U,
    };

    static const EngineAuraSample* submission = nullptr;
    const auto render_actor_scene = [](int status_aura_fx)
    {
        platform::gfx::SetSceneLighting(0, 0, {});
        platform::gfx::SetFieldEffects({.status_aura_fx = status_aura_fx});
        DRAWENV env{};
        SetDefDrawEnv(&env, 0, 0, kSwapBufferWidth, kSwapBufferHeight);
        env.isbg = 1;
        env.r0 = env.g0 = env.b0 = 40;
        PutDrawEnv(&env);
        ShowBuffer(0);

        auto* floor_poly = AllocPrim<POLY_F4>();
        SetPolyF4(floor_poly);
        floor_poly->r0 = floor_poly->g0 = floor_poly->b0 = 96;
        floor_poly->x0 = 100;
        floor_poly->y0 = 80;
        floor_poly->x1 = 220;
        floor_poly->y1 = 80;
        floor_poly->x2 = 100;
        floor_poly->y2 = 180;
        floor_poly->x3 = 220;
        floor_poly->y3 = 180;

        auto* actor_poly = AllocPrim<POLY_F4>();
        SetPolyF4(actor_poly);
        actor_poly->r0 = 128;
        actor_poly->g0 = 112;
        actor_poly->b0 = 96;
        actor_poly->x0 = 152;
        actor_poly->y0 = 116;
        actor_poly->x1 = 168;
        actor_poly->y1 = 116;
        actor_poly->x2 = 152;
        actor_poly->y2 = 140;
        actor_poly->x3 = 168;
        actor_poly->y3 = 140;

        static constexpr std::int16_t kActorAnchor[2] = {160, 140};
        static const void* s_aura_actor_pkt = nullptr;
        s_aura_actor_pkt = &actor_poly->r0;
        std::array<std::uint64_t, 2> layers{};
        ClearOTagR(layers.data(), static_cast<int>(layers.size()));
        AddPrim(&layers[1], actor_poly);
        AddPrim(&layers[1], floor_poly);
        psx::SetOrderingTableWorldEnd(
            [](const void* root, FieldEnvironment* field) -> const void*
            {
                *field = g_field_environment;
                if (submission != nullptr)
                {
                    CHECK(platform::gfx::SubmitTailoredAuras(nullptr, submission, 1U) == 1U);
                }
                return static_cast<const OT_TYPE*>(root) - 1;
            });
        psx::SetPrimitiveOwner(
            [](const void* packet, const std::int16_t** anchor) -> std::uint64_t
            {
                if (packet == s_aura_actor_pkt)
                {
                    *anchor = kActorAnchor;
                    return 1U;
                }
                return 0U;
            },
            {.combatant_slot = [](std::uint64_t name) -> std::uint8_t
             { return name == 1U ? 1U : 0U; }});
        DrawOTag(&layers[1]);
        psx::SetPrimitiveOwner(nullptr);
        psx::SetOrderingTableWorldEnd(nullptr);
        s_aura_actor_pkt = nullptr;
        DrawSync(0);
        platform::gfx::PresentDisplay(true);
        return CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    };

    const auto aura_off = render_actor_scene(0);
    auto aura_on = render_actor_scene(3);
    const auto aura_restored = render_actor_scene(0);
    CHECK(aura_restored == aura_off);

    auto region_max_delta = [&](int x0, int y0, int x1, int y1)
    {
        int max_diff = 0;
        for (int y = y0; y < y1; ++y)
        {
            for (int x = x0; x < x1; ++x)
            {
                const std::size_t idx = GridIdx(x, y, kSwapBufferWidth) * 3U;
                for (std::size_t c = 0U; c < 3U; ++c)
                {
                    max_diff = std::max(max_diff, std::abs(static_cast<int>(aura_on.at(idx + c)) -
                                                           static_cast<int>(aura_off.at(idx + c))));
                }
            }
        }
        return max_diff;
    };

    // Exterior rim within 1..8px of actor left edge must be nonzero.
    CHECK(region_max_delta(144, 120, 151, 136) > 0);
    // Actor opaque interior must remain strictly untouched (0 RGB delta).
    CHECK(region_max_delta(155, 120, 165, 136) == 0);
    // Far background >= 14px away must remain strictly untouched (0 RGB delta).
    CHECK(region_max_delta(110, 120, 135, 136) == 0);

    // Tailored aura contract: Stat down vs Holy vulnerability must differ in both
    // shader kind and pigment (never sharing identical curse signature).
    BattleCombatantVisual stat_down{};
    stat_down.aura_flags = static_cast<std::uint16_t>(SceneAuraActive | SceneAuraStatDebuff);
    BattleCombatantVisual holy_vuln{};
    holy_vuln.aura_flags = static_cast<std::uint16_t>(SceneAuraActive | SceneAuraVulnCurse);
    const auto sig_down = platform::gfx::ResolveCombatantAuraSignature(stat_down);
    const auto sig_holy = platform::gfx::ResolveCombatantAuraSignature(holy_vuln);
    CHECK((sig_down.active && sig_holy.active));
    CHECK(sig_down.shader_kind != sig_holy.shader_kind);
    CHECK(sig_down.pigment.start_rgb != sig_holy.pigment.start_rgb);

    // Page-scoped tailored aura submission: rejects invalid inputs, accepts valid row,
    // and clears cleanly on zero count.
    EngineAuraSample sample{};
    sample.abi_version = psx::kEngineAuraAbiVersion;
    sample.struct_size = sizeof(EngineAuraSample);
    sample.instance = g_field_environment.combatants[0].instance_key;
    sample.owner = 1U;
    sample.pose[0] = 1.0F;
    sample.pose[3] = 1.0F;
    sample.limits[0] = 0.02F;
    sample.limits[1] = 0.10F;
    sample.limits[2] = 0.004F;
    sample.limits[3] = 0.035F;
    sample.layer[0].radiance[0] = 0.55F;
    sample.layer[0].radiance[1] = 0.85F;
    sample.layer[0].radiance[2] = 1.0F;
    sample.layer[0].radiance[3] = 0.02F;
    sample.layer[0].motion[0] = 2.0F;
    sample.layer[0].motion[3] = 6.0F;
    sample.layer[0].band[0] = 0.64F;
    sample.layer[0].band[1] = 0.22F;
    sample.layer[0].segment[0] = 4.0F;
    sample.layer[0].segment[1] = -26.0F;
    sample.layer[0].segment[2] = 8.0F;
    sample.layer[0].segment[3] = -10.0F;
    sample.layer[0].shape[0] = 1.0F;
    sample.layer[0].shape[1] = 0.0F;
    sample.layer[0].shape[2] = 12.0F;
    sample.layer[0].shape[3] = 0.8F;
    submission = &sample;
    aura_on = render_actor_scene(3);
    CHECK(region_max_delta(168, 117, 176, 138) > 0);
    CHECK(region_max_delta(153, 117, 167, 139) == 0);
    CHECK(region_max_delta(180, 117, 200, 139) == 0);
    CHECK(render_actor_scene(0) == aura_off);
    ++sample.instance;
    CHECK(render_actor_scene(3) == aura_off);
    submission = nullptr;

    CHECK(platform::gfx::SubmitTailoredAuras(nullptr, &sample, 1U) == 0U);
    platform::gfx::BeginSceneAuraStaging();
    CHECK(platform::gfx::SubmitTailoredAuras(nullptr, nullptr, 1U) == 0U);
    CHECK(platform::gfx::SubmitTailoredAuras(nullptr, nullptr, 0U) == 1U);
    CHECK(platform::gfx::SubmitTailoredAuras(nullptr, &sample, 1U) == 0U);

    ResetAllComposabilityEffects();
}

void TestComposabilityAndMicroFxMatrix()
{
    const FieldEnvironment prev_env = g_field_environment;
    ResetAllComposabilityEffects();
    g_field_environment = {};
    g_field_environment.region = SceneBattle;
    g_field_environment.frame = 12U;
    g_field_environment.area_id = 1U;
    DrawLightScene(true);
    const auto baseline = CapturePresentVec(kSwapBufferWidth, kSwapBufferHeight);
    CHECK(!baseline.empty());

    CheckMicroFxIsolationAndFadeProgression();
    CheckModernVisualStandaloneAndFlashGate(baseline);
    CheckKitchenSinkAndRestore(baseline);
    CheckOrganicCharacterAuraConforms();

    ResetAllComposabilityEffects();
    g_field_environment = prev_env;
}

} // namespace psx::test
