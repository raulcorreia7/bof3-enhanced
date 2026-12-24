#include "console/gpu/video.h"

#include "base/raii.h"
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

namespace platform
{
std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window, const char* renderer_driver,
                                                std::string* active_driver_out);
} // namespace platform

namespace
{
using namespace platform;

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
    gpu.present.vsync_dirty = false;
    ConsumePendingSurfaceResume();
    CHECK(gpu.res.surface_lifecycle.load(std::memory_order_acquire) ==
          SurfaceLifecycleState::Active);
    CHECK(!gpu.res.swapchain_acquire_warned);
    CHECK(gpu.present.vsync_dirty);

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

TEST_CASE("host_skip: zero-GPU visible draws, offscreen VRAM, and readback guard")
{
    using namespace platform::gfx::detail;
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
    const HostSkipState prev_skip_state = gpu.motion_state.host_skip;
    const int prev_disp_x = gpu.disp_x;
    const int prev_disp_y = gpu.disp_y;
    const int prev_disp_w = gpu.disp_w;
    const int prev_disp_h = gpu.disp_h;
    const SDL_Rect prev_scissor = gpu.batch.scissor;

    gpu.disp_x = 0;
    gpu.disp_y = 0;
    gpu.disp_w = 320;
    gpu.disp_h = 240;
    gpu.motion_state.frame_replay.Clear();
    gpu.motion_state.frame_replay.BeginDisplayFrame();
    gpu.motion_state.frame_replay.BeginDisplayFrame();
    gpu.motion_state.host_skip.ClearDirty();
    gpu.motion_state.host_skip.readback_guard_frames = 0U;
    SetHostPresentSkip(true);

    auto push_dummy_tri = [&]
    {
        gpu.batch.vertices[0] = GPUVertex{};
        gpu.batch.vertices[1] = GPUVertex{};
        gpu.batch.vertices[2] = GPUVertex{};
        gpu.batch.indices[0] = 0U;
        gpu.batch.indices[1] = 1U;
        gpu.batch.indices[2] = 2U;
        gpu.batch.vertex_count = 3U;
        gpu.batch.index_count = 3U;
        gpu.batch.pending_box = gpu.batch.scissor;
    };

    // 1. Visible display batch with skip_host=true and CanReplay()==true executes the lightweight
    // canonical 1x path (skipping scaled/wide/lighting host targets) and marks the page dirty.
    gpu.batch.scissor = {0, 0, 320, 240};
    const std::uint32_t batches_before_skip = gpu.present.frame_batches;
    push_dummy_tri();
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before_skip + 1U);
    CHECK(gpu.batch.vertex_count == 0U);
    CHECK(gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(gpu.motion_state.host_skip.IsPageDirty(0U));
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(1U));

    // 2. Off-screen VRAM/CLUT batch with skip_host=true STILL submits to canonical vram_1x.
    gpu.batch.scissor = {512, 0, 16, 16};
    const std::uint32_t batches_before_offscreen = gpu.present.frame_batches;
    push_dummy_tri();
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before_offscreen + 1U);

    // 3. MoveImage and StoreImage overlapping display area raise readback_guard_frames > 0.
    gpu.motion_state.host_skip.readback_guard_frames = 0U;
    const psx::VideoRect disp_rect{0, 0, 64, 64};
    Draw_MoveImage(&disp_rect, 512U, 0U);
    CHECK(gpu.motion_state.host_skip.readback_guard_frames > 0U);

    gpu.motion_state.host_skip.readback_guard_frames = 0U;
    constexpr std::size_t kStoreBufWords = std::size_t{64} * std::size_t{64};
    std::array<GPUPacketWord, kStoreBufWords> store_buf{};
    Draw_StoreImage(&disp_rect, store_buf.data());
    CHECK(gpu.motion_state.host_skip.readback_guard_frames > 0U);
    Draw_ExequeSync();

    // With guard > 0, visible display batch renders canonically instead of skipping.
    gpu.batch.scissor = {0, 0, 320, 240};
    const std::uint32_t batches_before_guarded = gpu.present.frame_batches;
    push_dummy_tri();
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before_guarded + 1U);

    gpu.batch.scissor = prev_scissor;
    gpu.disp_x = prev_disp_x;
    gpu.disp_y = prev_disp_y;
    gpu.disp_w = prev_disp_w;
    gpu.disp_h = prev_disp_h;
    gpu.motion_state.frame_replay.Clear();
    gpu.motion_state.host_skip = prev_skip_state;
    ShutdownPlatform();
}

