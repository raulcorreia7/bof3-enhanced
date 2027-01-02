#include "engine/core/memory/raii.h"
#include "engine/platform/api/factories.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/api/host_video.h"
#include "engine/platform/api/ui2d_renderer.h"
#include "engine/platform/os/cpu.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/gpu_adapter.h"
#include "engine/platform/video/gpu_frame_replay.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "psx/gpu/video.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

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

TEST_CASE("gpu_profiles: Android Vulkan fallback requires Vulkan 1.1+ for SPIR-V 1.3")
{
    const auto profiles = platform::gfx::detail::VulkanFallbackProfiles(true);
    CHECK(!profiles.empty());
    bool has_11_no_aniso = false;
    for (const auto& p : profiles)
    {
        CHECK((p.api_major > 1U || (p.api_major == 1U && p.api_minor >= 1U)));
        CHECK(p.use_vulkan_options);
        if (p.api_major == 1U && p.api_minor == 1U && !p.features.anisotropy)
        {
            has_11_no_aniso = true;
        }
    }
    CHECK(has_11_no_aniso);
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

std::uint32_t Expand5551Ref(std::uint16_t p) noexcept
{
    const auto expand = [](std::uint32_t c) noexcept { return (c << 3U) | (c >> 2U); };
    const std::uint32_t r = expand(p & 0x1FU);
    const std::uint32_t g = expand((p >> 5U) & 0x1FU);
    const std::uint32_t b = expand((p >> 10U) & 0x1FU);
    return (r << 16U) | (g << 8U) | b;
}

std::uint32_t Pixel24Ref(const std::vector<std::uint16_t>& vram, int disp_x, int disp_y, int x,
                         int y) noexcept
{
    const int row = (disp_y + y) & 511;
    const auto byte = [&](int i) -> std::uint32_t
    {
        const int pos = (x * 3) + i;
        const int vx = (disp_x + (pos / 2)) & 1023;
        const auto shift = static_cast<unsigned>(pos & 1) * 8U;
        return (vram[(static_cast<std::size_t>(row) * 1024U) + static_cast<std::size_t>(vx)] >>
                shift) &
               0xFFU;
    };
    return (byte(0) << 16U) | (byte(1) << 8U) | byte(2);
}

void CheckSurfaceParity(SDL_Window* window, IHostVideo& sw,
                        const std::vector<std::uint16_t>& vram_pattern, int win_w, int win_h,
                        int disp_x, int disp_y, unsigned hres, unsigned vres, bool hres_384,
                        int disp_horiz, bool rgb24, bool disp_on)
{
    constexpr std::array<int, 4> kWidths{256, 320, 512, 640};
    const int disp_w = hres_384 ? 384 : kWidths[hres & 3U];
    const int disp_h = vres != 0U ? 480 : 240;

    const bool resized = SDL_SetWindowSize(window, win_w, win_h);
    CHECK(resized);
    if (!resized)
    {
        return;
    }
    SDL_SyncWindow(window);

    psx::VideoDisplayMode mode{};
    mode.horizontal_resolution = hres;
    mode.vertical_resolution = vres;
    mode.horizontal_resolution_384 = hres_384 ? 1U : 0U;
    mode.rgb24 = rgb24 ? 1U : 0U;
    mode.pal = 0U;
    sw.SetDisplayMode(mode);
    sw.DisplayHorizontalRange(0, static_cast<unsigned>(disp_horiz * 10));
    sw.DisplayVerticalRange(0, 240U);
    sw.DisplayArea(static_cast<unsigned>(disp_x), static_cast<unsigned>(disp_y));
    sw.DisplayEnable(disp_on);
    sw.Present(false);

    SDL_Surface* got = SDL_GetWindowSurface(window);
    CHECK(got != nullptr);
    if (got == nullptr)
    {
        return;
    }
    CHECK(got->w == win_w);
    CHECK(got->h == win_h);
    CHECK(SDL_BYTESPERPIXEL(got->format) == 4);
    if (got->w != win_w || got->h != win_h || SDL_BYTESPERPIXEL(got->format) != 4)
    {
        return;
    }

    // Reference path: SDL_CreateSoftwareRenderer + SDL_RenderClear + SDL_RenderTexture.
    SDL_Surface* ref = SDL_CreateSurface(win_w, win_h, got->format);
    CHECK(ref != nullptr);
    if (ref == nullptr)
    {
        return;
    }
    SDL_Renderer* ref_ren = SDL_CreateSoftwareRenderer(ref);
    CHECK(ref_ren != nullptr);
    if (ref_ren == nullptr)
    {
        SDL_DestroySurface(ref);
        return;
    }
    (void)SDL_SetRenderDrawColor(ref_ren, 0U, 0U, 0U, 255U);
    CHECK(SDL_RenderClear(ref_ren));
    if (disp_on)
    {
        SDL_Texture* tex = SDL_CreateTexture(ref_ren, SDL_PIXELFORMAT_XRGB8888,
                                             SDL_TEXTUREACCESS_STREAMING, disp_w, disp_h);
        CHECK(tex != nullptr);
        if (tex == nullptr)
        {
            SDL_DestroyRenderer(ref_ren);
            SDL_DestroySurface(ref);
            return;
        }
        CHECK(SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST));
        void* buf = nullptr;
        int pitch = 0;
        const bool locked = SDL_LockTexture(tex, nullptr, &buf, &pitch);
        CHECK(locked);
        if (locked)
        {
            auto* bytes = static_cast<std::uint8_t*>(buf);
            for (int y = 0; y < disp_h; ++y)
            {
                auto* row = reinterpret_cast<std::uint32_t*>(
                    bytes + (static_cast<std::ptrdiff_t>(y) * pitch));
                for (int x = 0; x < disp_w; ++x)
                {
                    if (rgb24)
                    {
                        row[x] = Pixel24Ref(vram_pattern, disp_x, disp_y, x, y);
                    }
                    else
                    {
                        const int vy = (disp_y + y) & 511;
                        const int vx = (disp_x + x) & 1023;
                        row[x] = Expand5551Ref(vram_pattern[(static_cast<std::size_t>(vy) * 1024U) +
                                                            static_cast<std::size_t>(vx)]);
                    }
                }
            }
            SDL_UnlockTexture(tex);
            const AspectMode aspect_mode = GetVideoConfigSnapshot().aspect_mode;
            const auto layout = ComputePresentLayout(
                aspect_mode, win_w, win_h, {0, 0, disp_w, disp_h}, disp_w, disp_h,
                ResolveBaseDisplayAspect(aspect_mode, disp_horiz, 240, false));
            const SDL_FRect src{0.0F, 0.0F, static_cast<float>(disp_w), static_cast<float>(disp_h)};
            const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                                static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
            CHECK(SDL_RenderTexture(ref_ren, tex, &src, &dst));
        }
        SDL_DestroyTexture(tex);
    }
    CHECK(SDL_RenderPresent(ref_ren));

    const std::uint32_t cmp_mask =
        (got->format == SDL_PIXELFORMAT_XRGB8888) ? 0x00FFFFFFU : 0xFFFFFFFFU;
    std::size_t mismatches = 0U;
    for (int y = 0; y < win_h; ++y)
    {
        const auto* got_row =
            reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(got->pixels) +
                                                   (static_cast<std::ptrdiff_t>(y) * got->pitch));
        const auto* ref_row =
            reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(ref->pixels) +
                                                   (static_cast<std::ptrdiff_t>(y) * ref->pitch));
        for (int x = 0; x < win_w; ++x)
        {
            if ((got_row[x] & cmp_mask) != (ref_row[x] & cmp_mask))
            {
                ++mismatches;
            }
        }
    }
    CHECK(mismatches == 0U);
    SDL_DestroyRenderer(ref_ren);
    SDL_DestroySurface(ref);
}

TEST_CASE("software_video: direct window surface matches SDL_RenderTexture pixel-for-pixel")
{
    PreferOffscreenVideo();
    if (!InitHostVideo(false))
    {
        return;
    }
    auto* window = static_cast<SDL_Window*>(HostWindowHandle().value);
    CHECK(window != nullptr);
    if (window == nullptr)
    {
        ShutdownHostPlatform();
        return;
    }

    std::string active;
    auto sw = CreateSoftwareVideo(window, "software", &active);
    CHECK(sw != nullptr);
    if (!sw)
    {
        ShutdownHostPlatform();
        return;
    }
    CHECK(active == "software");

    std::vector<std::uint16_t> vram(1024U * 512U, 0U);
    for (int y = 0; y < 512; ++y)
    {
        for (int x = 0; x < 1024; ++x)
        {
            const std::uint16_t r = static_cast<std::uint16_t>((x * 7 + y) & 0x1F);
            const std::uint16_t g = static_cast<std::uint16_t>((y * 5 + x * 3) & 0x1F);
            const std::uint16_t b = static_cast<std::uint16_t>((x + y * 11) & 0x1F);
            vram[(static_cast<std::size_t>(y) * 1024U) + static_cast<std::size_t>(x)] =
                static_cast<std::uint16_t>(r | (g << 5U) | (b << 10U));
        }
    }
    std::vector<std::uint32_t> packed(vram.size() / 2U);
    static_assert(sizeof(std::uint16_t) * 2U == sizeof(std::uint32_t));
    std::memcpy(packed.data(), vram.data(), vram.size() * sizeof(std::uint16_t));
    sw->LoadImage({0, 0, 1024, 512}, packed.data());

    // Exact integer 3x FitCrt (320x240 -> 960x720 inside 1280x720).
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 1U, 0U, false, 280, false, true);
    // Non-integer X scale (256x240, 384x240, 512x240) and prime output size (640x480 -> 961x721).
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 0U, 0U, false, 280, false, true);
    CheckSurfaceParity(window, *sw, vram, 1000, 700, 0, 0, 0U, 0U, true, 280, false, true);
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 2U, 0U, false, 280, false, true);
    CheckSurfaceParity(window, *sw, vram, 961, 721, 0, 0, 3U, 1U, false, 280, false, true);
    // VRAM horizontal wrap path.
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 900, 200, 1U, 0U, false, 280, false, true);
    // RGB24 fast non-wrapping path and wrapping fallback path.
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 1U, 0U, false, 280, true, true);
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 900, 0, 1U, 0U, false, 280, true, true);
    // disp_on toggle clears entire viewport and restores borders on re-enable.
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 1U, 0U, false, 280, false, false);
    CheckSurfaceParity(window, *sw, vram, 1280, 720, 0, 0, 1U, 0U, false, 280, false, true);

    sw.reset();
    ShutdownHostPlatform();
}

