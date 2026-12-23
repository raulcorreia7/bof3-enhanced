#include "launcher/ui/window.h"

#include "platform/video/sdl/vulkan_device.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace runtime
{
namespace
{

constexpr int kWindowWidth = 960;
constexpr int kWindowHeight = 600;
constexpr std::uint64_t kFrameDelayNs = 16'000'000U;
constexpr SDL_FColor kClearColor{0.035F, 0.042F, 0.052F, 1.0F};

void SetSdlError(std::string* error_out, std::string_view prefix)
{
    if (error_out != nullptr)
    {
        *error_out = std::string(prefix) + SDL_GetError();
    }
}

bool OpenWindow(std::string_view title, SDL_Window*& window, std::string* error_out)
{
    std::string title_text(title);
    window = SDL_CreateWindow(title_text.c_str(), kWindowWidth, kWindowHeight,
                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window != nullptr)
    {
        return true;
    }
    SetSdlError(error_out, "Could not open the update window: ");
    return false;
}

bool OpenGPUDevice(SDL_Window* window, SDL_GPUDevice*& device, std::string* error_out)
{
    device = platform::CreateVulkanGpuDevice(false);
    if (device == nullptr)
    {
        SetSdlError(error_out, "Could not start graphics for the update window: ");
        return false;
    }
    if (!SDL_ClaimWindowForGPUDevice(device, window))
    {
        SetSdlError(error_out, "Could not prepare the update window: ");
        return false;
    }
    return true;
}

bool InitRenderer(SDL_Window* window, SDL_GPUDevice* device, std::unique_ptr<ui::Backend>& backend,
                  std::string* error_out)
{
    (void)SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                        SDL_GPU_PRESENTMODE_VSYNC);
    const SDL_GPUTextureFormat format = SDL_GetGPUSwapchainTextureFormat(device, window);
    backend = std::make_unique<ui::Backend>(nullptr);
    if (backend->InitGPU(window, device, format))
    {
        return true;
    }
    if (error_out != nullptr)
    {
        *error_out = "Could not prepare the update renderer";
    }
    return false;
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

void HandleMouseMotion(const SDL_Event& event, ui::Vec2& mouse, bool& mouse_moved)
{
    if (event.motion.x == mouse.x && event.motion.y == mouse.y)
    {
        return;
    }
    mouse = {event.motion.x, event.motion.y};
    mouse_moved = true;
}

void HandleMouseButtonDown(const SDL_Event& event, ui::Vec2& mouse, bool& mouse_pressed)
{
    if (event.button.button != SDL_BUTTON_LEFT)
    {
        return;
    }
    mouse = {event.button.x, event.button.y};
    mouse_pressed = true;
}

void HandleMouseButtonUp(const SDL_Event& event, ui::Vec2& mouse, bool& mouse_pressed,
                         WindowInput& input)
{
    if (event.button.button != SDL_BUTTON_LEFT)
    {
        return;
    }
    mouse = {event.button.x, event.button.y};
    if (mouse_pressed)
    {
        input.clicked = true;
    }
    mouse_pressed = false;
}

void HandleKeyDown(const SDL_Event& event, WindowInput& input)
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

void HandleGamepadAdded(const SDL_Event& event, SDL_Gamepad*& gamepad)
{
    if (gamepad == nullptr)
    {
        gamepad = SDL_OpenGamepad(event.gdevice.which);
    }
}

bool IsRemovedGamepad(SDL_Gamepad* gamepad, SDL_JoystickID id)
{
    return gamepad != nullptr && id == SDL_GetJoystickID(SDL_GetGamepadJoystick(gamepad));
}

void HandleGamepadButtonDown(const SDL_Event& event, WindowInput& input)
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

struct PollState
{
    ui::Vec2& mouse;
    bool& mouse_moved;
    bool& mouse_pressed;
    SDL_Gamepad*& gamepad;
    WindowInput& input;
};

void HandleEvent(const SDL_Event& event, PollState& state)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        state.input.quit = true;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        HandleMouseMotion(event, state.mouse, state.mouse_moved);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        HandleMouseButtonDown(event, state.mouse, state.mouse_pressed);
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        HandleMouseButtonUp(event, state.mouse, state.mouse_pressed, state.input);
        break;
    case SDL_EVENT_KEY_DOWN:
        HandleKeyDown(event, state.input);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        HandleGamepadAdded(event, state.gamepad);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (IsRemovedGamepad(state.gamepad, event.gdevice.which))
        {
            CloseGamepad(state.gamepad);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        HandleGamepadButtonDown(event, state.input);
        break;
    default:
        break;
    }
}

} // namespace

Window::Window() = default;

Window::~Window()
{
    Close();
}

bool Window::Open(std::string_view title, std::string* error_out)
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
    if (!OpenWindow(title, m_window, error_out))
    {
        Close();
        return false;
    }
    if (!OpenGPUDevice(m_window, m_device, error_out))
    {
        Close();
        return false;
    }
    if (!InitRenderer(m_window, m_device, m_backend, error_out))
    {
        Close();
        return false;
    }
    OpenFirstGamepad(m_gamepad);
    return true;
}

void Window::CloseGamepads()
{
    CloseGamepad(m_gamepad);
}

void Window::Close()
{
    CloseGamepads();
    if (m_backend)
    {
        m_backend->Shutdown();
        m_backend.reset();
    }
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

WindowInput Window::PollEvents()
{
    WindowInput input;
    input.mouse = m_mouse;
    PollState state{m_mouse, m_mouse_moved, m_mouse_pressed, m_gamepad, input};
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        HandleEvent(event, state);
    }
    input.mouse = m_mouse;
    input.mouse_moved = m_mouse_moved;
    input.pointer_moved = m_mouse_moved;
    m_mouse_moved = false;
    return input;
}

void Window::Draw(const std::function<void(const ui::Canvas&, const ui::UIFrame&)>& draw)
{
    if (m_window == nullptr || m_device == nullptr || m_backend == nullptr)
    {
        return;
    }
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(m_window, &width, &height);
    if (width <= 0 || height <= 0)
    {
        return;
    }
    const ui::Vec2 size{static_cast<float>(width), static_cast<float>(height)};
    const float dpi = std::max(1.0F, SDL_GetWindowDisplayScale(m_window));
    m_backend->BeginFrame(size);
    const ui::UIFrame frame = ui::MakeFrame(size, dpi, {});
    const ui::Canvas canvas(m_backend.get(), frame);
    draw(canvas, frame);
    m_backend->EndFrame();

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (cmd == nullptr)
    {
        return;
    }
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0U;
    Uint32 sc_h = 0U;
    const bool acquired =
        SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &sc_w, &sc_h);
    m_backend->PrepareGPU(cmd);
    if (acquired && swapchain != nullptr)
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = kClearColor;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr);
        if (pass != nullptr)
        {
            m_backend->RenderGPU(cmd, pass);
            SDL_EndGPURenderPass(pass);
        }
    }
    (void)SDL_SubmitGPUCommandBuffer(cmd);
    SDL_DelayNS(kFrameDelayNs);
}

} // namespace launcher
