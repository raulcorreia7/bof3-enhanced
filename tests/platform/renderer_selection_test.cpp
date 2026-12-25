#include "console/gpu/video.h"

#include "base/memory/raii.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/sdl/internal.h"
#include "platform/video/sdl/vulkan_device.h"
#include "platform/video/video.h"
#include "platform/video/widescreen.h"
#include "platform/window/host.h"
#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace platform::gfx
{
std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window, const char* renderer_driver,
                                                std::string* active_driver_out);
} // namespace platform::gfx

namespace
{
using namespace platform;
using namespace platform::gfx;

TEST_CASE("renderer_selection: ParseRendererMode accepts canonical names and rejects GLES")
{
    CHECK(ParseRendererMode("auto") == RendererMode::Auto);
    CHECK(ParseRendererMode("AUTO") == RendererMode::Auto);
    CHECK(ParseRendererMode("  vulkan  ") == RendererMode::Vulkan);
    CHECK(ParseRendererMode("software") == RendererMode::Software);
    CHECK(ParseRendererMode("SOFTWARE") == RendererMode::Software);

    CHECK(!ParseRendererMode("opengles").has_value());
    CHECK(!ParseRendererMode("gles").has_value());
    CHECK(!ParseRendererMode("OpenGL").has_value());
    CHECK(!ParseRendererMode("").has_value());
    CHECK(!ParseRendererMode("   ").has_value());
    CHECK(!ParseRendererMode("direct3d").has_value());
    CHECK(!ParseRendererMode("metal").has_value());
}

TEST_CASE("renderer_selection: RendererModeName returns canonical labels")
{
    CHECK(RendererModeName(RendererMode::Auto) == "auto");
    CHECK(RendererModeName(RendererMode::Vulkan) == "vulkan");
    CHECK(RendererModeName(RendererMode::OpenGLES) == "opengles");
    CHECK(RendererModeName(RendererMode::Software) == "software");
}

TEST_CASE("renderer_selection: ResolveRendererFallbackPlan covers mobile and desktop")
{
    // Desktop (Vulkan + Software)
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Auto, true, false);
        CHECK(plan.count == 2U);
        CHECK(plan.order[0] == ActiveRendererBackend::Vulkan);
        CHECK(plan.order[1] == ActiveRendererBackend::Software);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Vulkan, true, false);
        CHECK(plan.count == 1U);
        CHECK(plan.order[0] == ActiveRendererBackend::Vulkan);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::OpenGLES, true, false);
        CHECK(plan.count == 0U);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Software, true, false);
        CHECK(plan.count == 1U);
        CHECK(plan.order[0] == ActiveRendererBackend::Software);
    }

    // Mobile Android (Vulkan + HardwareGLES + Software)
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Auto, true, true);
        CHECK(plan.count == 3U);
        CHECK(plan.order[0] == ActiveRendererBackend::Vulkan);
        CHECK(plan.order[1] == ActiveRendererBackend::HardwareGLES);
        CHECK(plan.order[2] == ActiveRendererBackend::Software);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Vulkan, true, true);
        CHECK(plan.count == 1U);
        CHECK(plan.order[0] == ActiveRendererBackend::Vulkan);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::OpenGLES, true, true);
        CHECK(plan.count == 1U);
        CHECK(plan.order[0] == ActiveRendererBackend::HardwareGLES);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Software, true, true);
        CHECK(plan.count == 1U);
        CHECK(plan.order[0] == ActiveRendererBackend::Software);
    }

    // WebAssembly (HardwareGLES + Software)
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Auto, false, true);
        CHECK(plan.count == 2U);
        CHECK(plan.order[0] == ActiveRendererBackend::HardwareGLES);
        CHECK(plan.order[1] == ActiveRendererBackend::Software);
    }
    {
        const auto plan = ResolveRendererFallbackPlan(RendererMode::Vulkan, false, true);
        CHECK(plan.count == 0U);
    }
}