TEST_CASE("vram: UpdateRgb24ShadowFill fills merged and partial rects cleanly")
{
    using namespace platform::gfx::detail;
    auto& targets = ActiveGPU().targets;
    const auto saved_shadow = targets.rgb24_shadow;
    const bool saved_valid = targets.rgb24_shadow_valid;
    const auto saved_cpu = core::os::CPUFeatures();

    constexpr std::uint16_t kSentinel = 0x5A5AU;
    targets.rgb24_shadow.assign(kVRAMPixels, kSentinel);
    targets.rgb24_shadow_valid = true;

    auto verify_fill = [&](const SDL_Rect& area, std::uint16_t word)
    {
        std::fill(targets.rgb24_shadow.begin(), targets.rgb24_shadow.end(), kSentinel);
        UpdateRgb24ShadowFill(area, word);
        std::size_t wrong = 0U;
        for (int y = 0; y < kVRAMHeight; ++y)
        {
            const auto* row =
                targets.rgb24_shadow.data() + (static_cast<std::size_t>(y) * kVRAMWidth);
            for (int x = 0; x < kVRAMWidth; ++x)
            {
                const bool inside =
                    x >= area.x && x < area.x + area.w && y >= area.y && y < area.y + area.h;
                const std::uint16_t expected = inside ? word : kSentinel;
                if (row[x] != expected)
                {
                    ++wrong;
                }
            }
        }
        CHECK(wrong == 0U);
    };

    const std::array<SDL_Rect, 6> rects{{
        {0, 0, kVRAMWidth, kVRAMHeight},
        {0, 17, kVRAMWidth, 23},
        {3, 5, 321, 19},
        {1, 0, 1, 1},
        {7, 2, 63, 3},
        {7, 2, 65, 3},
    }};
    const std::array<std::uint16_t, 4> words{{0x0000U, 0xFFFFU, 0x1234U, 0xABCDU}};

    for (const SDL_Rect& r : rects)
    {
        for (const std::uint16_t w : words)
        {
            verify_fill(r, w);
        }
    }
    // Empty rect is a no-op.
    verify_fill({10, 10, 0, 5}, 0x1234U);

    // Explicitly exercise scalar fallback dispatch too.
    core::os::SetCPUFeatures({});
    verify_fill({3, 5, 137, 7}, 0x1234U);
    core::os::SetCPUFeatures(saved_cpu);

    targets.rgb24_shadow = saved_shadow;
    targets.rgb24_shadow_valid = saved_valid;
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
    CHECK(platform::gfx::detail::AutoInternalResCap(16384, true) == 2U);
    CHECK(platform::gfx::IsHandheldApuAdapter("AMD Custom GPU 0405 (RADV VANGOGH)", "radv"));
    CHECK(platform::gfx::IsHandheldApuAdapter("AMD Custom GPU 0932 (RADV SEPHIROTH)", "radv"));
    CHECK(platform::gfx::IsHandheldApuAdapter("AMD Radeon Graphics (RADV PHOENIX)", "radv"));
    CHECK(!platform::gfx::IsHandheldApuAdapter("NVIDIA GeForce RTX 5090", "nvidia"));
    CHECK(ResolveAutoInternalResScale(1280, 800, 384, 240, AspectMode::Fit, 2U) == 2U);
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
    gpu.present.widescreen.dirty = false;
    platform::gfx::detail::GPUNotifyWindowResized(2560, 1080);
    CHECK((gpu.present.display_target_dirty && gpu.present.widescreen.dirty));
    gpu.present.display_target_dirty = false;
    gpu.present.widescreen.dirty = false;
    platform::gfx::detail::GPUNotifyDisplayChanged();
    CHECK((gpu.present.display_target_dirty && gpu.present.widescreen.dirty));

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

struct ClippedOverlay final : IOverlayHooks
{
    static constexpr float kScale = 1.75F;
    static constexpr float kWidth = 640.0F / kScale;
    std::uint64_t visible = 0;

    void OnInit(WindowHandle window, GpuDeviceHandle device) override
    {
        if (device.kind == GpuDeviceHandle::Kind::Renderer2D)
        {
            const auto format = HostOs().SwapchainTextureFormat(device, window);
            CHECK(format == kTextureFormatInvalid);
            renderer = OpenUi2dRenderer(device, format);
        }
        CHECK(renderer != nullptr);
    }

    void OnFrame() override {}

    bool OnPrepare(OverlayPass pass) override
    {
        visible = pass.game_frame;
        CHECK(pass.format == kTextureFormatInvalid);
        static constexpr std::uint32_t kBlack = 0xFF000000U;
        static constexpr std::array<UI2dVertex, 3> kTriangle{{
            {.col = kBlack},
            {.x = kWidth * 2.0F, .col = kBlack},
            {.y = 2.0F, .col = kBlack},
        }};
        static constexpr std::array<std::uint32_t, 3> kIndices{0U, 1U, 2U};
        if (renderer)
        {
            renderer->Prepare(pass.commands, kTriangle, kIndices);
        }
        return renderer != nullptr;
    }

    void OnRender(CommandBufferHandle cmd, RenderPassHandle pass) override
    {
        // The inverse scale round trip moves these edges in opposite directions by one ULP.
        constexpr std::array parts{UI2dDrawCmd{.clip_x1 = 228.0F / kScale,
                                               .clip_y1 = 1.0F,
                                               .elem_count = 3U,
                                               .shared_edges = true},
                                   UI2dDrawCmd{.clip_x0 = 234.0F / kScale,
                                               .clip_x1 = kWidth / 2.0F,
                                               .clip_y1 = 1.0F,
                                               .elem_count = 3U,
                                               .shared_edges = true}};
        renderer->Render(cmd, pass, kWidth, 1.0F, 640.0F, 240.0F, parts);
    }

    void OnDestroy() override { renderer.reset(); }

    std::unique_ptr<IUi2dRenderer> renderer;
};

void CheckClippedOverlay(IHostVideo& video, const auto& red)
{
    ClippedOverlay overlay;
    video.AttachOverlay(&overlay);
    const auto top = video.Pages().Pending();
    video.Pages().Submit(0);
    video.Pages().Submit(240);
    video.Present(true);
    CHECK(overlay.visible == top);
    CHECK(red(8, 120) < 16U);
    for (int x = 227; x <= 234; ++x)
    {
        CHECK((x == 227 || x == 234 ? red(x, 120) < 16U : red(x, 120) > 200U));
    }
    CHECK(red(631, 120) > 200U);
    video.AttachOverlay(nullptr);
}

Uint8 ReadWindowRed(SDL_Window* window, SDL_Renderer* renderer, int x, int y)
{
    const SDL_Rect px{x, y, 1, 1};
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> sample{
        renderer ? SDL_RenderReadPixels(renderer, &px) : nullptr, SDL_DestroySurface};
    auto* surface = renderer ? sample.get() : SDL_GetWindowSurface(window);
    SDL_Color color{};
    CHECK(surface != nullptr);
    if (surface)
    {
        CHECK(SDL_ReadSurfacePixel(surface, renderer ? 0 : x, renderer ? 0 : y, &color.r, &color.g,
                                   &color.b, &color.a));
    }
    return color.r;
}

TEST_CASE("software_video: scanout clips the overlay and respects aspect ratio and shake")
{
    const std::optional<RendererMode> prev_pref = PreferredRenderer();
    const AspectMode prev_mode = GetVideoConfigSnapshot().aspect_mode;
    const auto restore = core::memory::MakeScopeExit(
        [prev_pref, prev_mode, headless = IsHeadlessMode()]
        {
            SetScreenShakeOffset(0.0F, 0.0F);
            SetAspectMode(static_cast<int>(prev_mode));
            ShutdownPlatform();
            SetPreferredRenderer(prev_pref);
            SetHeadlessMode(headless);
        });
    PreferOffscreenVideo();
    SetHeadlessMode(false);
    SetPreferredRenderer(RendererMode::Software);
    if (!InitPlatform())
    {
        return;
    }
    CHECK(SoftwareRendering());
    auto* win = static_cast<SDL_Window*>(HostWindowHandle().value);
    CHECK(win != nullptr);
    if (!win)
    {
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

    const auto read_red = [win, renderer = SDL_GetRenderer(win)](int x, int y)
    { return ReadWindowRed(win, renderer, x, y); };

    SetScreenShakeOffset(0.0F, 0.0F);

    SetAspectMode(static_cast<int>(AspectMode::Stretch));
    sw.Present(true);
    CHECK(read_red(8, 120) > 200U);
    CHECK(read_red(631, 120) > 200U);

    CheckClippedOverlay(sw, read_red);
    sw.Present(true);
    CHECK(read_red(8, 120) > 200U);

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
}

TEST_CASE("rgb24_transition: entry zeros shadow and exit disables wide during rgb24")
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    const bool prev_rgb24 = gpu.display_rgb24;
    const int prev_x = gpu.disp_x;
    const int prev_y = gpu.disp_y;
    const int prev_w = gpu.disp_w;
    const int prev_h = gpu.disp_h;
    const bool prev_on = gpu.disp_on;
    const int prev_extra = psx::WidescreenHostExtraCols();

    gpu.disp_x = 0;
    gpu.disp_y = 0;
    gpu.disp_w = 320;
    gpu.disp_h = 240;
    gpu.disp_on = true;
    psx::SetWidescreenHostExtraCols(64);

    // Non-RGB24 allows wide display; RGB24 forbids it.
    gpu.display_rgb24 = false;
    CHECK(platform::gfx::detail::CanUseWideDisplay(gpu));
    CHECK(platform::gfx::detail::CanDropDisplayTargetsForWide());

    // Pre-fill shadow with non-zero stale 15-bit pixels before RGB24 entry.
    gpu.targets.rgb24_shadow.assign(platform::gfx::detail::kVRAMPixels, 0x7FFFU);
    gpu.targets.rgb24_shadow_valid = true;

    gpu.display_rgb24 = true;
    platform::gfx::detail::TransitionDisplayColorMode(gpu, false);
    CHECK(!platform::gfx::detail::CanUseWideDisplay(gpu));
    CHECK(!platform::gfx::detail::CanDropDisplayTargetsForWide());
    CHECK(gpu.targets.rgb24_shadow_valid);
    CHECK(gpu.targets.rgb24_shadow[0] == 0U);
    CHECK(gpu.targets.rgb24_dirty);
    CHECK(platform::gfx::detail::ResolvePresentTargetKind(gpu, true) ==
          platform::gfx::PresentTargetKind::Rgb24Native);

    // Exit RGB24 returns to normal target selection and syncs shadow need.
    gpu.display_rgb24 = false;
    platform::gfx::detail::TransitionDisplayColorMode(gpu, true);
    CHECK(platform::gfx::detail::CanUseWideDisplay(gpu));

    gpu.display_rgb24 = prev_rgb24;
    gpu.disp_x = prev_x;
    gpu.disp_y = prev_y;
    gpu.disp_w = prev_w;
    gpu.disp_h = prev_h;
    gpu.disp_on = prev_on;
    psx::SetWidescreenHostExtraCols(prev_extra);
}

TEST_CASE("video: FrameReplayLog::RecordLoadImage safely copies odd pixel counts")
{
    using namespace platform::gfx::detail;
    FrameReplayLog log;
    log.BeginDisplayFrame();
    const std::array<std::uint16_t, 3> odd_px{0x1234U, 0x5678U, 0x9ABCU};
    const psx::VideoRect rect{10, 20, 3, 1};
    log.RecordLoadImage(rect, odd_px);
    log.RecordLoadImage({0, 0, 0, 0}, {});
    log.BeginDisplayFrame();
    CHECK(log.CanReplay());
    int load_count = 0;
    log.ForEachReplayCommand(
        [&](const ReplayRecord& rec, std::span<const std::uint32_t> words)
        {
            if (rec.kind == ReplayCommandKind::Load)
            {
                ++load_count;
                CHECK(rec.data.load.rect.w == 3);
                CHECK(rec.data.load.rect.h == 1);
                CHECK(words.size() == 2U);
                if (words.size() == 2U)
                {
                    CHECK((words[0] & 0xFFFFU) == 0x1234U);
                    CHECK((words[0] >> 16U) == 0x5678U);
                    CHECK((words[1] & 0xFFFFU) == 0x9ABCU);
                    CHECK((words[1] >> 16U) == 0U);
                }
            }
        });
    CHECK(load_count == 1);
}

TEST_CASE("video: adapter profiles bound shared memory and per-frame work")
{
    using platform::gfx::detail::ResolveGpuExecutionPolicy;
    const auto policy = [](const char* name, const char* driver = "")
    {
        GpuFeatureCapabilities caps{};
        caps.adapter = ClassifyGpuAdapter(name, driver);
        caps.tier = platform::gfx::detail::ClassifyGpuTier(caps);
        return ResolveGpuExecutionPolicy(caps, 16384);
    };
    for (const auto* name : {"Intel(R) Arc(TM) Graphics (MTL)", "Intel Arc 140V",
                             "Intel Meteor Lake", "Intel Lunar Lake", "Intel Arrow Lake"})
    {
        CHECK(ClassifyGpuAdapter(name, "") == GpuAdapterClass::Integrated);
        CHECK_FALSE(policy(name).cycle_transient_targets);
    }
    for (const auto* name : {"Apple M3 Pro", "Apple M4 Max", "Apple GPU"})
    {
        CHECK(ClassifyGpuAdapter(name, "") == GpuAdapterClass::PerformanceApu);
        CHECK_FALSE(platform::gfx::IsLowPowerIgpuAdapter(name, ""));
        const auto apple = policy(name);
        CHECK(apple.auto_res_cap == 4U);
        CHECK_FALSE(apple.cycle_transient_targets);
    }
    for (const auto* name : {"Intel(R) Arc(TM) A770", "Intel Arc B580", "Radeon RX 7800 XT"})
    {
        CHECK(policy(name).cycle_transient_targets);
    }
    const auto deck = policy("AMD Custom GPU 0932", "RADV SEPHIROTH");
    CHECK(deck.auto_res_cap == 2U);
    CHECK_FALSE(deck.cycle_transient_targets);
    for (const auto* name : {"AMD Radeon 780M", "AMD Ryzen Z1 Extreme"})
    {
        const auto apu = policy(name);
        CHECK(apu.auto_res_cap == 4U);
        CHECK(apu.texture_misses > deck.texture_misses);
        CHECK(apu.trace_steps > deck.trace_steps);
        CHECK_FALSE(apu.cycle_transient_targets);
    }
    for (const auto* name : {"V3D 7.1", "panfrost", "RADV Mendocino", "AMD Radeon 610M"})
    {
        CHECK(ClassifyGpuAdapter(name, "") == GpuAdapterClass::Basic);
        CHECK(policy(name).auto_res_cap == 1U);
        CHECK(policy(name).texture_budget < deck.texture_budget);
    }
    {
        GpuFeatureCapabilities raphael{};
        raphael.adapter =
            ClassifyGpuAdapter("AMD Ryzen 9 9950X3D (RADV RAPHAEL_MENDOCINO)", "radv");
        CHECK(raphael.adapter == GpuAdapterClass::Basic);
        raphael.tier = platform::gfx::detail::ClassifyGpuTier(raphael);
        CHECK(raphael.tier == GpuFeatureTier::Standard);
        const auto raphael_policy = ResolveGpuExecutionPolicy(raphael, 16384);
        CHECK(raphael_policy.auto_res_cap == 1U);
        CHECK(raphael_policy.texture_budget < deck.texture_budget);
        RequestedRenderFeatures req{};
        req.radiance_cascades = 1;
        req.bloom = 1;
        const EffectiveRenderFeatures eff = ResolveEffectiveRenderFeatures(req, raphael);
        CHECK(eff.radiance_cascades == 1);
        CHECK(eff.bloom == 1);

        GpuFeatureCapabilities weak_basic = raphael;
        weak_basic.supports_hdr_float = false;
        weak_basic.supports_scene_depth_mrt = false;
        CHECK(platform::gfx::detail::ClassifyGpuTier(weak_basic) == GpuFeatureTier::Basic);
    }
    GpuFeatureCapabilities caps{};
    CHECK(ResolveGpuExecutionPolicy(caps, 8192).edge_format ==
          SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    caps.supports_rg8_target = true;
    CHECK(ResolveGpuExecutionPolicy(caps, 8192).edge_format == SDL_GPU_TEXTUREFORMAT_R8G8_UNORM);
}

TEST_CASE("video: handheld APU suppresses redundant MSAA when post-AA is active")
{
    GpuFeatureCapabilities deck_caps{};
    deck_caps.tier = GpuFeatureTier::Standard;
    deck_caps.is_handheld_apu = true;

    RequestedRenderFeatures both{};
    both.aa_mode = AntiAliasMode::Msaa2x;
    both.post_aa_mode = PostAaMode::Cmaa2;
    const EffectiveRenderFeatures eff_both = ResolveEffectiveRenderFeatures(both, deck_caps);
    CHECK(eff_both.aa_mode == AntiAliasMode::Off);
    CHECK(eff_both.post_aa_mode == PostAaMode::Cmaa2);

    RequestedRenderFeatures msaa_only{};
    msaa_only.aa_mode = AntiAliasMode::Msaa2x;
    msaa_only.post_aa_mode = PostAaMode::None;
    const EffectiveRenderFeatures eff_msaa = ResolveEffectiveRenderFeatures(msaa_only, deck_caps);
    CHECK(eff_msaa.aa_mode == AntiAliasMode::Msaa2x);

    GpuFeatureCapabilities igpu_caps{};
    igpu_caps.tier = GpuFeatureTier::Standard;
    igpu_caps.is_low_power_igpu = true;
    CHECK(ResolveEffectiveRenderFeatures(both, igpu_caps).aa_mode == AntiAliasMode::Off);
    CHECK(IsLowPowerIgpuAdapter("AMD Ryzen 9 9950X3D (RADV RAPHAEL_MENDOCINO)", "radv"));
    CHECK(IsLowPowerIgpuAdapter("Intel(R) UHD Graphics 620", "anv"));
    CHECK(!IsLowPowerIgpuAdapter("NVIDIA GeForce RTX 5090", "NVIDIA"));
    CHECK(!IsLowPowerIgpuAdapter("AMD Radeon RX 7900 XTX", "radv"));
    CHECK(platform::gfx::detail::AutoInternalResCap(16384, true, false) == 2U);
    CHECK(platform::gfx::detail::AutoInternalResCap(16384, false, true) == 1U);
}

TEST_CASE("video: HeadlessVideo guards null/empty transfers and preserves top-to-bottom MoveImage")
{
    const auto v = psx::MakeHeadlessVideo();
    CHECK(v != nullptr);
    if (!v)
    {
        return;
    }
    v->LoadImage({0, 0, 4, 2}, nullptr);
    v->LoadImage({0, 0, 0, 2}, nullptr);
    v->StoreImage({0, 0, 4, 2}, nullptr);
    std::array<std::uint32_t, 2> row0{0x22221111U, 0x44443333U};
    std::array<std::uint32_t, 2> row1{0x66665555U, 0x88887777U};
    v->LoadImage({0, 0, 4, 1}, row0.data());
    v->LoadImage({0, 1, 4, 1}, row1.data());
    // Overlapping downward MoveImage (y=0 -> y=1, h=2) copies row-by-row top-to-bottom (PS1 GPU).
    v->MoveImage({0, 0, 4, 2}, 0, 1);
    std::array<std::uint32_t, 4> out{};
    v->StoreImage({0, 1, 4, 2}, out.data());
    CHECK((out[0] == 0x22221111U && out[1] == 0x44443333U));
    CHECK((out[2] == 0x22221111U && out[3] == 0x44443333U));
    core::os::SleepPreciseNs(0);
    core::os::SleepPreciseNs(-100);
}

TEST_CASE("video: gameplay keeps weather across phase changes")
{
    using namespace platform::gfx::detail;
    auto gpu = std::make_unique<GPUContext>();

    SetWeatherVanillaDisabled(false);
    CHECK(EmitParticles({.count = 1U, .speed = 0.0F, .life_sec = 2.0F}) == 1U);
    FieldEnvironment field{};
    for (const auto region : {SceneRoad, SceneOutdoorBattle, SceneRoad, SceneMap, SceneCamp})
    {
        field.region = region;
        gpu->present.last_weather_tick.reset();
        StepSceneParticles(*gpu, field, 320);
        CHECK(ActiveParticleCount() == 1U);
        ++field.frame;
    }
    ResetTransientSceneEffects(*gpu);
    CHECK(ActiveParticleCount() == 0U);
    CHECK_FALSE(gpu->present.cam_delta_valid);
    CHECK_FALSE(gpu->present.last_weather_tick);
}

void CheckLampCoverage(FixtureList& fixtures, const FieldEnvironment& field,
                       platform::gfx::detail::LightView& view)
{
    using namespace platform::gfx::detail;
    auto& lamp = fixtures.lights.front();
    lamp = {.x = 100.0F,
            .y = -11.0F,
            .view_z = 5060.0F,
            .radius = 64.0F,
            .strength = 1.25F,
            .color = kWarmFixture,
            .foot = {104.0F, 41.0F, 5205.0F},
            .motion = {.kind = FixtureKind::Lamp}};
    fixtures.count = 1U;
    const auto& pool = view.lights.ground.front();
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(pool.source[3] == lamp.strength);
    // Both the wick and its base can leave the frame before the pool does.
    lamp.y -= 60.0F;
    lamp.foot.y -= 60.0F;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(pool.foot[1] < 0.0F);
    CHECK(pool.foot[1] + pool.foot[3] > 0.0F);
    CHECK(pool.source[3] == lamp.strength);
    lamp.y -= 2.0F * lamp.radius;
    lamp.foot.y -= 2.0F * lamp.radius;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d_count == 0U);
    CHECK(pool.source[3] == 0.0F);
}

void CheckLampSelection(FixtureList& fixtures, const FieldEnvironment& field,
                        platform::gfx::detail::LightView& view)
{
    using namespace platform::gfx::detail;
    // The nearest mount arrives last. Two equally distant lamps compete
    // for the final channel, independent of primitive submission order.
    constexpr std::array<float, 4> kOffsets{-80.0F, 80.0F, 40.0F, 0.0F};
    fixtures.count = kOffsets.size();
    for (std::size_t i = 0; i < fixtures.count; ++i)
    {
        const float x = static_cast<float>(field.foot_x) + kOffsets[i];
        fixtures.lights[i] = {.id = static_cast<std::uint32_t>(fixtures.count - i),
                              .x = x,
                              .y = 50.0F,
                              .view_z = field.foot_view_z,
                              .radius = 64.0F,
                              .strength = 1.0F,
                              .color = kWarmFixture,
                              .foot = {x, 98.0F, field.foot_view_z}};
    }
    ResetLocalLightTracker();
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    const auto pools = view.lights.ground;
    const auto& pool = view.lights.ground.front();
    const auto nearest = static_cast<float>(field.foot_x + (WideLogicalWidth() - 320) / 2);
    CHECK(pool.foot[0] == nearest);
    CHECK(view.local_3d.back().x == nearest + 80.0F);
    std::ranges::reverse(std::span{fixtures.lights}.first(fixtures.count));
    ResetLocalLightTracker();
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.lights.ground == pools);
    CHECK(view.local_3d.back().x == nearest + 80.0F);
    fixtures.lights.front().foot = {};
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d.front().x == nearest);
    CHECK(view.lights.ground.back().source[3] > 0.0F);
    CHECK(pool.foot[0] == nearest + 40.0F);
    fixtures.count = 1U;
}