TEST_CASE("host_skip: double-buffered turbo flip replays dirty displayed page")
{
    using namespace platform::gfx::detail;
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
    auto& video = DefaultVideo();
    SetHostPresentSkip(false);
    ResetGPUForSoftReset();
    gpu.motion_state.host_skip.readback_guard_frames = 0U;
    const psx::VideoDisplayMode mode{.horizontal_resolution = 1U, .vertical_resolution = 0U};
    video.SetDisplayMode(mode);
    video.DisplayEnable(true);

    auto sample_top_left_rgb = [](std::uint8_t& r, std::uint8_t& g, std::uint8_t& b) -> bool
    {
        int w = 0;
        int h = 0;
        const core::UniqueMalloc<unsigned char> px(AllocCapturedFrame(w, h));
        CHECK(px != nullptr);
        CHECK(w >= 320);
        CHECK(h >= 240);
        if (!px || w < 320 || h < 240)
        {
            return false;
        }
        r = px.get()[0];
        g = px.get()[1];
        b = px.get()[2];
        return true;
    };

    const psx::VideoRect page0{0, 0, 320, 240};
    const psx::VideoRect page1{0, 240, 320, 240};

    // Prime double-buffered display pages so frame_replay.CanReplay() is true.
    video.ClearImage(page0, 255U, 0U, 0U);
    video.DisplayArea(0U, 240U);
    video.ClearImage(page1, 0U, 0U, 255U);
    video.DisplayArea(0U, 0U);
    CHECK(gpu.motion_state.frame_replay.CanReplay());

    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    if (sample_top_left_rgb(r, g, b))
    {
        CHECK(r > 200U);
        CHECK(g < 30U);
        CHECK(b < 30U);
    }

    // Skip a turbo VBlank drawing green to page 0.
    SetHostPresentSkip(true);
    video.ClearImage(page0, 0U, 255U, 0U);
    CHECK(gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(gpu.motion_state.host_skip.IsPageDirty(0U));

    // Final VBlank disables skip and flips to page 0; dirty flags must survive DisplayArea.
    SetHostPresentSkip(false);
    video.DisplayArea(0U, 0U);
    CHECK(gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(gpu.motion_state.host_skip.IsPageDirty(0U));

    // Present replays the skipped frame so page 0 shows green instead of stale red.
    video.Present(true);
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(0U));
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(1U));
    if (sample_top_left_rgb(r, g, b))
    {
        CHECK(r < 30U);
        CHECK(g > 200U);
        CHECK(b < 30U);
    }

    // Multi-VBlank flip sequence: page 0 dirty flag survives DisplayArea while page 1 is drawn
    // and presented freshly.
    SetHostPresentSkip(true);
    video.ClearImage(page0, 255U, 0U, 255U);
    CHECK(gpu.motion_state.host_skip.IsPageDirty(0U));
    video.DisplayArea(0U, 240U);
    CHECK(gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(gpu.motion_state.host_skip.IsPageDirty(0U));
    video.ClearImage(page1, 0U, 255U, 255U);
    CHECK(gpu.motion_state.host_skip.IsPageDirty(1U));
    CHECK(gpu.motion_state.host_skip.dirty_pages == SkippedPageState::BothPagesDirty);
    SetHostPresentSkip(false);
    video.DisplayArea(0U, 240U);
    CHECK(gpu.motion_state.host_skip.IsPageDirty(1U));
    video.Present(true);
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(0U));
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(1U));
    if (sample_top_left_rgb(r, g, b))
    {
        CHECK(r < 30U);
        CHECK(g > 200U);
        CHECK(b > 200U);
    }

    // Pausing mid-turbo must also replay dirty skipped frames instead of freezing.
    SetHostPresentSkip(true);
    video.ClearImage(page1, 255U, 255U, 0U);
    CHECK(gpu.motion_state.host_skip.IsPageDirty(1U));
    SetHostPresentSkip(false);
    PresentPausedFrame();
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(1U));
    if (sample_top_left_rgb(r, g, b))
    {
        CHECK(r > 200U);
        CHECK(g > 200U);
        CHECK(b < 30U);
    }

    // Exceeding 2 skipped display frames falls back to syncing canonical vram_1x and clears stale
    // light/reveal/overlay page flags rather than replaying stale command logs.
    SetHostPresentSkip(true);
    video.ClearImage(page1, 0U, 128U, 255U);
    video.DisplayArea(0U, 240U);
    video.DisplayArea(0U, 0U);
    video.DisplayArea(0U, 240U);
    CHECK(gpu.motion_state.host_skip.skipped_display_frames == 3U);
    gpu.present.battle_reveal_pages[1] = true;
    gpu.present.game_ui_pages[1] = true;
    SetHostPresentSkip(false);
    video.Present(true);
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(gpu.motion_state.host_skip.skipped_display_frames == 0U);
    CHECK(!gpu.present.battle_reveal_pages[1]);
    CHECK(!gpu.present.game_ui_pages[1]);

    // Widescreen backdrop suppression on display off, RGB24 FMV, and faded-out black frames.
    const bool prev_disp_on = gpu.disp_on;
    const bool prev_rgb24 = gpu.display_rgb24;
    const bool prev_fade_valid = gpu.present.scene_fade_valid;
    const float prev_fade = gpu.present.scene_fade;
    gpu.disp_on = true;
    gpu.display_rgb24 = false;
    gpu.present.scene_fade_valid = false;
    gpu.present.scene_fade = 1.0F;
    CHECK(!ShouldSuppressWidescreenBackdrop());
    gpu.disp_on = false;
    CHECK(ShouldSuppressWidescreenBackdrop());
    gpu.disp_on = true;
    gpu.display_rgb24 = true;
    CHECK(ShouldSuppressWidescreenBackdrop());
    gpu.display_rgb24 = false;
    gpu.present.scene_fade_valid = true;
    gpu.present.scene_fade = 0.05F;
    CHECK(ShouldSuppressWidescreenBackdrop());
    gpu.present.scene_fade = 0.5F;
    CHECK(!ShouldSuppressWidescreenBackdrop());
    gpu.disp_on = prev_disp_on;
    gpu.display_rgb24 = prev_rgb24;
    gpu.present.scene_fade_valid = prev_fade_valid;
    gpu.present.scene_fade = prev_fade;

    // PrimCommand preserves battle_role across frame replay recording.
    gpu.motion_state.frame_replay.Clear();
    gpu.motion_state.frame_replay.BeginDisplayFrame();
    gpu.motion_state.frame_replay.BeginDisplayFrame();
    gpu.motion_state.frame_replay.Record(PrimCommand{.battle_role = 2U});
    std::uint8_t seen_role = 0U;
    gpu.motion_state.frame_replay.ForEachReplayCommand(
        [&seen_role](const ReplayCommand& cmd, std::span<const std::uint32_t>)
        {
            if (const auto* prim = std::get_if<PrimCommand>(&cmd))
            {
                seen_role = prim->battle_role;
            }
        });
    CHECK(seen_role == 2U);

    // CPU-shadow StoreImage fast path returns exact RGB5551 words with zero GPU readback stall.
    if (gpu.targets.rgb24_shadow_valid)
    {
        const psx::VideoRect shadow_rect{512, 0, 8, 8};
        Draw_ClearImage(&shadow_rect, 255U, 0U, 0U);
        std::array<GPUPacketWord, 32U> out_words{};
        gpu.motion_state.host_skip.readback_guard_frames = 0U;
        Draw_StoreImage(&shadow_rect, out_words.data());
        CHECK(gpu.res.readback_count == 0);
        CHECK(!gpu.res.readback_fence);
        constexpr std::uint32_t kWordLowMask = 0xFFFFU;
        constexpr std::uint32_t kRgb555Red = 0x001FU;
        CHECK((out_words[0] & kWordLowMask) == kRgb555Red);
    }

    ResetGPUForSoftReset();
    ShutdownPlatform();
}

