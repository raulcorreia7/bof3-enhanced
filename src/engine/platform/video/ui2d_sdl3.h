#pragma once

#include "engine/platform/api/ui2d_renderer.h"

#include <memory>
#include <span>

namespace platform::gfx
{

class UI2dBatcher final : public IUi2dRenderer
{
public:
    UI2dBatcher();
    ~UI2dBatcher() override;

    UI2dBatcher(const UI2dBatcher&) = delete;
    UI2dBatcher& operator=(const UI2dBatcher&) = delete;

    [[nodiscard]] bool Init(GpuDeviceHandle device, TextureFormat color_format) override;
    [[nodiscard]] bool EnsureSwapchainFormat(TextureFormat color_format) override;
    void Shutdown() override;

    [[nodiscard]] GpuTextureHandle CreateRgba8Texture(int width, int height) override;
    void ReleaseTexture(GpuTextureHandle tex) override;
    void UploadTextureRgba8(CommandBufferHandle cmd, GpuTextureHandle tex, int width, int height,
                            std::span<const std::uint8_t> rgba, UI2dSubRect region = {}) override;

    void Prepare(CommandBufferHandle cmd, std::span<const UI2dVertex> vertices,
                 std::span<const std::uint32_t> indices) override;
    void Render(CommandBufferHandle cmd, RenderPassHandle pass, float display_w, float display_h,
                float fb_w, float fb_h, std::span<const UI2dDrawCmd> cmds) override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace platform::gfx