TEST_CASE("video: projected fixtures cast one local shadow without adding diffuse energy twice")
{
    using namespace platform::gfx::detail;
    auto& gpu = ActiveGPU();
    auto& page = gpu.present.pages[1];
    const auto old_page = page;
    const auto old_details = gpu.present.light_controls.diorama_details;
    const auto old_quality = gpu.present.radiance_cascades;
    const auto old_headless = gpu.res.headless_mode;
    const auto restore = core::memory::MakeScopeExit(
        [&]
        {
            page = old_page;
            gpu.present.light_controls.diorama_details = old_details;
            gpu.present.radiance_cascades = old_quality;
            gpu.res.headless_mode = old_headless;
            ResetLocalLightTracker();
        });
    auto local = std::make_unique<GPUContext>();
    local->present.radiance_cascades = 2;
    local->present.light_controls.diorama_details = true;
    local->batch.scissor = {0, 240, 320, 240};
    local->draw_offset_x = 8;
    local->draw_offset_y = 242;
    auto& draw_page = local->present.pages[1];
    FieldEnvironment field{};
    field.region = SceneMine;
    field.frame = 2;
    field.foot_x = 122;
    field.foot_y = 98;
    field.foot_view_z = 3710.0F;
    draw_page.BeginLight(field, true);
    constexpr std::uint16_t kWickPage = 0x1BU;
    constexpr std::uint16_t kWickPalette = 0x78C7U;
    std::array<GPUVertex, 4> quad{};
    quad.fill({.clut = kWickPalette,
               .tpage = kWickPage,
               .r = 128,
               .g = 128,
               .b = 128,
               .a = 253,
               .u_min = 240,
               .v_min = 20,
               .u_max = 248,
               .v_max = 31});
    CHECK(IsLantern(quad.front()));
    auto street = quad.front();
    street.u_max = 247;
    street.v_min = 8;
    street.v_max = 15;
    CHECK(IsLantern(street));
    street.v_min = 16;
    street.v_max = 23;
    CHECK_FALSE(IsLantern(street));
    QueueFixture(*local, quad, true);
    CHECK(local->batch.fixtures.empty());
    local->motion_state.motion.owner.name = 1ULL << 32U;
    for (auto& vertex : quad)
    {
        vertex.u_max = 247;
        vertex.v_min = 8;
        vertex.v_max = 15;
        vertex.projected = {96.0F, 66.0F, 3100.0F};
    }
    // The Whelp and Garr views share the brass cage and warm palette entries.
    // The extinguished cage no longer addresses any of those entries.
    constexpr std::uint16_t kAmber = 28U | (18U << 5U) | (6U << 10U);
    constexpr int kWickPaletteX = 7 * 16;
    constexpr int kWickPaletteY = kWickPalette >> 6U;
    constexpr int kGlassX = 11 * 64 + 240 / 4;
    constexpr int kGlassY = 256 + 8;
    constexpr int kGlassRow = (kGlassY + 7) * kVRAMWidth + kGlassX;
    constexpr std::uint16_t kLastAmber = 3U << 12U;
    auto& targets = local->targets;
    targets.rgb24_shadow.assign(kVRAMPixels, 0U);
    targets.shadow_valid_tiles.fill(~0ULL);
    targets.rgb24_shadow[kWickPaletteY * kVRAMWidth + kWickPaletteX + 3] = kAmber;
    targets.rgb24_shadow[kGlassRow + 2] = 3U;
    QueueFixture(*local, quad, true);
    CHECK(local->batch.fixtures.empty());

    local->present.render_overrides_any = true;
    // Two neighboring wicks share a replacement. Only the exact native
    // window under this face may feed its projected light.
    constexpr std::uint32_t kBlueMask = 0x7FFF0000U;
    constexpr std::uint32_t kRedMask = 0x400000FFU;
    constexpr std::uint32_t kStpWhite = 0x80FFFFFFU;
    constexpr std::uint32_t kBlack = 0x7F000000U;
    constexpr std::uint32_t kBlue = 0x0000FFU;
    constexpr std::uint32_t kRed = 0xFF0000U;
    std::array<std::uint32_t, 16 * 8> mask{};
    mask[0] = kStpWhite;
    mask[1] = kBlack;
    mask[8] = kBlueMask;
    local->batch.batch_tex_runs.push_back(
        {.index_count = 6U, .texel_rect = {240, 8, 16, 8}, .emission = mask});
    local->batch.vertices[0] = quad.front();
    local->batch.indices[0] = 0U;
    std::array rules{RenderVRAMLightRule{.page = kWickPage, .clut = kWickPalette, .gain = 0.0F}};
    const auto sample_lamp = [&]()
    {
        local->batch.index_count = 0U;
        QueueFixture(*local, quad, true);
        local->batch.index_count = 6U;
        CollectFixtures(*local, rules);
    };
    sample_lamp();
    CHECK(draw_page.fixtures.count == 0U);
    mask[7 * 16 + 7] = kRedMask;
    sample_lamp();
    CHECK(draw_page.fixtures.count == 1U);
    const auto red_wick = draw_page.fixtures.lights[0];
    CHECK(red_wick.color == kRed);
    CHECK(red_wick.strength > 0.0F);
    constexpr std::uint32_t kMirrorOffset = 0x0008FFF7U;
    local->batch.vertices[0].twin = kMirrorOffset;
    // Different paint on the two halves of one wick must not spend two shadow slots.
    sample_lamp();
    CHECK(draw_page.fixtures.count == 1U);
    const auto blue_wick = draw_page.fixtures.lights[0];
    CHECK(blue_wick.color == kBlue);
    CHECK(blue_wick.view_z == red_wick.view_z);
    CHECK(blue_wick.strength == doctest::Approx(red_wick.strength * (127.0 / 64.0)));
    local->batch.vertices[0].twin = kDefaultTwin;
    sample_lamp();
    CHECK(draw_page.fixtures.count == 1U);
    CHECK(draw_page.fixtures.lights[0].color == kBlue);
    for (auto& vertex : quad)
    {
        vertex.projected.depth += 300.0F;
    }
    sample_lamp();
    CHECK(draw_page.fixtures.count == 2U);
    for (auto& vertex : quad)
    {
        vertex.projected.depth -= 300.0F;
    }
    local->batch.batch_tex_runs.front().emission = {};
    draw_page.fixtures.count = 0U;
    local->batch.index_count = 0U;
    local->batch.vertices[0] = quad.front();
    local->batch.indices[0] = 0U;
    QueueFixture(*local, quad, true);
    local->batch.index_count = 6U;
    CollectFixtures(*local, rules);
    CHECK(draw_page.fixtures.count == 0U);
    rules.front().color_rgb = kBlue;
    rules.front().gain = 0.5F;
    sample_lamp();
    CHECK(draw_page.fixtures.count == 1U);
    CHECK(draw_page.fixtures.lights[0].color == kBlue);
    CHECK(draw_page.fixtures.lights[0].strength == doctest::Approx(blue_wick.strength * 0.5F));
    draw_page.fixtures.count = 0U;
    rules.front().gain = 0.0F;
    local->batch.index_count = 0U;
    rules.front().battle_only = true;
    sample_lamp();
    CHECK(draw_page.fixtures.count == 0U);
    // A window can address the adjacent flame even on a dark native face.
    local->batch.vertices[0].twin = kMirrorOffset;
    sample_lamp();
    CHECK(draw_page.fixtures.count == 1U);
    draw_page.fixtures.count = 0U;
    local->batch.vertices[0].twin = kDefaultTwin;
    targets.rgb24_shadow[kGlassRow + 1] = kLastAmber;
    constexpr SDL_Rect palette{kWickPaletteX, kWickPaletteY, 16, 1};
    ClearTileBits(targets.shadow_valid_tiles, palette);
    sample_lamp();
    CHECK(draw_page.fixtures.count == 0U);
    MarkTileBits(targets.shadow_valid_tiles, palette);
    constexpr SDL_Rect glass{kGlassX, kGlassY, 2, 8};
    ClearTileBits(targets.shadow_valid_tiles, glass);
    sample_lamp();
    CHECK(draw_page.fixtures.count == 0U);
    MarkTileBits(targets.shadow_valid_tiles, glass);
    local->batch.index_count = 0U;
    QueueFixture(*local, quad, true);
    local->batch.index_count = 6U;
    CollectFixtures(*local, rules);
    CHECK(draw_page.fixtures.count == 1U);
    local->batch.index_count = 0U;
    QueueFixture(*local, quad, true);
    CollectFixtures(*local);
    CHECK(draw_page.fixtures.count == 1U);
    local->present.render_overrides_any = false;
    // The post can arrive after the glass and across a batch flush.
    auto post = quad;
    for (auto& vertex : post)
    {
        vertex.a = kLightRaisedAlpha;
        vertex.u = vertex.u_min = 252;
        vertex.u_max = 255;
        vertex.v_min = 0;
        vertex.v = vertex.v_max = 39;
        vertex.projected = {92.0F, 138.0F, 3240.0F};
    }
    QueueFixture(*local, post, false);
    QueueFixture(*local, post, false);
    CHECK(draw_page.post_count == 1U);
    CHECK(local->batch.fixtures.empty());
    draw_page.projection_valid = true;
    page.MirrorFrom(draw_page);
    draw_page.ClearLightAndReveal();
    CHECK(draw_page.fixtures.count == 0U);
    CHECK(draw_page.post_count == 0U);
    draw_page.BeginLight(field, true);

    // Both panes of the suspended cage locate the same centre, without a post.
    auto panes = quad;
    draw_page.environment.light_atlas = SceneAtlasWhelp;
    draw_page.projection_focal = 1000.0F;
    draw_page.projection_valid = true;
    targets.rgb24_shadow[kGlassRow + 12 * kVRAMWidth] = 3U;
    for (const bool side : {false, true})
    {
        for (std::size_t n = 0; n < panes.size(); ++n)
        {
            auto& v = panes[n];
            v.u_max = 248;
            v.v_min = side ? 8 : 20;
            v.v_max = side ? 19 : 31;
            const float edge = (n & 1U) != 0U ? 48.0F : 0.0F;
            const float z = side ? 3976.0F + edge : 3976.0F;
            const float x = side ? 168.0F : 168.0F + edge;
            const float scale = draw_page.projection_focal / z;
            v.projected = {x * scale - 8.0F, (n < 2 ? 56.0F : 104.0F) * scale - 2.0F, z};
        }
        QueueFixture(*local, panes, true);
        CHECK(local->batch.fixtures.size() == 1U);
        const auto& cage = local->batch.fixtures.front();
        CHECK(cage.motion.kind == FixtureKind::Cage);
        CHECK(cage.x == doctest::Approx(48.0F));
        CHECK(cage.y == doctest::Approx(20.0F));
        CHECK(cage.view_z == doctest::Approx(4000.0F));
        CHECK(cage.radius == doctest::Approx(6.0F * kCageRange));
        local->batch.fixtures.clear();
    }
    draw_page.environment.light_atlas = field.light_atlas;
    draw_page.projection_focal = 0.0F;
    draw_page.projection_valid = false;

    // Panels meet along their UV seam despite the mirrored extruded geometry.
    constexpr std::uint16_t kPanelPage = 0x95U;
    constexpr std::uint16_t kPanelClut = 0x7900U;
    constexpr std::size_t kPaletteRow = kPanelClut >> 6U;
    auto& pane = local->batch.batch_tex_runs.front();
    for (const int u : {96, 112})
    {
        for (std::size_t n = 0; n < quad.size(); ++n)
        {
            auto& v = quad[n];
            v.tpage = kPanelPage;
            v.clut = kPanelClut;
            v.u_min = static_cast<std::int16_t>(u);
            v.u_max = static_cast<std::int16_t>(u + 15);
            v.v_min = 128;
            v.v_max = 175;
            v.u = (n & 1U) != 0U ? v.u_max : v.u_min;
            v.v = n >= 2U ? v.v_max : v.v_min;
            const bool seam = (n & 1U) == static_cast<std::size_t>(u == 96);
            v.projected.x = seam ? 100.0F : (u == 96 ? 140.0F : 60.0F);
            v.projected.y = n >= 2U ? 110.0F : 70.0F;
        }
        CHECK(IsLantern(quad.front()));
        local->batch.vertices[0] = quad.front();
        auto& amber = targets.rgb24_shadow[kPaletteRow * kVRAMWidth];
        amber = 0U;
        QueueFixture(*local, quad, true);
        CHECK(local->batch.fixtures.empty());
        if (u == 96)
        {
            local->present.render_overrides_any = true;
            // The mine submits a full page of dark timber before lit glass.
            // Only the last panel receives a replacement mask.
            local->batch.index_count = 0;
            for (std::size_t n = 0; n <= FixtureList::kCapacity; ++n)
            {
                QueueFixture(*local, quad, true);
                local->batch.indices[local->batch.index_count] = 0;
                pane.first_index = static_cast<std::uint32_t>(local->batch.index_count);
                local->batch.index_count += 6U;
            }
            pane.texel_rect = {u, 128, 16, 8};
            mask.fill(kBlueMask);
            pane.emission = mask;
            CollectFixtures(*local);
            pane.first_index = 0U;
            CHECK(draw_page.fixtures.count == 1U);
            CHECK(draw_page.fixtures.lights[0].color == kBlue);
            pane.emission = {};
            local->present.render_overrides_any = false;
            draw_page.fixtures.count = 0U;
        }
        amber = kAmber;
        sample_lamp();
        CHECK(draw_page.fixtures.count == 1U);
    }
    local->batch.index_count = 0U;
    CHECK(draw_page.fixtures.count == 1U);
    CHECK(draw_page.fixtures.lights[0].x == 108.0F);
    CHECK(draw_page.fixtures.lights[0].y == 82.0F);
    CHECK(draw_page.fixtures.lights[0].foot.x == 108.0F);
    CHECK(draw_page.fixtures.lights[0].foot.y == 112.0F);
    CHECK(draw_page.fixtures.lights[0].foot.depth == 3100.0F);

    // Plant sparks sharing the mesh palette and ordinary fields using the
    // same texture page cannot accidentally cast a second crystal shadow.
    constexpr std::uint16_t kMeshPage = 0x3BU;
    constexpr std::uint16_t kMeshClut = 0x78C5U;
    quad.fill({.clut = kMeshClut,
               .tpage = kMeshPage,
               .r = 128,
               .g = 128,
               .b = 128,
               .a = 129,
               .u_min = 224,
               .v_min = 48,
               .u_max = 255,
               .v_max = 79,
               .projected = {88.0F, 52.0F, 2750.0F}});
    draw_page.environment.flags = SceneEnvFlagChrysm;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());
    auto& material = draw_page.environment;
    const auto facet_flags = [&]
    {
        return BuildFrameRenderContextUbo(*local, material, {}, 0.25F, {}).sceneFlags &
               kSceneFlagGlassFacets;
    };
    CHECK(facet_flags() == 0U);
    material.emitter_rule_count = 1U;
    material.emitter_rules[0] = {.match = {kMeshPage, kMeshClut,
                                           SceneRuleFlagRequireSemi | SceneRuleFlagGlassFacet,
                                           SceneRuleChromaCrystal},
                                 .uv_rect = {0, 0, 223, 255},
                                 .emit = {},
                                 .extra = {}};
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    quad.front().u_min = 200;
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    quad.front().u_max = 223;
    material.flags = 0;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());
    draw_page.environment.flags = SceneEnvFlagChrysm;
    // Sampling follows the material even when radiance is switched off.
    local->present.radiance_cascades = 0;
    draw_page.light = false;
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    draw_page.light = true;
    quad.front().a = RaisedEffectTag(*local, quad.front());
    CHECK(quad.front().a == kLightGlassAlpha);
    CHECK(facet_flags() == kSceneFlagGlassFacets);
    local->present.radiance_cascades = 2;
    QueueFixture(*local, quad, false);
    CollectFixtures(*local);
    // Chrysm meshes spawn a localized violet crystal fixture while spark strips stay excluded.
    CHECK(draw_page.fixtures.count == 2U);
    constexpr std::uint32_t kVioletFixture = 0xC5A3FFU;
    CHECK(draw_page.fixtures.lights[1].color == kVioletFixture);
    quad.front().a = kSemiAlpha + 1U;
    constexpr std::uint16_t kCampfireClut = 0x78CFU;
    quad.front().clut = kCampfireClut;
    quad.front().u_min = 64;
    quad.front().u_max = 95;
    quad.front().v_min = 80;
    quad.front().v_max = 111;
    // The full-size flames cross at the firepit. A raised brazier uses the
    // same atlas but the bottom of its flame sits on a stand, above the floor.
    for (std::size_t n = 0; n < quad.size(); ++n)
    {
        auto& vertex = quad[n];
        vertex.u = n % 2 == 0 ? 64 : 95;
        vertex.v = n < 2 ? 80 : 111;
        vertex.projected = {n % 2 == 0 ? 60.0F : 116.0F, n < 2 ? 40.0F : 96.0F, 4100.0F};
    }
    draw_page.environment.region = SceneBattle;
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());
    draw_page.environment.region = SceneCamp;
    local->present.light_controls.diorama_details = false;
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    local->present.light_controls.diorama_details = true;
    ++quad.front().u_min;
    CHECK(RaisedEffectTag(*local, quad.front()) == quad.front().a);
    --quad.front().u_min;
    quad.front().a = RaisedEffectTag(*local, quad.front());
    CHECK(quad.front().a == kLightFlameAlpha);
    auto& motion = local->motion_state.motion;
    motion.rendering = true;
    motion.vertices.assign(quad.begin(), quad.end());
    for (auto& vertex : motion.vertices)
    {
        // Halfway into a battle zoom the midpoint stores half-pixel XY,
        // with ordinary camera depth. The mask and light must agree on both.
        vertex.projected = {(vertex.projected.x + 4.0F) * 2.0F, (vertex.projected.y - 6.0F) * 2.0F,
                            3972.0F};
    }
    motion.fractional.valid = true;
    motion.fractional.vertices.resize(4);
    QueueFixture(*local, quad, false);
    motion.rendering = false;
    CHECK(local->batch.fixtures.size() == 1U);
    CollectFixtures(*local);
    CHECK(draw_page.fixtures.count == 3U);
    const auto fire = draw_page.fixtures.lights[2];
    CHECK(fire.foot.x == 96.0F);
    CHECK(fire.foot.y == 98.0F);
    CHECK(fire.foot.depth == 4100.0F);
    auto& scratch = motion.fractional.scratch_vertices;
    scratch.resize(motion.fractional.vertices.size());
    CHECK(SampleFixture(draw_page, motion, fire.motion).source.depth == 0.0F);
    for (auto vertex : quad)
    {
        vertex.projected.x += 8.0F;
        vertex.projected.y -= 3.0F;
        vertex.projected.depth = 3844.0F;
        scratch.push_back(vertex);
    }
    const auto moved = SampleFixture(draw_page, motion, fire.motion);
    CHECK(moved.source.x == 104.0F);
    CHECK(moved.foot.y == 95.0F);
    CHECK(moved.foot.depth == 3844.0F);
    CHECK(moved.radius == 112.0F);
    ++motion.draw_tick;
    CHECK(SampleFixture(draw_page, motion, fire.motion).source.depth == 0.0F);
    --motion.draw_tick;
    draw_page.environment.region = SceneMine;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.size() == 1U);
    CHECK(local->batch.fixtures.front().foot.depth == 0.0F);
    CollectFixtures(*local);
    CHECK(draw_page.fixtures.count == 3U);

    // The two visible halves can have different heights. A camera turn
    // must not move the candle to either wall's centre or add a second ray.
    constexpr std::uint16_t kMarketClut = 0x79C0U;
    draw_page.ClearLightAndReveal();
    draw_page.environment.light_atlas = SceneAtlasMarket;
    for (const int u : {160, 176})
    {
        for (std::size_t n = 0; n < quad.size(); ++n)
        {
            auto& v = quad[n];
            v.tpage = kPanelPage;
            v.clut = kMarketClut;
            v.u_min = static_cast<std::int16_t>(u);
            v.u_max = static_cast<std::int16_t>(u + 15);
            v.v_min = 144;
            v.v_max = u == 160 ? 183 : 167;
            v.u = (n & 1U) != 0U ? v.u_max : v.u_min;
            v.v = n >= 2U ? v.v_max : v.v_min;
            const bool join = (n & 1U) == static_cast<std::size_t>(u == 160);
            v.projected = {join ? 132.0F : (u == 160 ? 108.0F : 156.0F),
                           40.0F + static_cast<float>(v.v - v.v_min), 3100.0F};
        }
        QueueFixture(*local, quad, true);
        CHECK(local->batch.fixtures.size() == 1U);
        const auto& source = local->batch.fixtures.front();
        CHECK(source.x == doctest::Approx(140.0F));
        CHECK(source.y == doctest::Approx(57.5F));
        CHECK(source.view_z == doctest::Approx(3100.0F));
        CHECK(source.foot.x == doctest::Approx(140.0F));
        CHECK(source.foot.y == doctest::Approx(u == 160 ? 81.0F : 65.0F));
        CollectFixtures(*local);
    }
    CHECK(draw_page.fixtures.count == 1U);
    draw_page.environment.light_atlas = SceneAtlasCommon;
    QueueFixture(*local, quad, true);
    CHECK(local->batch.fixtures.empty());

    // Only the two crossing central facets locate the Plant crystal. Both
    // faces share one shadow ray. The decorative shell can be several tiles wide.
    constexpr auto kPlantPage = 0xB5U;
    for (auto& vertex : quad)
    {
        vertex.a = kSemiAlpha + 1U;
        vertex.tpage = kPlantPage;
        vertex.u_min = 0;
        vertex.u_max = 15;
        vertex.v_min = 240;
        vertex.v_max = 255;
    }
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());
    draw_page.ClearLightAndReveal();
    draw_page.environment.light_atlas = SceneAtlasPlant;
    QueueFixture(*local, quad, false);
    QueueFixture(*local, quad, false);
    CollectFixtures(*local);
    // Both crossing Plant crystal facets coalesce into one localized violet fixture.
    CHECK(draw_page.fixtures.count == 1U);
    CHECK(draw_page.fixtures.lights[0].color == kVioletFixture);
    quad.front().v_min = 224;
    quad.front().v_max = 239;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());

    constexpr auto kCandlePage = 0x9BU;
    constexpr auto kCandleClut = 0x7B00U;
    for (std::size_t n = 0; n < quad.size(); ++n)
    {
        auto& vertex = quad[n];
        vertex.a = kSemiAlpha;
        vertex.tpage = kCandlePage;
        vertex.clut = kCandleClut;
        vertex.x = (n & 1U) != 0U ? 75 : 57;
        vertex.y = n >= 2U ? 182 : 155;
        vertex.u_min = 128;
        vertex.u_max = 143;
        vertex.v_min = 232;
        vertex.v_max = 255;
        vertex.u = (n & 1U) != 0U ? vertex.u_max : vertex.u_min;
        vertex.v = n >= 2U ? vertex.v_max : vertex.v_min;
        vertex.projected = {};
    }
    draw_page.environment.light_atlas = SceneAtlasWyndia;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.empty());
    local->motion_state.motion.pending_sprite_depth = 3903.5F;
    QueueFixture(*local, quad, false);
    CHECK(local->batch.fixtures.size() == 1U);
    const auto& candle = local->batch.fixtures.front();
    CHECK(candle.view_z == doctest::Approx(3903.5F));
    CHECK(candle.x == doctest::Approx(74.0F));
    CHECK(candle.foot.y == doctest::Approx(184.0F));

    // The same cell and palette hold a candle at an inn and a shorter oil lamp at the tower.
    constexpr auto kTableClut = 0x7A00U;
    constexpr auto kSharedClut = 0x7A80U;

    struct Mount
    {
        std::int16_t left, top, right, bottom;
        float wick_y;
        std::uint16_t clut = kTableClut;
        std::uint16_t atlas = SceneAtlasTableLights;
    };

    constexpr std::array mounts{
        Mount{128, 232, 143, 255, 162.292F},
        Mount{128, 192, 159, 231, 163.48F},
        Mount{192, 232, 207, 255, 170.5F},
        Mount{128, 232, 143, 255, 162.292F, kSharedClut, SceneAtlasHearth},
        Mount{128, 232, 143, 255, 170.5F, kSharedClut, SceneAtlasOilLamp},
    };
    for (const auto& m : mounts)
    {
        draw_page.environment.light_atlas = m.atlas;
        local->batch.fixtures.clear();
        for (std::size_t n = 0; n < quad.size(); ++n)
        {
            auto& v = quad[n];
            v.u_min = m.left;
            v.u_max = m.right;
            v.v_min = m.top;
            v.v_max = m.bottom;
            v.u = (n & 1U) != 0U ? v.u_max : v.u_min;
            v.v = n >= 2U ? v.v_max : v.v_min;
            v.clut = kCandleClut;
        }
        QueueFixture(*local, quad, false);
        CHECK(local->batch.fixtures.empty());
        for (auto& v : quad)
        {
            v.clut = m.clut;
        }
        QueueFixture(*local, quad, false);
        CHECK(local->batch.fixtures.size() == 1U);
        const auto& mount = local->batch.fixtures.front();
        CHECK(mount.view_z == doctest::Approx(3903.5F));
        CHECK(mount.y == doctest::Approx(m.wick_y));
    }
    local->motion_state.motion.pending_sprite_depth = 0.0F;

    gpu.present.radiance_cascades = 2;
    gpu.present.light_controls.diorama_details = true;
    gpu.res.headless_mode = false;
    LightView view{.ubo = {.tex_h = 244.0F, .dst_w = 1080.0F, .dst_h = 232.0F}};
    // Reflected floor light must not enable projected shadows or direct lamp shading.
    const auto context = BuildFrameRenderContextUbo(gpu, field, view, 0.25F, {});
    CHECK((context.sceneFlags & (kSceneFlagModernLighting | kSceneFlagModernShadows)) == 0U);
    CHECK((context.sceneFlags & kSceneFlagDetails) != 0U);
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d_count == 1U);
    CHECK(view.local_3d[0].x == 104.0F + static_cast<float>((WideLogicalWidth() - 320) / 2));
    CHECK(view.local_3d[0].y == 64.0F);
    CHECK(view.local_3d[0].view_z == 3100.0F);
    CHECK(view.local_3d[0].intensity == page.fixtures.lights[0].strength);
    CHECK(view.lights.header[0] == 0.0F);
    CHECK(view.lights.header[3] == 0.0F);

    const auto mount = view.lights.ground[0];
    CHECK(mount.source[2] == 3100.0F);
    CHECK(mount.foot[0] == view.local_3d[0].x - 4.0F);
    CHECK(mount.foot[1] == 136.0F);
    CHECK(mount.foot[2] == 3240.0F);
    CHECK(mount.foot[3] > 0.0F);
    CHECK(view.local_3d[0].range_px > mount.foot[1] - mount.source[1]);
    ++page.posts[0].id;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.lights.ground[0].source[3] == 0.0F);
    --page.posts[0].id;
    field.region = SceneOutdoor;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true, 0.25F));
    const auto noon = view.lights.ground[0].source[3];
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true, 0.75F));
    CHECK(view.lights.ground[0].source[3] > noon);
    ++field.frame;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    const auto lamp_intensity = view.local_3d[0].intensity;
    ++field.frame;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, false));
    ++field.frame;
    field.region = SceneOutdoorBattle;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d[0].intensity == lamp_intensity);
    field.region = SceneMine;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, false));
    CHECK(view.lights.ground[0].source[3] == 0.0F);

    const auto lantern = page.fixtures;
    CheckLampCoverage(page.fixtures, field, view);
    CheckLampSelection(page.fixtures, field, view);
    page.fixtures.lights[0] = fire;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d_count == 1U);
    CHECK(view.local_3d[0].range_px == doctest::Approx(fire.radius * view.reach));
    CHECK(view.lights.ground[0].foot[2] == fire.foot.depth);
    CHECK(view.lights.ground[0].foot[3] > 0.0F);
    CHECK(view.lights.header[0] == 0.0F);
    // The full sample is also what a restored display page retains.
    CHECK(fire.radius == 112.0F);
    const auto old_midpoint = gpu.motion_state.motion.target_is_midpoint;
    const auto old_tick = gpu.motion_state.motion.draw_tick;
    gpu.motion_state.motion.draw_tick = motion.draw_tick;
    gpu.motion_state.motion.target_is_midpoint = true;
    view.interpolated = true;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d[0].view_z == 3972.0F);
    CHECK(view.local_3d[0].x == 100.0F + static_cast<float>((WideLogicalWidth() - 320) / 2));
    CHECK(view.local_3d[0].y == 60.0F);
    CHECK(view.lights.ground[0].foot[1] == 88.0F);
    CHECK(view.lights.ground[0].foot[2] == 3972.0F);
    gpu.motion_state.motion.target_is_midpoint = old_midpoint;
    gpu.motion_state.motion.draw_tick = old_tick;
    view.interpolated = false;
    CHECK_FALSE(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d[0].view_z == 4100.0F);
    page.fixtures = lantern;

    // A real actor anchor, an unrelated 2D light and an impact share the same
    // scene. Only the actor and impact belong in the 3D dynamic-light prefix.
    const auto screen = UpsertRenderDynamicLight({.x = 122.0F, .y = 98.0F});
    const auto actor = UpsertRenderDynamicLight({.space = LightSpace::Actor});
    const auto impact = UpsertRenderDynamicLight({.x = 122.0F, .y = 94.0F, .spell_derived = true});
    const auto clear = core::memory::MakeScopeExit(
        [&]
        {
            RemoveRenderDynamicLight(screen);
            RemoveRenderDynamicLight(actor);
            RemoveRenderDynamicLight(impact);
        });
    CHECK(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d_count == 2U);
    CHECK(view.lights.header[0] == 3.0F);
    CHECK(view.lights.header[3] == 2.0F);
    CHECK(view.lights.color_pad[0][3] == field.foot_view_z);
    CHECK(view.lights.color_pad[1][3] == field.foot_view_z);
    CHECK(view.lights.color_pad[2][3] == 0.0F);
    const auto intensity = view.local_3d[1].intensity;
    CHECK(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d[1].intensity == intensity);
    ++field.frame;
    CHECK(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d[1].intensity == intensity);

    field.region = SceneBattle;
    field.active_actor_x = 64;
    field.active_actor_y = 68;
    field.active_actor_view_z = 2400.0F;
    field.target_actor_x = 122;
    field.target_actor_y = 106;
    field.target_actor_view_z = 4150.0F;
    field.battle_visual_flags = SceneBattleVisActiveActor | SceneBattleVisTargetActor;
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.local_3d_count == 1U);
    CHECK(view.local_3d[0].view_z == field.active_actor_view_z);
    CHECK(view.lights.header[3] == 2.0F);
    CHECK(view.lights.color_pad[1][3] == field.target_actor_view_z);
    const auto ordinary = view.lights.pos_radius;
    field.active_bmagic_id = 425U;
    field.active_ability_id = 150U;
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.lights.pos_radius[1][2] == ordinary[1][2] * 0.75F);
    CHECK(view.lights.pos_radius[1][3] == ordinary[1][3]);
    CHECK(view.lights.pos_radius[0] == ordinary[0]);
    field.active_bmagic_id = 0U;
    field.active_ability_id = 0U;
    {
        // Even a full buffer of co-located impacts must leave the three
        // persistent shadow channels and their visibility rays unchanged.
        page.fixtures.count = 2U;
        page.fixtures.lights[1] = page.fixtures.lights[0];
        page.fixtures.lights[1].id += 1U;
        page.fixtures.lights[1].x += 40.0F;
        CHECK(PrepareLightEmitters(view, field, true, true));
        CHECK(view.local_3d_count == 3U);
        const auto ao = BuildLightAoModUbo(gpu, field, true, 0.25F, {}, view);
        field.battle_visual_flags |= SceneBattleVisSpellActive;
        field.active_bmagic_id = 1U;
        for (std::size_t i = 0; i < kMaxActiveLightImpulses; ++i)
        {
            CHECK(TriggerRenderLightImpulse({.x = 122.0F, .y = 94.0F, .peak_intensity = 5.0F}) !=
                  0U);
        }
        StepRenderLightImpulses(0.03F);
        CHECK(PrepareLightEmitters(view, field, true, true));
        CHECK(view.lights.header[0] == static_cast<float>(kMaxDynamicLights));
        CHECK(view.local_3d_count == 3U);
        CHECK(BuildLightAoModUbo(gpu, field, true, 0.25F, {}, view) == ao);
        const auto composite =
            BuildLightCompositeModUbo(gpu, field, 0.25F, 1.0F, true, true, true, {}, view);
        CHECK(composite.direct_light_pos[3] == 2.0F);
        CHECK(composite.pos_zr == ao.pos_zr);
        page.fixtures = lantern;
        ClearRenderLightImpulses();
        field.battle_visual_flags = SceneBattleVisActiveActor | SceneBattleVisTargetActor;
        field.active_bmagic_id = 0U;
    }
    field.target_actor_x = 297;
    CHECK(PrepareLightEmitters(view, field, false, true));
    CHECK(view.local_3d_count == 1U);

    // Enclosed stages have no free sun. Deliberate authored keys still work.
    for (auto region : {SceneDefault, SceneMine, SceneCamp, SceneBattle, SceneWoods, SceneRoad,
                        SceneWater, SceneDesert, SceneMap, SceneOutdoor, SceneOutdoorBattle})
    {
        field.region = region;
        const auto ao = BuildLightAoModUbo(gpu, field, true, 0.25F, {}, view);
        CHECK((ao.key[1] < 0.0F) == psx::ReceivesSunlight(region));
        CHECK((ao.volume[3] < -0.5F) == (region == SceneWater));
        CHECK((ao.volume[3] > 0.5F) == (region == SceneMap));
    }
    field.region = SceneMine;
    RenderAtmosphereOverride key{};
    key.sun_azimuth = 0.4F;
    CHECK(BuildLightAoModUbo(gpu, field, true, 0.25F, key, view).key[1] < 0.0F);
    CHECK(PrepareLightEmitters(view, field, true, false));
    CHECK(view.local_3d_count == 0U);
    gpu.present.light_controls.diorama_details = false;
    CHECK(PrepareLightEmitters(view, field, true, true));
    CHECK(view.local_3d_count == 0U);
    CHECK(BuildLightAoModUbo(gpu, field, true, 0.25F, {}, view).key[1] < 0.0F);
}