TEST_CASE(
    "gpu_profiles: Android Vulkan fallback includes 1.1 no-aniso, 1.0 no-aniso, and no options")
{
    const auto profiles = platform::gfx::detail::VulkanFallbackProfiles(true);
    bool has_11_no_aniso = false;
    bool has_10_no_aniso = false;
    bool has_no_options = false;
    for (const auto& p : profiles)
    {
        if (p.api_major == 1U && p.api_minor == 1U && !p.features.anisotropy &&
            p.use_vulkan_options)
        {
            has_11_no_aniso = true;
        }
        if (p.api_major == 1U && p.api_minor == 0U && !p.features.anisotropy &&
            p.use_vulkan_options)
        {
            has_10_no_aniso = true;
        }
        if (!p.use_vulkan_options)
        {
            has_no_options = true;
        }
    }
    CHECK(has_11_no_aniso);
    CHECK(has_10_no_aniso);
    CHECK(has_no_options);
}

TEST_CASE("gpu_lifecycle: SurfaceLifecycleState atomic transitions Active -> Backgrounded -> "
          "ResumePending -> Active")
{
    using ::SurfaceLifecycleState;
    using platform::gfx::detail::ActiveGPU;
    using platform::gfx::detail::ConsumePendingSurfaceResume;
    using platform::gfx::detail::GPUNotifyLifecycleEvent;

    PreferOffscreenVideo();
    if (!InitPlatform())
    {
        return;
    }

    auto& gpu = ActiveGPU();
    if (gpu.res.device == nullptr)
    {
        ShutdownPlatform();
        return;
    }
    const SurfaceLifecycleState prev_state =
        gpu.res.surface_lifecycle.load(std::memory_order_acquire);

    gpu.res.surface_lifecycle.store(SurfaceLifecycleState::Active, std::memory_order_release);
    GPUNotifyLifecycleEvent(true);
    CHECK(gpu.res.surface_lifecycle.load(std::memory_order_acquire) ==
          SurfaceLifecycleState::Backgrounded);

    GPUNotifyLifecycleEvent(false);
    CHECK(gpu.res.surface_lifecycle.load(std::memory_order_acquire) ==
          SurfaceLifecycleState::ResumePending);

    gpu.res.swapchain_acquire_warned = true;
    gpu.present.pending_vsync_mode.reset();
    ConsumePendingSurfaceResume();
    CHECK(gpu.res.surface_lifecycle.load(std::memory_order_acquire) ==
          SurfaceLifecycleState::Active);
    CHECK(!gpu.res.swapchain_acquire_warned);
    CHECK(gpu.present.pending_vsync_mode.has_value());

    // Second consume is a no-op.
    gpu.res.swapchain_acquire_warned = true;
    ConsumePendingSurfaceResume();
    CHECK(gpu.res.surface_lifecycle.load(std::memory_order_acquire) ==
          SurfaceLifecycleState::Active);
    CHECK(gpu.res.swapchain_acquire_warned);

    gpu.res.swapchain_acquire_warned = false;
    gpu.res.surface_lifecycle.store(prev_state, std::memory_order_release);
    ShutdownPlatform();
}

TEST_CASE("renderer_selection: ResolveRequestedRenderer applies CLI > env > auto precedence")
{
    CHECK(ResolveRequestedRenderer(std::nullopt, nullptr) == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "") == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "   ") == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "vulkan") == RendererMode::Vulkan);
    CHECK(!ResolveRequestedRenderer(std::nullopt, "gles").has_value());
    CHECK(!ResolveRequestedRenderer(std::nullopt, "opengl").has_value());
    CHECK(ResolveRequestedRenderer(std::nullopt, "software") == RendererMode::Software);
    CHECK(!ResolveRequestedRenderer(std::nullopt, "invalid").has_value());

    CHECK(ResolveRequestedRenderer(RendererMode::Vulkan, "invalid") == RendererMode::Vulkan);
    CHECK(ResolveRequestedRenderer(RendererMode::Software, "vulkan") == RendererMode::Software);
}

