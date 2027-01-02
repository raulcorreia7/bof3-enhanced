#include "engine/platform/api/handles.h"
#include "engine/platform/api/window_host.h"
#include "engine/platform/video/sdl/vulkan_device.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{
namespace
{

constexpr std::int16_t kStickEngageThreshold = 16384;
constexpr std::int16_t kStickReleaseThreshold = 8192;

void SetSdlError(std::string* error_out, std::string_view prefix)
{
    if (error_out != nullptr)
    {
        *error_out = std::string(prefix) + SDL_GetError();
    }
}

void OpenFirstGamepadExcluding(SDL_Gamepad*& gamepad, SDL_JoystickID excluded_id = 0U)
{
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr)
    {
        return;
    }
    for (int i = 0; i < count && gamepad == nullptr; ++i)
    {
        if (excluded_id != 0U && ids[i] == excluded_id)
        {
            continue;
        }
        gamepad = SDL_OpenGamepad(ids[i]);
    }
    SDL_free(ids);
}

void CloseGamepad(SDL_Gamepad*& gamepad)
{
    if (gamepad == nullptr)
    {
        return;
    }
    SDL_CloseGamepad(gamepad);
    gamepad = nullptr;
}

void HandleKeyDown(const SDL_Event& event, LauncherFrameInput& input)
{
    if (event.key.repeat)
    {
        return;
    }
    switch (event.key.key)
    {
    case SDLK_LEFT:
    case SDLK_UP:
    case SDLK_W:
    case SDLK_A:
        input.focus_prev = true;
        break;
    case SDLK_TAB:
        if ((event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL)) != 0)
        {
            input.focus_prev = true;
        }
        else
        {
            input.focus_next = true;
        }
        break;
    case SDLK_RIGHT:
    case SDLK_DOWN:
    case SDLK_S:
    case SDLK_D:
        input.focus_next = true;
        break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE:
        input.confirm = true;
        break;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE:
        input.back = true;
        break;
    default:
        break;
    }
}

void HandleGamepadButtonDown(const SDL_Event& event, LauncherFrameInput& input)
{
    switch (event.gbutton.button)
    {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        input.focus_prev = true;
        break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        input.focus_next = true;
        break;
    case SDL_GAMEPAD_BUTTON_SOUTH:
    case SDL_GAMEPAD_BUTTON_START:
        input.confirm = true;
        break;
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_BACK:
        input.back = true;
        break;
    default:
        break;
    }
}

struct CachedSoftTexture
{
    SDL_Texture* tex = nullptr;
    const std::uint8_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    bool alpha8 = false;
};

[[nodiscard]] SDL_Texture* UploadSoftwareTexture(SDL_Renderer* renderer,
                                                 const LauncherSoftTextureView& view)
{
    if (renderer == nullptr || view.pixels == nullptr || view.width <= 0 || view.height <= 0)
    {
        return nullptr;
    }
    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_STATIC, view.width, view.height);
    if (tex == nullptr)
    {
        return nullptr;
    }
    (void)SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    const std::size_t pixel_count =
        static_cast<std::size_t>(view.width) * static_cast<std::size_t>(view.height);
    if (view.alpha8)
    {
        std::vector<std::uint8_t> rgba(pixel_count * 4U, 255U);
        for (std::size_t i = 0U; i < pixel_count; ++i)
        {
            rgba[(i * 4U) + 3U] = view.pixels[i];
        }
        (void)SDL_UpdateTexture(tex, nullptr, rgba.data(), view.width * 4);
    }
    else
    {
        (void)SDL_UpdateTexture(tex, nullptr, view.pixels, view.width * 4);
    }
    return tex;
}

void UpdateGamepadStickNav(const SDL_Event& event, int& stick_nav_dir,
                           LauncherFrameInput& input) noexcept
{
    if (event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY)
    {
        return;
    }
    const std::int16_t value = event.gaxis.value;
    if (stick_nav_dir == 0)
    {
        if (value <= -kStickEngageThreshold)
        {
            stick_nav_dir = -1;
            input.focus_prev = true;
        }
        else if (value >= kStickEngageThreshold)
        {
            stick_nav_dir = 1;
            input.focus_next = true;
        }
    }
    else if (std::abs(static_cast<int>(value)) < kStickReleaseThreshold)
    {
        stick_nav_dir = 0;
    }
}

