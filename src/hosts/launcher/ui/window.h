#pragma once

#include "engine/platform/api/window_host.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace ui
{
class Backend;
class Canvas;
struct UIFrame;
}

namespace runtime
{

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

    [[nodiscard]] bool IsOpen() const noexcept { return m_window && m_window->IsOpen(); }

    [[nodiscard]] WindowInput PollEvents();
    void Draw(const std::function<void(const ui::Canvas&, const ui::UIFrame&)>& draw);

private:
    std::unique_ptr<platform::ILauncherWindow> m_window;
    std::unique_ptr<ui::Backend> m_backend;
};

} // namespace runtime