TEST_CASE("renderer_selection: SetPreferredRenderer round-trips state")
{
    const std::optional<RendererMode> prev = PreferredRenderer();
    SetPreferredRenderer(RendererMode::Vulkan);
    CHECK(PreferredRenderer() == RendererMode::Vulkan);
    SetPreferredRenderer(RendererMode::Software);
    CHECK(PreferredRenderer() == RendererMode::Software);
    SetPreferredRenderer(std::nullopt);
    CHECK(!PreferredRenderer().has_value());
    SetPreferredRenderer(prev);
}

TEST_CASE("renderer_selection: windowless CreateSoftwareVideo validates driver name")
{
    std::string active;
    auto sw = CreateSoftwareVideo(nullptr, "software", &active);
    CHECK(sw != nullptr);
    CHECK(active == "software");

    std::string gles_active;
    auto gles = CreateSoftwareVideo(nullptr, "opengles2", &gles_active);
    CHECK(gles == nullptr);
}

TEST_CASE("video: SpriteQuadFlags handles 1:1, scaled, flipped, and clipped sprite quads")
{
    using namespace platform::gfx::detail;
    auto make_quad = [](std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                        std::int16_t u0, std::int16_t v0, std::int16_t u1, std::int16_t v1)
    {
        std::array<GPUVertex, platform::gfx::detail::kQuadVertices> verts{};
        verts[0].x = x0;
        verts[0].y = y0;
        verts[0].u = u0;
        verts[0].v = v0;
        verts[1].x = x1;
        verts[1].y = y0;
        verts[1].u = u1;
        verts[1].v = v0;
        verts[2].x = x0;
        verts[2].y = y1;
        verts[2].u = u0;
        verts[2].v = v1;
        verts[3].x = x1;
        verts[3].y = y1;
        verts[3].u = u1;
        verts[3].v = v1;
        return verts;
    };

    constexpr std::uint16_t kPalettedTpage = 0x0000U;
    constexpr std::uint16_t kDirectTpage = 0x0100U;

    // 1:1 sprite quad (paletted or direct color).
    CHECK(SpriteQuadFlags(make_quad(10, 20, 26, 36, 0, 0, 16, 16), kPalettedTpage) ==
          kTpageSpriteQuadBit);
    CHECK(SpriteQuadFlags(make_quad(10, 20, 26, 36, 0, 0, 16, 16), kDirectTpage) ==
          kTpageSpriteQuadBit);

    // Scaled <= 1.875x (16 texels -> 30 pixels = 1.875x exactly): unclipped.
    CHECK(SpriteQuadFlags(make_quad(0, 0, 30, 30, 0, 0, 16, 16), kPalettedTpage) ==
          kTpageSpriteQuadBit);
    // Direct-color scaled quad is rejected.
    CHECK(SpriteQuadFlags(make_quad(0, 0, 30, 30, 0, 0, 16, 16), kDirectTpage) == 0U);

    // Horizontally flipped (du < 0 with dx > 0, or dx < 0 with du > 0).
    CHECK(SpriteQuadFlags(make_quad(0, 0, 24, 24, 16, 0, 0, 16), kPalettedTpage) ==
          (kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit));
    CHECK(SpriteQuadFlags(make_quad(24, 0, 0, 24, 0, 0, 16, 16), kPalettedTpage) ==
          (kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit));

    // Clipped sprite quad (> 1.875x: 16-texel cell clipped to 15 texel span, 32 pixels > 30).
    CHECK(SpriteQuadFlags(make_quad(0, 0, 32, 32, 0, 0, 15, 15), kPalettedTpage) ==
          (kTpageSpriteQuadBit | kTpageSpriteQuadClippedBit));
    // Clipped + flipped U.
    CHECK(SpriteQuadFlags(make_quad(0, 0, 32, 32, 15, 0, 0, 15), kPalettedTpage) ==
          (kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit | kTpageSpriteQuadClippedBit));
    // Mixed clipped U + unclipped V is rejected.
    CHECK(SpriteQuadFlags(make_quad(0, 0, 32, 24, 0, 0, 15, 16), kPalettedTpage) == 0U);
}