struct SoftRendererState
{
    SDL_Renderer* renderer = nullptr;
    std::vector<CachedSoftTexture> textures;
    std::vector<SDL_Vertex> verts;
    std::vector<int> indices;

    [[nodiscard]] bool Open(SDL_Window* window)
    {
        renderer = SDL_CreateRenderer(window, nullptr);
        if (renderer == nullptr)
        {
            renderer = SDL_CreateRenderer(window, "software");
        }
        if (renderer != nullptr)
        {
            (void)SDL_SetRenderVSync(renderer, 1);
        }
        return renderer != nullptr;
    }

    void Close()
    {
        for (CachedSoftTexture& item : textures)
        {
            if (item.tex != nullptr)
            {
                SDL_DestroyTexture(item.tex);
            }
        }
        textures.clear();
        if (renderer != nullptr)
        {
            SDL_DestroyRenderer(renderer);
            renderer = nullptr;
        }
    }

    void SyncTextures(std::span<const LauncherSoftTextureView> views)
    {
        while (textures.size() > views.size())
        {
            if (textures.back().tex != nullptr)
            {
                SDL_DestroyTexture(textures.back().tex);
            }
            textures.pop_back();
        }
        if (textures.size() < views.size())
        {
            textures.resize(views.size());
        }
        for (std::size_t i = 0U; i < views.size(); ++i)
        {
            const LauncherSoftTextureView& view = views[i];
            CachedSoftTexture& slot = textures[i];
            if (slot.tex != nullptr && slot.pixels == view.pixels && slot.width == view.width &&
                slot.height == view.height && slot.alpha8 == view.alpha8)
            {
                continue;
            }
            if (slot.tex != nullptr)
            {
                SDL_DestroyTexture(slot.tex);
            }
            slot = CachedSoftTexture{
                .tex = UploadSoftwareTexture(renderer, view),
                .pixels = view.pixels,
                .width = view.width,
                .height = view.height,
                .alpha8 = view.alpha8,
            };
        }
    }

    void Present(const LauncherSoftDrawList& draw_list, float r, float g, float b, float a)
    {
        if (renderer == nullptr)
        {
            return;
        }
        SyncTextures(draw_list.textures);
        (void)SDL_SetRenderClipRect(renderer, nullptr);
        (void)SDL_SetRenderDrawColorFloat(renderer, r, g, b, a);
        (void)SDL_RenderClear(renderer);
        ConvertVertices(draw_list.vertices);
        for (const LauncherSoftCmd& cmd : draw_list.cmds)
        {
            SubmitCmd(draw_list, cmd);
        }
        (void)SDL_SetRenderClipRect(renderer, nullptr);
        (void)SDL_RenderPresent(renderer);
    }

    void ConvertVertices(std::span<const LauncherSoftVertex> src)
    {
        verts.clear();
        verts.reserve(src.size());
        constexpr float kInvByte = 1.0F / 255.0F;
        constexpr std::uint32_t kByteMask = 0xFFU;
        for (const LauncherSoftVertex& v : src)
        {
            SDL_Vertex sv{};
            sv.position = {v.x, v.y};
            sv.tex_coord = {v.u, v.v};
            sv.color = {
                static_cast<float>(v.col & kByteMask) * kInvByte,
                static_cast<float>((v.col >> 8U) & kByteMask) * kInvByte,
                static_cast<float>((v.col >> 16U) & kByteMask) * kInvByte,
                static_cast<float>((v.col >> 24U) & kByteMask) * kInvByte,
            };
            verts.push_back(sv);
        }
    }

