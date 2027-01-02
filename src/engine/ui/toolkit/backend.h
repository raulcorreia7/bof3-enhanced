#pragma once

#include "engine/platform/api/events.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/ui2d_renderer.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

class Localization;

struct DrawVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    Color32 col = 0U;
};

struct CPUTextureView
{
    const std::uint8_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    bool alpha8 = false;
};

struct DrawCommand
{
    Rect clip{};
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    std::uint32_t vtx_offset = 0U;
    int texture_index = -1;
    platform::gfx::UI2dBlendMode blend = platform::gfx::UI2dBlendMode::Straight;
};

struct DrawFrameData
{
    std::vector<CPUTextureView> textures;
    std::vector<DrawVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawCommand> cmds;
};

class Backend final
{
public:
    explicit Backend(const Localization* localization = nullptr);
    ~Backend();

    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    bool InitGPU(platform::WindowHandle window, platform::GpuDeviceHandle device,
                 platform::TextureFormat color_format);
    bool EnsureSwapchainFormat(platform::TextureFormat color_format);
    bool InitHeadless();
    void Shutdown();

    void ProcessEvent(const platform::HostEvent& event);
    void BeginFrame(Vec2 display_size);
    void EndFrame();
    void DiscardFrame();
    void PrepareGPU(platform::CommandBufferHandle cmd);
    [[nodiscard]] bool HasGPUDrawCommands() const noexcept;
    void RenderGPU(platform::CommandBufferHandle cmd, platform::RenderPassHandle pass);

    void SetLayer(Layer layer);
    [[nodiscard]] InputState Input() const;
    void SetTextInputActive(bool active);
    void ClearTransientInput();
    [[nodiscard]] TextInputEvent ConsumeTextInput();
    void SetPixelFontHQ(bool enabled);
    [[nodiscard]] bool PixelFontHQ() const noexcept;
    [[nodiscard]] std::uint32_t PixelAtlasGeneration() const noexcept;
    [[nodiscard]] bool HasGameGlyph(char32_t cp) const;
    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold) const;
    [[nodiscard]] Vec2 MeasureGameTextFallback(std::string_view text, float size, bool bold) const;
    [[nodiscard]] std::string FitText(std::string_view text, float size, float max_w,
                                      bool bold) const;
    [[nodiscard]] DrawFrameData CaptureDrawData();

    enum class TexFilter : std::uint8_t
    {
        Linear = 0,
        Nearest = 1,
        PixelArtAA = 2,
    };

    enum class TexWrap : std::uint8_t
    {
        Clamp = 0,
        Repeat = 1,
    };

    [[nodiscard]] TextureHandle CreateTextureRgba8(int width, int height,
                                                   std::span<const std::uint8_t> rgba,
                                                   TexFilter filter = TexFilter::Linear,
                                                   TexWrap wrap = TexWrap::Clamp);
    void DestroyTexture(TextureHandle handle);

    void AddRectFilled(const Rect& r, Color32 col, float rounding);
    void AddRect(const Rect& r, Color32 col, float thickness, float rounding);
    void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl);
    void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness);
    void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col);
    void AddCircleFilled(Vec2 center, float radius, Color32 col);
    void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed);
    void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold);
    void AddGameTextFallback(const GameTextRun& run);
    void AddImage(platform::GpuTextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1,
                  Color32 tint);
    void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint);
    void AddIndexedTriangles(
        std::span<const DrawVertex> verts, std::span<const std::uint32_t> indices,
        TextureHandle texture = kInvalidTexture,
        platform::gfx::UI2dBlendMode blend = platform::gfx::UI2dBlendMode::Straight);
    void PushClipRect(const Rect& r, bool intersect);
    void PopClipRect();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

void CaptureTextInputEvent(const platform::HostEvent& event, TextInputEvent& out);

} // namespace ui