TEST_CASE("video: IsolatedSpriteRect handles normal, flipped, wrapped, and clipped quads")
{
    using namespace platform::gfx::detail;
    GPUVertex v{};
    v.twin = kDefaultTwin;
    v.tpage = kTpagePolygonBit | kTpageSpriteQuadBit;
    v.u_min = 16;
    v.u_max = 32;
    v.v_min = 32;
    v.v_max = 48;

    // Normal unclipped sprite quad shrinks trailing max_u and max_v by 1.
    SDL_Rect r = IsolatedSpriteRect(v);
    CHECK((r.x == 16 && r.y == 32 && r.w == 16 && r.h == 16));

    // Flipped U shrinks leading min_u and trailing max_v by 1.
    v.tpage = kTpagePolygonBit | kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit;
    r = IsolatedSpriteRect(v);
    CHECK((r.x == 17 && r.y == 32 && r.w == 16 && r.h == 16));

    // Wrapped page-aligned U (u_min=255 -> flipped min_u=256, u_max=271 -> normalized to 0..15).
    v.u_min = 255;
    v.u_max = 271;
    r = IsolatedSpriteRect(v);
    CHECK((r.x == 0 && r.y == 32 && r.w == 16 && r.h == 16));

    // Clipped sprite quad preserves all inclusive bounds without shrinking.
    v.tpage = kTpagePolygonBit | kTpageSpriteQuadBit | kTpageSpriteQuadClippedBit;
    v.u_min = 16;
    v.u_max = 31;
    v.v_min = 32;
    v.v_max = 47;
    r = IsolatedSpriteRect(v);
    CHECK((r.x == 16 && r.y == 32 && r.w == 16 && r.h == 16));
}