    void SubmitCmd(const LauncherSoftDrawList& draw_list, const LauncherSoftCmd& cmd)
    {
        if (cmd.elem_count == 0U || cmd.idx_offset + cmd.elem_count > draw_list.indices.size() ||
            cmd.vtx_offset >= verts.size())
        {
            return;
        }
        if (cmd.clip_w > 0.0F && cmd.clip_h > 0.0F)
        {
            const SDL_Rect clip{
                static_cast<int>(std::floor(cmd.clip_x)),
                static_cast<int>(std::floor(cmd.clip_y)),
                static_cast<int>(std::ceil(cmd.clip_w)),
                static_cast<int>(std::ceil(cmd.clip_h)),
            };
            (void)SDL_SetRenderClipRect(renderer, &clip);
        }
        else
        {
            (void)SDL_SetRenderClipRect(renderer, nullptr);
        }
        SDL_Texture* tex = nullptr;
        if (cmd.texture_index >= 0 && static_cast<std::size_t>(cmd.texture_index) < textures.size())
        {
            tex = textures[static_cast<std::size_t>(cmd.texture_index)].tex;
        }
        indices.clear();
        indices.reserve(cmd.elem_count);
        const std::size_t max_vtx = verts.size() - cmd.vtx_offset;
        for (std::uint32_t i = 0U; i < cmd.elem_count; ++i)
        {
            const std::uint32_t idx = draw_list.indices[cmd.idx_offset + i];
            indices.push_back(idx < max_vtx ? static_cast<int>(idx) : 0);
        }
        (void)SDL_RenderGeometry(renderer, tex, verts.data() + cmd.vtx_offset,
                                 static_cast<int>(max_vtx), indices.data(),
                                 static_cast<int>(indices.size()));
    }
};

class SdlLauncherWindow final : public ILauncherWindow
{
public:
    ~SdlLauncherWindow() override { Close(); }

