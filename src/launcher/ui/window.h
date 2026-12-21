#pragma once

#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_video.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct SDL_Gamepad;

namespace launcher
{

namespace ui = engine::ui;

struct WindowInput
{
    bool focus_prev = false;
    bool focus_next = false;
    bool confirm = false;
    bool back = false;
    bool quit = false;
    bool mouse_moved = false;
    bool clicked = false;
    ui::Vec2 mouse{-1.0F, -1.0F};
    bool pointer_moved = false;
};

class Window final
{
public:
    Window();
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] bool Open(std::string_view title, std::string* error_out = nullptr);
    void Close();

    [[nodiscard]] bool IsOpen() const noexcept { return m_window != nullptr; }

    [[nodiscard]] WindowInput PollEvents();
    void Draw(const std::function<void(const ui::Canvas&, const ui::UIFrame&)>& draw);

private:
    void CloseGamepads();

    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    SDL_Gamepad* m_gamepad = nullptr;
    std::unique_ptr<ui::Backend> m_backend;
    ui::Vec2 m_mouse{-1.0F, -1.0F};
    bool m_mouse_moved = false;
    bool m_mouse_pressed = false;
};

} // namespace launcher