TEST_CASE("video: the Angel Tower seal has one stationary source across its strips and facets")
{
    using namespace platform::gfx::detail;
    auto gpu = std::make_unique<GPUContext>();
    gpu->present.radiance_cascades = 2;
    gpu->present.light_controls.modern_lighting = true;
    gpu->batch.scissor = {0, 240, 320, 240};
    gpu->draw_offset_y = 240;
    auto& page = gpu->present.pages[1];
    FieldEnvironment field{};
    field.light_atlas = SceneAtlasAngelTower;
    page.BeginLight(field, true);
    page.projection_cx = 160.0F;
    page.projection_cy = 120.0F;
    page.projection_focal = 1000.0F;
    const auto project = [](float x, float y, float z)
    { return ProjectedPoint{160.0F + x * 1000.0F / z, 120.0F + y * 1000.0F / z, z}; };
    constexpr std::uint16_t kSealClut = 0x7980U;
    constexpr std::uint16_t kSealPage = 0xB7U;
    std::array<GPUVertex, 4> quad{};
    quad.fill({.clut = kSealClut,
               .tpage = kSealPage,
               .r = 128,
               .a = 129,
               .u_min = 96,
               .v_min = 64,
               .u_max = 111,
               .v_max = 95});
    quad[0].projected = project(384, 0, 3616);
    quad[1].projected = project(256, -192, 3744);
    quad[2].projected = project(128, -192, 3744);
    quad[3].projected = project(256, 0, 3616);
    QueueFixture(*gpu, quad, false);
    CHECK(gpu->batch.fixtures.empty());
    page.projection_valid = true;
    QueueFixture(*gpu, quad, false);
    CollectFixtures(*gpu);
    CHECK(page.fixtures.count == 1U);
    const auto seal = page.fixtures.lights[0];
    CHECK(seal.x == doctest::Approx(160));
    CHECK(seal.y == doctest::Approx(62.4));
    CHECK(seal.foot.y == doctest::Approx(120));
    CHECK(seal.view_z == doctest::Approx(4000));
    page.fixtures.count = 0;
    quad.fill({.clut = kSealClut, .tpage = kSealPage, .r = 64, .a = 128, .u_max = 95, .v_max = 95});
    quad[0].projected = quad[1].projected = project(0, -576, 4000);
    quad[2].projected = project(384, 0, 3616);
    quad[3].projected = project(-384, 0, 3616);
    CHECK(IsProjectedLightMesh(*gpu, quad.front()));
    page.environment.light_atlas = SceneAtlasCommon;
    CHECK_FALSE(IsProjectedLightMesh(*gpu, quad.front()));
    page.environment.light_atlas = SceneAtlasAngelTower;
    auto overlay = quad.front();
    overlay.projected.depth = 0.0F;
    CHECK_FALSE(IsProjectedLightMesh(*gpu, overlay));
    QueueFixture(*gpu, quad, false);
    quad[2].projected = project(384, 0, 4384);
    quad[3].projected = project(384, 0, 3616);
    QueueFixture(*gpu, quad, false);
    CHECK(gpu->batch.fixtures.size() == 2U);
    CollectFixtures(*gpu);
    CHECK(page.fixtures.count == 1U);
    const auto& spin = page.fixtures.lights[0];
    CHECK(spin.x == doctest::Approx(seal.x));
    CHECK(spin.y == doctest::Approx(seal.y));
    CHECK(spin.strength == seal.strength);
    page.fixtures.count = 0;
    quad.front().r = 32;
    QueueFixture(*gpu, quad, false);
    CollectFixtures(*gpu);
    CHECK(page.fixtures.count == 1U);
    CHECK(page.fixtures.lights[0].strength == doctest::Approx(seal.strength * 0.5F));
    quad.front().r = 0;
    QueueFixture(*gpu, quad, false);
    CHECK(gpu->batch.fixtures.empty());
}