TEST_CASE("host_skip: draws render live when frame_replay cannot replay")
{
    using namespace platform::gfx::detail;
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
    auto& video = DefaultVideo();
    SetHostPresentSkip(false);
    ResetGPUForSoftReset();
    gpu.motion_state.host_skip.readback_guard_frames = 0U;
    CHECK(!gpu.motion_state.frame_replay.CanReplay());
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(0U));
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(1U));

    const psx::VideoDisplayMode mode{.horizontal_resolution = 1U, .vertical_resolution = 0U};
    video.SetDisplayMode(mode);
    video.DisplayEnable(true);
    video.DisplayArea(0U, 0U);
    CHECK(!gpu.motion_state.frame_replay.CanReplay());

    SetHostPresentSkip(true);
    const psx::VideoRect page0{0, 0, 320, 240};
    video.ClearImage(page0, 0U, 0U, 255U);
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());
    CHECK(!gpu.motion_state.host_skip.IsPageDirty(0U));

    int w = 0;
    int h = 0;
    const core::UniqueMalloc<unsigned char> px(AllocCapturedFrame(w, h));
    CHECK(px != nullptr);
    CHECK(w >= 320);
    CHECK(h >= 240);
    if (px && w >= 320 && h >= 240)
    {
        CHECK(px.get()[0] < 30U);
        CHECK(px.get()[1] < 30U);
        CHECK(px.get()[2] > 200U);
    }

    // Geometry flush also renders live instead of dropping when !CanReplay().
    gpu.batch.scissor = {0, 0, 320, 240};
    gpu.batch.vertices[0] = GPUVertex{};
    gpu.batch.vertices[1] = GPUVertex{};
    gpu.batch.vertices[2] = GPUVertex{};
    gpu.batch.indices[0] = 0U;
    gpu.batch.indices[1] = 1U;
    gpu.batch.indices[2] = 2U;
    gpu.batch.vertex_count = 3U;
    gpu.batch.index_count = 3U;
    gpu.batch.pending_box = gpu.batch.scissor;
    const std::uint32_t batches_before = gpu.present.frame_batches;
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before + 1U);
    CHECK(!gpu.motion_state.host_skip.HasAnyDirtyPage());

    SetHostPresentSkip(false);
    ResetGPUForSoftReset();
    ShutdownPlatform();
}

} // namespace