    [[nodiscard]] bool Open(std::string_view title, int width, int height,
                            std::string* error_out) override
    {
        if (m_window != nullptr)
        {
            return true;
        }
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        {
            SetSdlError(error_out, "SDL could not start the update window: ");
            return false;
        }
        std::string title_text(title);
        m_window = SDL_CreateWindow(title_text.c_str(), width, height,
                                    SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (m_window == nullptr)
        {
            SetSdlError(error_out, "Could not open the update window: ");
            Close();
            return false;
        }
        m_device = gfx::CreateVulkanGpuDevice(false);
        if (m_device != nullptr && SDL_ClaimWindowForGPUDevice(m_device, m_window))
        {
            (void)SDL_SetGPUSwapchainParameters(
                m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
        }
        else
        {
            if (m_device != nullptr)
            {
                SDL_DestroyGPUDevice(m_device);
                m_device = nullptr;
            }
            if (!m_soft.Open(m_window))
            {
                SetSdlError(error_out, "Could not start graphics for the update window: ");
                Close();
                return false;
            }
        }
        OpenFirstGamepadExcluding(m_gamepad);
        return true;
    }

    void Close() override
    {
        CloseGamepad(m_gamepad);
        m_stick_nav_dir = 0;
        m_soft.Close();
        if (m_device != nullptr)
        {
            if (m_window != nullptr)
            {
                SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
            }
            SDL_DestroyGPUDevice(m_device);
            m_device = nullptr;
        }
        if (m_window != nullptr)
        {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        SDL_Quit();
    }

    [[nodiscard]] bool IsOpen() const noexcept override { return m_window != nullptr; }

    [[nodiscard]] bool UsesSoftwareFallback() const noexcept override
    {
        return m_device == nullptr && m_soft.renderer != nullptr;
    }

    [[nodiscard]] WindowHandle Window() const noexcept override { return WindowHandle{m_window}; }

    [[nodiscard]] GpuDeviceHandle Device() const noexcept override
    {
        return GpuDeviceHandle{m_device};
    }

    [[nodiscard]] TextureFormat SwapchainFormat() const noexcept override
    {
        if (m_device == nullptr || m_window == nullptr)
        {
            return kTextureFormatInvalid;
        }
        return static_cast<TextureFormat>(SDL_GetGPUSwapchainTextureFormat(m_device, m_window));
    }

    void DispatchMouseEvent(const SDL_Event& event, LauncherFrameInput& input) noexcept
    {
        if (event.type == SDL_EVENT_MOUSE_MOTION)
        {
            if (event.motion.x != m_mouse_x || event.motion.y != m_mouse_y)
            {
                m_mouse_x = event.motion.x;
                m_mouse_y = event.motion.y;
                m_mouse_moved = true;
            }
            return;
        }
        if (event.button.button != SDL_BUTTON_LEFT)
        {
            return;
        }
        m_mouse_x = event.button.x;
        m_mouse_y = event.button.y;
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        {
            m_mouse_pressed = true;
            return;
        }
        if (m_mouse_pressed)
        {
            input.clicked = true;
        }
        m_mouse_pressed = false;
    }

    void DispatchGamepadEvent(const SDL_Event& event, LauncherFrameInput& input) noexcept
    {
        if (event.type == SDL_EVENT_GAMEPAD_ADDED)
        {
            if (m_gamepad == nullptr)
            {
                m_gamepad = SDL_OpenGamepad(event.gdevice.which);
            }
        }
        else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
        {
            if (m_gamepad != nullptr &&
                event.gdevice.which == SDL_GetJoystickID(SDL_GetGamepadJoystick(m_gamepad)))
            {
                CloseGamepad(m_gamepad);
                m_stick_nav_dir = 0;
                OpenFirstGamepadExcluding(m_gamepad, event.gdevice.which);
            }
        }
        else if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
        {
            UpdateGamepadStickNav(event, m_stick_nav_dir, input);
        }
        else
        {
            HandleGamepadButtonDown(event, input);
        }
    }

    [[nodiscard]] LauncherFrameInput PollEvents() override
    {
        LauncherFrameInput input{};
        SDL_Event event{};
        while (SDL_PollEvent(&event))
        {
            switch (event.type)
            {
            case SDL_EVENT_QUIT:
                input.quit = true;
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                DispatchMouseEvent(event, input);
                break;
            case SDL_EVENT_KEY_DOWN:
                HandleKeyDown(event, input);
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
            case SDL_EVENT_GAMEPAD_REMOVED:
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                DispatchGamepadEvent(event, input);
                break;
            default:
                break;
            }
        }
        input.mouse_x = m_mouse_x;
        input.mouse_y = m_mouse_y;
        input.mouse_moved = m_mouse_moved;
        input.pointer_moved = m_mouse_moved;
        m_mouse_moved = false;
        return input;
    }

    [[nodiscard]] CommandBufferHandle BeginFrame() override
    {
        if (m_device == nullptr)
        {
            return {};
        }
        return CommandBufferHandle{SDL_AcquireGPUCommandBuffer(m_device)};
    }

    [[nodiscard]] RenderPassHandle BeginMainPass(CommandBufferHandle cmd_handle, float r, float g,
                                                 float b, float a) override
    {
        auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value);
        if (cmd == nullptr || m_window == nullptr)
        {
            return {};
        }
        SDL_GPUTexture* swapchain = nullptr;
        Uint32 sc_w = 0U;
        Uint32 sc_h = 0U;
        const bool acquired =
            SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &sc_w, &sc_h);
        if (!acquired || swapchain == nullptr)
        {
            return {};
        }
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = SDL_FColor{r, g, b, a};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        return RenderPassHandle{SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr)};
    }

    void EndMainPass(RenderPassHandle pass_handle) override
    {
        if (pass_handle)
        {
            SDL_EndGPURenderPass(static_cast<SDL_GPURenderPass*>(pass_handle.value));
        }
    }

    void EndFrame(CommandBufferHandle cmd_handle) override
    {
        if (cmd_handle)
        {
            (void)SDL_SubmitGPUCommandBuffer(static_cast<SDL_GPUCommandBuffer*>(cmd_handle.value));
        }
    }

    void PresentSoftwareFrame(const LauncherSoftDrawList& draw_list, float r, float g, float b,
                              float a) override
    {
        m_soft.Present(draw_list, r, g, b, a);
    }

    void DelayFrameNs(std::uint64_t ns) const override { SDL_DelayNS(ns); }

private:
    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    SoftRendererState m_soft;
    SDL_Gamepad* m_gamepad = nullptr;
    float m_mouse_x = -1.0F;
    float m_mouse_y = -1.0F;
    int m_stick_nav_dir = 0;
    bool m_mouse_moved = false;
    bool m_mouse_pressed = false;
};

} // namespace

std::unique_ptr<ILauncherWindow> CreateLauncherWindow()
{
    return std::make_unique<SdlLauncherWindow>();
}

} // namespace platform
