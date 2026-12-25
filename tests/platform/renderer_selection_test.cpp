#include "console/gpu/video.h"

#include "base/memory/raii.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/sdl/internal.h"
#include "platform/video/sdl/vulkan_device.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <array>
#include <atomic>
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

} // namespace