TEST_CASE("video: atmosphere lighting profile and fog adapt coherently to solar arc and weather")
{
    using namespace platform::gfx::detail;
    const auto base = ResolveAtmosphereLightingProfile(-1.0F, 0, 0, SceneOutdoor, false);
    CHECK(base.key_elevation == doctest::Approx(0.78F));
    CHECK(base.key_angular_radius == doctest::Approx(0.075F));
    CHECK(base.shadow_strength_mult == doctest::Approx(1.0F));
    CHECK(base.wetness == doctest::Approx(0.0F));

    const auto encounter = ResolveAtmosphereLightingProfile(-1.0F, 0, 0, SceneOutdoorBattle, false);
    CHECK(encounter.key_elevation == base.key_elevation);
    const auto room = ResolveAtmosphereLightingProfile(-1.0F, 0, 0, SceneMine, false);
    const auto battle = ResolveAtmosphereLightingProfile(-1.0F, 0, 0, SceneBattle, false);
    CHECK(battle.key_elevation == room.key_elevation);
    CHECK(battle.key_angular_radius == room.key_angular_radius);

    const auto dawn = ResolveAtmosphereLightingProfile(0.02F, 1, 0, SceneOutdoor, false);
    const auto noon = ResolveAtmosphereLightingProfile(0.25F, 2, 0, SceneOutdoor, false);
    CHECK(dawn.key_elevation < noon.key_elevation);

    const auto overcast = ResolveAtmosphereLightingProfile(0.25F, 9, 0, SceneOutdoor, false);
    const auto storm = ResolveAtmosphereLightingProfile(0.25F, 2, 5, SceneOutdoor, false);
    CHECK(overcast.key_angular_radius > noon.key_angular_radius);
    CHECK(overcast.shadow_strength_mult < 1.0F);
    CHECK(storm.shadow_softness_mult > 1.0F);
    CHECK(storm.wetness > 0.8F);

    const auto sunset_a = ResolveAtmosphereLightingProfile(0.49999F, 1, 0, SceneOutdoor, false);
    const auto sunset_b = ResolveAtmosphereLightingProfile(0.50001F, 1, 0, SceneOutdoor, false);
    CHECK(std::abs(sunset_a.key_elevation - sunset_b.key_elevation) < 0.001F);
    CHECK(std::abs(sunset_a.key_angular_radius - sunset_b.key_angular_radius) < 0.001F);
    const auto drizzle = ResolveAtmosphereLightingProfile(0.25F, 2, 9, SceneOutdoor, false);
    const auto blizzard = ResolveAtmosphereLightingProfile(0.25F, 2, 10, SceneOutdoor, false);
    const auto drying = ResolveAtmosphereLightingProfile(0.25F, 2, 11, SceneOutdoor, false, 0.5F);
    const auto dry = ResolveAtmosphereLightingProfile(0.25F, 2, 11, SceneOutdoor, false, 0.0F);
    CHECK(drizzle.wetness > 0.0F);
    CHECK(drizzle.wetness < storm.wetness);
    CHECK(blizzard.shadow_softness_mult > drizzle.shadow_softness_mult);
    CHECK(drying.wetness > dry.wetness);
    CHECK(dry.wetness == 0.0F);
    CHECK(dry.shadow_strength_mult == noon.shadow_strength_mult);

    // Indoor regions never get wet from global outdoor rain.
    const auto indoor_rain = ResolveAtmosphereLightingProfile(-1.0F, 0, 2, SceneMine, false);
    CHECK(indoor_rain.wetness == doctest::Approx(0.0F));

    const RenderAtmosphereOverride no_atmo{};
    const auto fog_off = ResolveAtmosphereFog(0.75F, 4, 5, SceneOutdoor, 0, no_atmo);
    CHECK(fog_off.density == doctest::Approx(0.0F));
    const auto fog_night = ResolveAtmosphereFog(0.75F, 4, 0, SceneOutdoor, 1, no_atmo);
    const auto clearing = ResolveAtmosphereFog(0.75F, 4, 11, SceneOutdoor, 1, no_atmo, 0.0F);
    CHECK(clearing.color_rgb == fog_night.color_rgb);
    CHECK(clearing.density == fog_night.density);
    const auto fog_sand = ResolveAtmosphereFog(0.25F, 2, 7, SceneDesert, 1, no_atmo);
    CHECK(fog_night.color_rgb != 0xA8B8CCU);
    CHECK(fog_sand.color_rgb != fog_night.color_rgb);
    CHECK(fog_sand.density > fog_night.density);
}

} // namespace
