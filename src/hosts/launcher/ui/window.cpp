#include "hosts/launcher/ui/window.h"

#include "engine/core/math/math.h"
#include "engine/platform/api/factories.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/api/window_host.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
namespace
{

constexpr int kWindowWidth = 960;
constexpr int kWindowHeight = 600;
constexpr std::uint64_t kFrameDelayNs = 16'000'000U;
constexpr float kClearR = 0.035F;
constexpr float kClearG = 0.042F;
constexpr float kClearB = 0.052F;
constexpr float kClearA = 1.0F;

void PresentSoftwareDrawData(platform::ILauncherWindow& window, ui::Backend& backend)
{
    const ui::DrawFrameData frame_data = backend.CaptureDrawData();
    std::vector<platform::LauncherSoftTextureView> textures;
    textures.reserve(frame_data.textures.size());
    for (const ui::CPUTextureView& tex : frame_data.textures)
    {
        textures.push_back(
            {.pixels = tex.pixels, .width = tex.width, .height = tex.height, .alpha8 = tex.alpha8});
    }
    std::vector<platform::LauncherSoftVertex> verts;
    verts.reserve(frame_data.vertices.size());
    for (const ui::DrawVertex& v : frame_data.vertices)
    {
        verts.push_back({.x = v.x, .y = v.y, .u = v.u, .v = v.v, .col = v.col});
    }
    std::vector<platform::LauncherSoftCmd> cmds;
    cmds.reserve(frame_data.cmds.size());
    for (const ui::DrawCommand& cmd : frame_data.cmds)
    {
        cmds.push_back({.clip_x = cmd.clip.x0,
                        .clip_y = cmd.clip.y0,
                        .clip_w = cmd.clip.W(),
                        .clip_h = cmd.clip.H(),
                        .elem_count = cmd.elem_count,
                        .idx_offset = cmd.idx_offset,
                        .vtx_offset = cmd.vtx_offset,
                        .texture_index = cmd.texture_index});
    }
    window.PresentSoftwareFrame(
        {.textures = textures, .vertices = verts, .indices = frame_data.indices, .cmds = cmds},
        kClearR, kClearG, kClearB, kClearA);
}

} // namespace

Window::Window() = default;

Window::~Window()
{
    Close();
}

bool Window::Open(std::string_view title, std::string* error_out)
{
    if (IsOpen())
    {
        return true;
    }
    m_window = platform::CreateLauncherWindow();
    if (!m_window || !m_window->Open(title, kWindowWidth, kWindowHeight, error_out))
    {
        Close();
        return false;
    }
    m_backend = std::make_unique<ui::Backend>(nullptr);
    const bool ready = m_window->UsesSoftwareFallback()
                           ? m_backend->InitHeadless()
                           : m_backend->InitGPU(m_window->Window(), m_window->Device(),
                                                m_window->SwapchainFormat());
    if (!ready)
    {
        if (error_out != nullptr)
        {
            *error_out = "Could not prepare the update renderer";
        }
        Close();
        return false;
    }
    return true;
}

void Window::Close()
{
    if (m_backend)
    {
        m_backend->Shutdown();
        m_backend.reset();
    }
    if (m_window)
    {
        m_window->Close();
        m_window.reset();
    }
}

WindowInput Window::PollEvents()
{
    if (!m_window)
    {
        return {};
    }
    const platform::LauncherFrameInput raw = m_window->PollEvents();
    return WindowInput{
        .focus_prev = raw.focus_prev,
        .focus_next = raw.focus_next,
        .confirm = raw.confirm,
        .back = raw.back,
        .quit = raw.quit,
        .mouse_moved = raw.mouse_moved,
        .clicked = raw.clicked,
        .mouse = {raw.mouse_x, raw.mouse_y},
        .pointer_moved = raw.pointer_moved,
    };
}

void Window::Draw(const std::function<void(const ui::Canvas&, const ui::UIFrame&)>& draw)
{
    if (!IsOpen() || m_backend == nullptr)
    {
        return;
    }
    int width = 0;
    int height = 0;
    if (!platform::HostOs().WindowSize(m_window->Window(), width, height) || width <= 0 ||
        height <= 0)
    {
        return;
    }
    const ui::Vec2 size{static_cast<float>(width), static_cast<float>(height)};
    const float dpi =
        core::math::Max(1.0F, platform::HostOs().WindowDisplayScale(m_window->Window()));
    m_backend->BeginFrame(size);
    const ui::UIFrame frame = ui::MakeFrame(size, dpi, {});
    const ui::Canvas canvas(m_backend.get(), frame);
    draw(canvas, frame);
    m_backend->EndFrame();

    if (m_window->UsesSoftwareFallback())
    {
        PresentSoftwareDrawData(*m_window, *m_backend);
        m_window->DelayFrameNs(kFrameDelayNs);
        return;
    }

    const platform::CommandBufferHandle cmd = m_window->BeginFrame();
    if (!cmd)
    {
        return;
    }
    const platform::RenderPassHandle pass =
        m_window->BeginMainPass(cmd, kClearR, kClearG, kClearB, kClearA);
    m_backend->PrepareGPU(cmd);
    if (pass)
    {
        m_backend->RenderGPU(cmd, pass);
        m_window->EndMainPass(pass);
    }
    m_window->EndFrame(cmd);
    m_window->DelayFrameNs(kFrameDelayNs);
}

} // namespace runtime
