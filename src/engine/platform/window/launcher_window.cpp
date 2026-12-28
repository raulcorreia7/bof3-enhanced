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
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace platform
{
namespace
{

void SetSdlError(std::string* error_out, std::string_view prefix)
{
    if (error_out != nullptr)
    {
        *error_out = std::string(prefix) + SDL_GetError();
    }
}

void OpenFirstGamepad(SDL_Gamepad*& gamepad)
{
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr)
    {
        return;
    }
    for (int i = 0; i < count && gamepad == nullptr; ++i)
    {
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
        if (m_device == nullptr)
        {
            SetSdlError(error_out, "Could not start graphics for the update window: ");
            Close();
            return false;
        }
        if (!SDL_ClaimWindowForGPUDevice(m_device, m_window))
        {
            SetSdlError(error_out, "Could not prepare the update window: ");
            Close();
            return false;
        }
        (void)SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                            SDL_GPU_PRESENTMODE_VSYNC);
        OpenFirstGamepad(m_gamepad);
        return true;
    }

    void Close() override
    {
        CloseGamepad(m_gamepad);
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
            }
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

    void DelayFrameNs(std::uint64_t ns) const override { SDL_DelayNS(ns); }

private:
    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    SDL_Gamepad* m_gamepad = nullptr;
    float m_mouse_x = -1.0F;
    float m_mouse_y = -1.0F;
    bool m_mouse_moved = false;
    bool m_mouse_pressed = false;
};

} // namespace

std::unique_ptr<ILauncherWindow> CreateLauncherWindow()
{
    return std::make_unique<SdlLauncherWindow>();
}

} // namespace platform
