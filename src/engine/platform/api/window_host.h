#pragma once

#include "engine/platform/api/handles.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace platform
{

struct WindowSize
{
    int width = 0;
    int height = 0;
};

// Pure window-host contract separating desktop/headless/mobile backends from upper layers.
class IWindowHost
{
public:
    virtual ~IWindowHost() = default;

    [[nodiscard]] virtual bool Init(bool headless) = 0;
    virtual void Shutdown() = 0;
    virtual void PollEvents() = 0;
    [[nodiscard]] virtual WindowHandle Handle() const noexcept = 0;
    [[nodiscard]] virtual bool IsVisible() const noexcept = 0;
    [[nodiscard]] virtual bool IsInBackground() const noexcept = 0;
    [[nodiscard]] virtual bool IsHeadless() const noexcept = 0;
    [[nodiscard]] virtual WindowSize Size() const noexcept = 0;
    [[nodiscard]] virtual float DisplayScale() const noexcept = 0;
    [[nodiscard]] virtual std::string LastInitError() const = 0;
};

// Optional thin launcher window host implemented inside Layer 3.
struct LauncherFrameInput
{
    bool focus_prev = false;
    bool focus_next = false;
    bool confirm = false;
    bool back = false;
    bool quit = false;
    bool mouse_moved = false;
    bool clicked = false;
    float mouse_x = -1.0F;
    float mouse_y = -1.0F;
    bool pointer_moved = false;
};

struct LauncherSoftTextureView
{
    const std::uint8_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    bool alpha8 = false;
};

struct LauncherSoftVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint32_t col = 0U;
};

struct LauncherSoftCmd
{
    float clip_x = 0.0F;
    float clip_y = 0.0F;
    float clip_w = 0.0F;
    float clip_h = 0.0F;
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    std::uint32_t vtx_offset = 0U;
    int texture_index = -1;
};

struct LauncherSoftDrawList
{
    std::span<const LauncherSoftTextureView> textures;
    std::span<const LauncherSoftVertex> vertices;
    std::span<const std::uint32_t> indices;
    std::span<const LauncherSoftCmd> cmds;
};

class ILauncherWindow
{
public:
    virtual ~ILauncherWindow() = default;

    [[nodiscard]] virtual bool Open(std::string_view title, int width, int height,
                                    std::string* error_out) = 0;
    virtual void Close() = 0;
    [[nodiscard]] virtual bool IsOpen() const noexcept = 0;
    [[nodiscard]] virtual bool UsesSoftwareFallback() const noexcept = 0;
    [[nodiscard]] virtual WindowHandle Window() const noexcept = 0;
    [[nodiscard]] virtual GpuDeviceHandle Device() const noexcept = 0;
    [[nodiscard]] virtual TextureFormat SwapchainFormat() const noexcept = 0;
    [[nodiscard]] virtual LauncherFrameInput PollEvents() = 0;
    [[nodiscard]] virtual CommandBufferHandle BeginFrame() = 0;
    [[nodiscard]] virtual RenderPassHandle BeginMainPass(CommandBufferHandle cmd, float r, float g,
                                                         float b, float a) = 0;
    virtual void EndMainPass(RenderPassHandle pass) = 0;
    virtual void EndFrame(CommandBufferHandle cmd) = 0;
    virtual void PresentSoftwareFrame(const LauncherSoftDrawList& draw_list, float r, float g,
                                      float b, float a) = 0;
    virtual void DelayFrameNs(std::uint64_t ns) const = 0;
};

} // namespace platform