TEST_CASE("widescreen: aspect ratios, presets, PAL/224 integer, safe area, ZoomFill, and scale")
{
    constexpr float kBase43 = kWidescreenAspectFourThirds;
    auto auto_layout = [&](int w, int h, PresentRect safe = {}, bool int_scale = false,
                           int base_h = kWidescreenBaseHeight)
    {
        return ResolveWidescreenLayout({
            .mode = kWidescreenModeAuto,
            .drawable_w = w,
            .drawable_h = h,
            .safe_area = safe.w > 0 ? safe : PresentRect{0, 0, w, h},
            .base_aspect = kBase43,
            .pixel_aspect_ratio = 1.0F,
            .integer_scale = int_scale,
            .base_height = base_h,
        });
    };

    // Standard aspect matrix: 4:3, 16:10, 16:9, 21:9, 32:9, 48:9 super-ultrawide, 9:16 portrait.
    CHECK(auto_layout(1024, 768).extra_cols == 0);
    CHECK(auto_layout(1280, 800).extra_cols == 32);
    CHECK(auto_layout(1920, 1080).extra_cols == 53);
    const auto uw219 = auto_layout(3440, 1440);
    CHECK((uw219.extra_cols == 127 && uw219.IsUltrawide() && uw219.CanAutoFill()));
    const auto suw329 = auto_layout(5120, 1440);
    CHECK((suw329.extra_cols == 267 && suw329.IsUltrawide() && suw329.CanAutoFill()));
    const auto suw489 = auto_layout(4800, 900);
    CHECK((suw489.extra_cols == psx::kMaxWidescreenExtraCols && suw489.IsClamped() &&
           !suw489.CanAutoFill() && suw489.IsUltrawide()));
    const auto portrait = auto_layout(1080, 1920);
    CHECK((portrait.extra_cols == 0 && portrait.IsPortrait() && !portrait.IsWidescreen()));

    // Notched safe_area insets reduce effective width cleanly.
    const auto notched = auto_layout(2400, 1080, PresentRect{120, 0, 2220, 1080});
    CHECK((notched.extra_cols == 87 && notched.logical_width == 494 && notched.CanAutoFill()));

    // PAL 256-line and 224-line Integer scaling use req.base_height instead of hardcoded 240.
    const auto pal_int = auto_layout(1280, 768, {}, true, 256);
    CHECK((pal_int.extra_cols == 53 && pal_int.logical_width == 426 && !pal_int.CanAutoFill()));
    const auto ntsc224_int = auto_layout(1920, 1120, {}, true, 224);
    CHECK((ntsc224_int.extra_cols == 32 && ntsc224_int.logical_width == 384 &&
           !ntsc224_int.CanAutoFill()));

    // Explicit presets preserve preset category while evaluating effective_aspect and fit_mode
    // against actual clamped safe area.
    const auto preset_21_on_16 = ResolveWidescreenLayout({
        .mode = kWidescreenMode21x9,
        .drawable_w = 1280,
        .drawable_h = 720,
        .safe_area = {0, 0, 1280, 720},
        .base_aspect = kBase43,
    });
    CHECK((preset_21_on_16.extra_cols == 120 && preset_21_on_16.logical_width == 560 &&
           std::abs(preset_21_on_16.effective_aspect - (16.0F / 9.0F)) < 1e-4F &&
           preset_21_on_16.IsUltrawide() && !preset_21_on_16.CanAutoFill()));
    const auto preset_16_on_portrait = ResolveWidescreenLayout({
        .mode = kWidescreenMode16x9,
        .drawable_w = 1080,
        .drawable_h = 1920,
        .safe_area = {0, 0, 1080, 1920},
        .base_aspect = kBase43,
    });
    CHECK((preset_16_on_portrait.extra_cols == 53 && preset_16_on_portrait.IsWidescreen() &&
           std::abs(preset_16_on_portrait.effective_aspect - (9.0F / 16.0F)) < 1e-4F &&
           !preset_16_on_portrait.CanAutoFill()));
    const auto preset_32_on_32 = ResolveWidescreenLayout({
        .mode = kWidescreenMode32x9,
        .drawable_w = 5120,
        .drawable_h = 1440,
        .safe_area = {0, 0, 5120, 1440},
        .base_aspect = kBase43,
    });
    CHECK((preset_32_on_32.extra_cols == 267 && preset_32_on_32.IsUltrawide() &&
           preset_32_on_32.CanAutoFill()));
    const auto preset_16_on_16 = ResolveWidescreenLayout({
        .mode = kWidescreenMode16x9,
        .drawable_w = 1920,
        .drawable_h = 1080,
        .safe_area = {0, 0, 1920, 1080},
        .base_aspect = kBase43,
    });
    CHECK((preset_16_on_16.extra_cols == 53 && preset_16_on_16.CanAutoFill()));
    const auto preset_16_on_32 = ResolveWidescreenLayout({
        .mode = kWidescreenMode16x9,
        .drawable_w = 5120,
        .drawable_h = 1440,
        .safe_area = {0, 0, 5120, 1440},
        .base_aspect = kBase43,
    });
    CHECK((preset_16_on_32.extra_cols == 53 && !preset_16_on_32.CanAutoFill()));

    // ZoomFill Auto IR uses width-driven scale when window aspect exceeds content aspect.
    CHECK(platform::gfx::detail::AutoInternalResCap(8192) == 8U);
    CHECK(ResolveAutoInternalResScale(1280, 800, 384, 240, AspectMode::Fit, 8U) == 4U);
    CHECK(ResolveAutoInternalResScale(1920, 1080, 320, 240, AspectMode::Fit, 8U) == 5U);
    CHECK(ResolveAutoInternalResScale(2560, 1440, 426, 240, AspectMode::Fit, 8U) == 6U);
    CHECK(ResolveAutoInternalResScale(3440, 1440, 574, 240, AspectMode::Fit, 8U) == 6U);
    CHECK(ResolveAutoInternalResScale(5120, 1440, 854, 240, AspectMode::Fit, 8U) == 6U);
    CHECK(ResolveAutoInternalResScale(3840, 2160, 426, 240, AspectMode::Fit, 8U) == 8U);
    CHECK(ResolveAutoInternalResScale(1920, 1080, 320, 240, AspectMode::ZoomFill, 8U) == 6U);
    CHECK(ResolveAutoInternalResScale(3440, 1440, 320, 240, AspectMode::ZoomFill, 8U) == 8U);

    // Exact sub-column overscan crop renders exact 1:1 native aspect without stretching or
    // exposing guard-band columns.
    const auto exact_1440p =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 6, kBase43, 2560.0F / 1440.0F);
    CHECK((exact_1440p.src.w == 2560 && exact_1440p.src.h == 1440 &&
           std::abs(exact_1440p.rendered_aspect - (2560.0F / 1440.0F)) < 1e-4F));
    const auto exact_uw1440 =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 6, kBase43, 3440.0F / 1440.0F);
    CHECK((exact_uw1440.src.w == 3440 && exact_uw1440.src.h == 1440 &&
           std::abs(exact_uw1440.rendered_aspect - (3440.0F / 1440.0F)) < 1e-4F));
    const auto exact_g9 =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 6, kBase43, 5120.0F / 1440.0F);
    CHECK((exact_g9.src.w == 5120 && exact_g9.src.h == 1440 &&
           std::abs(exact_g9.rendered_aspect - (5120.0F / 1440.0F)) < 1e-4F));
    const auto exact_1080p =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 5, kBase43, 1920.0F / 1080.0F);
    CHECK((exact_1080p.src.w == 2133 && exact_1080p.src.h == 1200 &&
           std::abs(exact_1080p.rendered_aspect - (1920.0F / 1080.0F)) / (1920.0F / 1080.0F) <
               0.0002F));
    const auto exact_4k =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 8, kBase43, 3840.0F / 2160.0F);
    CHECK(
        (exact_4k.src.w == 3413 && exact_4k.src.h == 1920 &&
         std::abs(exact_4k.rendered_aspect - (3840.0F / 2160.0F)) / (3840.0F / 2160.0F) < 0.0002F));
    const auto exact_deck =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 4, kBase43, 1280.0F / 800.0F);
    CHECK((exact_deck.src.w == 1536 && exact_deck.src.h == 960 &&
           std::abs(exact_deck.rendered_aspect - 1.6F) < 1e-4F));
    // Small gains above 4:3 (e.g. 1300x960, 1.354:1) still expand to fill 100% of real estate.
    const auto exact_slight =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 4, kBase43, 1300.0F / 960.0F);
    CHECK((exact_slight.src.w == 1300 && exact_slight.src.h == 960 &&
           std::abs(exact_slight.rendered_aspect - (1300.0F / 960.0F)) < 1e-4F));
    // Guard-band columns beyond kMaxWidescreenExtraCols (1056) are never exposed.
    const auto exact_clamped =
        ComputeExactWideSourceCrop(1152, 320, 240, 0, 4, kBase43, 6000.0F / 1000.0F);
    CHECK((exact_clamped.src.w == (320 + (2 * psx::kMaxWidescreenExtraCols)) * 4 &&
           exact_clamped.src.x == 48 * 4));

    // WidescreenMotionTravelScale supports 32:9 (> 2.0x) and super-ultrawide up to 4.0x.
    CHECK(std::abs(WidescreenMotionTravelScale(854) - (854.0F / 320.0F)) < 1e-5F);
    CHECK(WidescreenMotionTravelScale(854) > 2.0F);
    CHECK(std::abs(WidescreenMotionTravelScale(1056) - (1056.0F / 320.0F)) < 1e-5F);
    CHECK(WidescreenMotionTravelScale(1600) == 4.0F);

    // ClampWideTargetScale clamps ultrawide + high IR instead of failing.
    CHECK(platform::gfx::detail::ClampWideTargetScale(8U, 854, 240, 4096U) == 4U);
    CHECK(platform::gfx::detail::ClampWideTargetScale(8U, 1056, 240, 4096U) == 3U);
    CHECK(platform::gfx::detail::ClampWideTargetScale(16U, 1152, 240, 16384U) == 14U);

    // Wide tile hazard mask covers ultrawide columns beyond canonical 1024px VRAM width.
    platform::gfx::detail::VRAMTileMask wide_tiles{};
    platform::gfx::detail::MarkWideTileBits(wide_tiles, {1040, 32, 64, 32});
    CHECK(platform::gfx::detail::OverlapsWideTileBits(wide_tiles, {1056, 40, 16, 16}));
    CHECK(!platform::gfx::detail::OverlapsWideTileBits(wide_tiles, {0, 32, 64, 32}));
    CHECK(!platform::gfx::detail::OverlapsWideTileBits(wide_tiles, {1040, 128, 64, 32}));

    // Dynamic preset re-resolution across AspectMode changes and window resize notifications.
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const AspectMode prev_aspect = gpu.present.present_aspect_mode;
    const bool prev_headless = gpu.res.headless_mode;
    const bool prev_keep = gpu.present.scene_aspect.keep_overscan;
    const int prev_disp_horiz = gpu.disp_horiz;
    const int prev_disp_v_lines = gpu.present.disp_v_lines;
    const bool prev_pal = gpu.present.display_pal;
    gpu.disp_horiz = 256;
    gpu.present.disp_v_lines = 240;
    gpu.present.display_pal = false;
    SetAspectMode(static_cast<int>(AspectMode::Fit));
    SetWidescreenPresetMode(kWidescreenMode16x9);
    platform::gfx::detail::ApplyPendingWidescreen();
    const int fit_16x9_cols = GetWidescreenExtraCols();
    CHECK(fit_16x9_cols == 53);
    SetAspectMode(static_cast<int>(AspectMode::FitCrt));
    platform::gfx::detail::ApplyPendingWidescreen();
    const int crt_16x9_cols = GetWidescreenExtraCols();
    CHECK(crt_16x9_cols != fit_16x9_cols);

    // GPUNotifyWindowResized and GPUNotifyDisplayChanged mark dirty and queue re-resolution.
    gpu.present.display_target_dirty = false;
    gpu.present.pending_widescreen_extra_cols.reset();
    platform::gfx::detail::GPUNotifyWindowResized(2560, 1080);
    CHECK((gpu.present.display_target_dirty &&
           gpu.present.pending_widescreen_extra_cols.has_value()));
    gpu.present.display_target_dirty = false;
    gpu.present.pending_widescreen_extra_cols.reset();
    platform::gfx::detail::GPUNotifyDisplayChanged();
    CHECK((gpu.present.display_target_dirty &&
           gpu.present.pending_widescreen_extra_cols.has_value()));

    // SyncLiveWidescreenForSwapchain adapts on the same frame when render_extra is unchanged.
    gpu.res.headless_mode = false;
    SetAspectMode(static_cast<int>(AspectMode::Fit));
    KeepWidescreenOverscan(true);
    SetWidescreenPresetMode(kWidescreenModeAuto);
    platform::gfx::detail::SyncLiveWidescreenForSwapchain(2560, 1080);
    CHECK(GetWidescreenExtraCols() == 124);
    platform::gfx::detail::SyncLiveWidescreenForSwapchain(1920, 1080);
    CHECK(GetWidescreenExtraCols() == 53);

    // Restore GPU state.
    SetWidescreenPresetMode(kWidescreenModeOff);
    platform::gfx::detail::ApplyPendingWidescreen();
    KeepWidescreenOverscan(prev_keep);
    SetAspectMode(static_cast<int>(prev_aspect));
    gpu.res.headless_mode = prev_headless;
    gpu.disp_horiz = prev_disp_horiz;
    gpu.present.disp_v_lines = prev_disp_v_lines;
    gpu.present.display_pal = prev_pal;
}

