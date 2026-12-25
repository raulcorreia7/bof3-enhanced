#include "console/gpu/video.h"

#include "base/memory/raii.h"
#include "base/os/cpu.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/sdl/internal.h"
#include "platform/video/sdl/vulkan_device.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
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
            const auto layout =
                ComputePresentLayout(AspectMode::FitCrt, win_w, win_h, {0, 0, disp_w, disp_h},
                                     disp_w, disp_h, ConsoleDisplayAspect(disp_horiz, 240, false));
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
    const auto saved_cpu = core::CPUFeatures();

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
    core::SetCPUFeatures({});
    verify_fill({3, 5, 137, 7}, 0x1234U);
    core::SetCPUFeatures(saved_cpu);

    targets.rgb24_shadow = saved_shadow;
    targets.rgb24_shadow_valid = saved_valid;
}

} // namespace
