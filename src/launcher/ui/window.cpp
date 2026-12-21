#include "launcher/ui/window.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace launcher
{
namespace
{

constexpr int kWindowWidth = 960;
constexpr int kWindowHeight = 600;
constexpr float kStickThreshold = 0.55F;
constexpr std::uint64_t kFrameDelayNs = 16'000'000U;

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
        if (error_out != nullptr)
        {
            *error_out = std::string("SDL could not start the update window: ") + SDL_GetError();
        }
        return false;
    }
    std::string title_text(title);
    m_window = SDL_CreateWindow(title_text.c_str(), kWindowWidth, kWindowHeight,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (m_window == nullptr)
    {
        if (error_out != nullptr)
        {
            *error_out = std::string("Could not open the update window: ") + SDL_GetError();
        }
        Close();
        return false;
    }
    m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
    if (m_device == nullptr)
    {
        if (error_out != nullptr)
        {
            *error_out =
                std::string("Could not start graphics for the update window: ") + SDL_GetError();
        }
        Close();
        return false;
    }
    if (!SDL_ClaimWindowForGPUDevice(m_device, m_window))
    {
        if (error_out != nullptr)
        {
            *error_out = std::string("Could not prepare the update window: ") + SDL_GetError();
        }
        Close();
        return false;
    }
    (void)SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                        SDL_GPU_PRESENTMODE_VSYNC);
    const SDL_GPUTextureFormat format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
    m_backend = std::make_unique<ui::Backend>(nullptr);
    if (!m_backend->InitGpu(m_window, m_device, format))
    {
        if (error_out != nullptr)
        {
            *error_out = "Could not prepare the update renderer";
        }
        Close();
        return false;
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids != nullptr)
    {
        for (int i = 0; i < count && m_gamepad == nullptr; ++i)
        {
            m_gamepad = SDL_OpenGamepad(ids[i]);
        }
        SDL_free(ids);
    }
    return true;
}

void Window::CloseGamepads()
{
    if (m_gamepad != nullptr)
    {
        SDL_CloseGamepad(m_gamepad);
        m_gamepad = nullptr;
    }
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
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        switch (event.type)
        {
        case SDL_EVENT_QUIT:
            input.quit = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.x != m_mouse.x || event.motion.y != m_mouse.y)
            {
                m_mouse = {event.motion.x, event.motion.y};
                m_mouse_moved = true;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event.button.button == SDL_BUTTON_LEFT)
            {
                m_mouse = {event.button.x, event.button.y};
                m_mouse_pressed = true;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.button == SDL_BUTTON_LEFT)
            {
                m_mouse = {event.button.x, event.button.y};
                if (m_mouse_pressed)
                {
                    input.clicked = true;
                }
                m_mouse_pressed = false;
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (event.key.repeat)
            {
                break;
            }
            switch (event.key.key)
            {
            case SDLK_LEFT:
            case SDLK_UP:
            case SDLK_TAB:
                if (event.key.key == SDLK_TAB &&
                    (event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL)) != 0)
                {
                    input.focus_prev = true;
                }
                else if (event.key.key != SDLK_TAB)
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
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (m_gamepad == nullptr)
            {
                m_gamepad = SDL_OpenGamepad(event.gdevice.which);
            }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (m_gamepad != nullptr &&
                event.gdevice.which == SDL_GetJoystickID(SDL_GetGamepadJoystick(m_gamepad)))
            {
                CloseGamepads();
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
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
            break;
        default:
            break;
        }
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
    m_backend->PrepareGpu(cmd);
    if (acquired && swapchain != nullptr)
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = {0.035F, 0.042F, 0.052F, 1.0F};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr);
        if (pass != nullptr)
        {
            m_backend->RenderGpu(cmd, pass);
            SDL_EndGPURenderPass(pass);
        }
    }
    (void)SDL_SubmitGPUCommandBuffer(cmd);
    SDL_DelayNS(kFrameDelayNs);
}

} // namespace launcher