TEST_CASE("software_video: Scanout honors AspectMode and scales shake by actual display size")
{
    const std::optional<RendererMode> prev_pref = PreferredRenderer();
    const AspectMode prev_mode = GetVideoConfigSnapshot().aspect_mode;
    PreferOffscreenVideo();
    SetHeadlessMode(false);
    SetPreferredRenderer(RendererMode::Software);
    if (!InitPlatform())
    {
        SetPreferredRenderer(prev_pref);
        return;
    }
    CHECK(SoftwareRendering());
    int win_count = 0;
    SDL_Window** wins = SDL_GetWindows(&win_count);
    SDL_Window* win = (wins != nullptr && win_count > 0) ? wins[0] : nullptr;
    SDL_Renderer* renderer = win != nullptr ? SDL_GetRenderer(win) : nullptr;
    if (wins != nullptr)
    {
        SDL_free(wins);
    }
    CHECK((win != nullptr && renderer != nullptr));
    if (win == nullptr || renderer == nullptr)
    {
        ShutdownPlatform();
        SetPreferredRenderer(prev_pref);
        return;
    }
    (void)SDL_SetWindowSize(win, 640, 240);
    SDL_SyncWindow(win);

    IHostVideo& sw = HostVideo();
    // Enable 256x240 display filled with solid red.
    sw.DisplayEnable(true);
    sw.DisplayArea(0U, 0U);
    sw.SetDisplayMode(psx::VideoDisplayMode{});
    sw.ClearImage(psx::VideoRect{0, 0, 256, 240}, 255U, 0U, 0U);

    auto read_red = [renderer](int x, int y) -> Uint8
    {
        SDL_Rect px{x, y, 1, 1};
        SDL_Surface* surf = SDL_RenderReadPixels(renderer, &px);
        if (surf == nullptr)
        {
            return 0U;
        }
        Uint8 r = 0U;
        Uint8 g = 0U;
        Uint8 b = 0U;
        Uint8 a = 0U;
        (void)SDL_ReadSurfacePixel(surf, 0, 0, &r, &g, &b, &a);
        SDL_DestroySurface(surf);
        return r;
    };

    SetScreenShakeOffset(0.0F, 0.0F);

    // Stretch fills entire 640x240 output, including left/right edges.
    SetAspectMode(static_cast<int>(AspectMode::Stretch));
    sw.Present(true);
    CHECK(read_red(8, 120) > 200U);
    CHECK(read_red(631, 120) > 200U);

    // Fit pillarboxes 4:3 (320px centered at x=160..480) on 640x240 output.
    SetAspectMode(static_cast<int>(AspectMode::Fit));
    sw.Present(true);
    CHECK(read_red(8, 120) < 16U);
    CHECK(read_red(320, 120) > 200U);
    CHECK(read_red(631, 120) < 16U);

    // Shake scales by actual disp_w=256 (not hardcoded 320): dx=64 on dst.w=320 shifts +80px
    // (x=240..560), whereas hardcoded 320 would only shift +64px (x=224..544).
    SetScreenShakeOffset(64.0F, 0.0F);
    sw.Present(true);
    CHECK(read_red(232, 120) < 16U);
    CHECK(read_red(552, 120) > 200U);

    SetScreenShakeOffset(0.0F, 0.0F);
    SetAspectMode(static_cast<int>(prev_mode));
    ShutdownPlatform();
    SetPreferredRenderer(prev_pref);
}

} // namespace
