#pragma once

#include "engine/platform/api/handles.h"

#include <cstdint>
#include <span>

namespace platform::gfx
{

struct UI2dVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint32_t col = 0U;
};

enum class UITexFilter : std::uint8_t
{
    Linear = 0,
    Nearest = 1,
    PixelArtAA = 2,
};

enum class UI2dBlendMode : std::uint8_t
{
    Straight = 0,
    Premultiplied = 1,
};

struct UI2dDrawCmd
{
    float clip_x0 = 0.0F;
    float clip_y0 = 0.0F;
    float clip_x1 = 0.0F;
    float clip_y1 = 0.0F;
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    std::uint32_t vtx_offset = 0U;
    GpuTextureHandle texture{};
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    UITexFilter filter = UITexFilter::Linear;
    bool repeat = false;
    UI2dBlendMode blend = UI2dBlendMode::Straight;
    // Disjoint parts must round a shared edge to the same framebuffer pixel.
    bool shared_edges = false;
};

struct UI2dSubRect
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Zero-SDL3 contract for batched 2D UI rendering.
class IUi2dRenderer
{
public:
    virtual ~IUi2dRenderer() = default;

    [[nodiscard]] virtual bool Init(GpuDeviceHandle device, TextureFormat color_format) = 0;
    [[nodiscard]] virtual bool EnsureSwapchainFormat(TextureFormat color_format) = 0;
    virtual void Shutdown() = 0;

    [[nodiscard]] virtual GpuTextureHandle CreateRgba8Texture(int width, int height) = 0;
    virtual void ReleaseTexture(GpuTextureHandle tex) = 0;
    virtual void UploadTextureRgba8(CommandBufferHandle cmd, GpuTextureHandle tex, int width,
                                    int height, std::span<const std::uint8_t> rgba,
                                    UI2dSubRect region = {}) = 0;

    virtual void Prepare(CommandBufferHandle cmd, std::span<const UI2dVertex> vertices,
                         std::span<const std::uint32_t> indices) = 0;
    virtual void Render(CommandBufferHandle cmd, RenderPassHandle pass, float display_w,
                        float display_h, float fb_w, float fb_h,
                        std::span<const UI2dDrawCmd> cmds) = 0;
};

} // namespace platform::gfx
