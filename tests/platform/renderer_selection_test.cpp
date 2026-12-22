#include "console/gpu/video.h"

#include "platform/video/sdl/internal.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <memory>
#include <optional>
#include <string>

namespace platform
{
std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window, const char* renderer_driver,
                                                std::string* active_driver_out);
} // namespace platform

namespace
{
using namespace platform;

TEST_CASE("renderer_selection: ParseRendererMode accepts canonical names and aliases")
{
    CHECK(ParseRendererMode("auto") == RendererMode::Auto);
    CHECK(ParseRendererMode("AUTO") == RendererMode::Auto);
    CHECK(ParseRendererMode("  vulkan  ") == RendererMode::Vulkan);
    CHECK(ParseRendererMode("opengles") == RendererMode::OpenGLES);
    CHECK(ParseRendererMode("gles") == RendererMode::OpenGLES);
    CHECK(ParseRendererMode("OpenGL") == RendererMode::OpenGLES);
    CHECK(ParseRendererMode("software") == RendererMode::Software);
    CHECK(ParseRendererMode("SOFTWARE") == RendererMode::Software);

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

TEST_CASE("renderer_selection: ResolveRequestedRenderer applies CLI > env > auto precedence")
{
    CHECK(ResolveRequestedRenderer(std::nullopt, nullptr) == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "") == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "   ") == RendererMode::Auto);
    CHECK(ResolveRequestedRenderer(std::nullopt, "vulkan") == RendererMode::Vulkan);
    CHECK(ResolveRequestedRenderer(std::nullopt, "gles") == RendererMode::OpenGLES);
    CHECK(ResolveRequestedRenderer(std::nullopt, "opengl") == RendererMode::OpenGLES);
    CHECK(ResolveRequestedRenderer(std::nullopt, "software") == RendererMode::Software);
    CHECK(!ResolveRequestedRenderer(std::nullopt, "invalid").has_value());

    CHECK(ResolveRequestedRenderer(RendererMode::OpenGLES, "software") == RendererMode::OpenGLES);
    CHECK(ResolveRequestedRenderer(RendererMode::Vulkan, "invalid") == RendererMode::Vulkan);
    CHECK(ResolveRequestedRenderer(RendererMode::Software, "vulkan") == RendererMode::Software);
}

TEST_CASE("renderer_selection: SetPreferredRenderer round-trips state")
{
    const std::optional<RendererMode> prev = PreferredRenderer();
    SetPreferredRenderer(RendererMode::OpenGLES);
    CHECK(PreferredRenderer() == RendererMode::OpenGLES);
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
    const bool prev_skip = gpu.motion_state.host_skip_render;
    const bool prev_dirty = gpu.motion_state.host_skip_dirty;
    const unsigned prev_guard = gpu.motion_state.host_skip_readback_guard;
    const int prev_disp_x = gpu.disp_x;
    const int prev_disp_y = gpu.disp_y;
    const int prev_disp_w = gpu.disp_w;
    const int prev_disp_h = gpu.disp_h;
    const SDL_Rect prev_scissor = gpu.batch.scissor;

    gpu.disp_x = 0;
    gpu.disp_y = 0;
    gpu.disp_w = 320;
    gpu.disp_h = 240;
    gpu.motion_state.host_skip_dirty = false;
    gpu.motion_state.host_skip_readback_guard = 0U;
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

    // 1. Visible display batch with skip_host=true and guard==0 skips GPU submission completely.
    gpu.batch.scissor = {0, 0, 320, 240};
    const std::uint32_t batches_before_skip = gpu.present.frame_batches;
    push_dummy_tri();
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before_skip);
    CHECK(gpu.batch.vertex_count == 0U);
    CHECK(gpu.motion_state.host_skip_dirty);

    // 2. Off-screen VRAM/CLUT batch with skip_host=true STILL submits to canonical vram_1x.
    gpu.batch.scissor = {512, 0, 16, 16};
    const std::uint32_t batches_before_offscreen = gpu.present.frame_batches;
    push_dummy_tri();
    Draw_FlushBuffer();
    CHECK(gpu.present.frame_batches == batches_before_offscreen + 1U);

    // 3. MoveImage and StoreImage overlapping display area raise host_skip_readback_guard > 0.
    gpu.motion_state.host_skip_readback_guard = 0U;
    const psx::VideoRect disp_rect{0, 0, 64, 64};
    Draw_MoveImage(&disp_rect, 512U, 0U);
    CHECK(gpu.motion_state.host_skip_readback_guard > 0U);

    gpu.motion_state.host_skip_readback_guard = 0U;
    constexpr std::size_t kStoreBufWords = std::size_t{64} * std::size_t{64};
    std::array<GPUPacketWord, kStoreBufWords> store_buf{};
    Draw_StoreImage(&disp_rect, store_buf.data());
    CHECK(gpu.motion_state.host_skip_readback_guard > 0U);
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
    gpu.motion_state.host_skip_render = prev_skip;
    gpu.motion_state.host_skip_dirty = prev_dirty;
    gpu.motion_state.host_skip_readback_guard = prev_guard;
    ShutdownPlatform();
}

} // namespace
