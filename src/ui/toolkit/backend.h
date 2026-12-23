#pragma once

#include "ui/toolkit/draw_backend.h"
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;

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

    bool InitGPU(SDL_Window* window, SDL_GPUDevice* device, SDL_GPUTextureFormat color_format);
    bool EnsureSwapchainFormat(SDL_GPUTextureFormat color_format);
    bool InitHeadless();
    void Shutdown();

    void ProcessEvent(const SDL_Event& event);
    void BeginFrame(Vec2 display_size);
    void EndFrame();
    void PrepareGPU(SDL_GPUCommandBuffer* cmd);
    [[nodiscard]] bool HasGPUDrawCommands() const noexcept;
    void RenderGPU(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);

    void SetLayer(Layer layer);
    [[nodiscard]] InputState Input() const;
    void SetTextInputActive(bool active);
    void ClearTransientInput();
    [[nodiscard]] TextInputEvent ConsumeTextInput();
    void SetPixelFontHQ(bool enabled);
    [[nodiscard]] bool PixelFontHQ() const noexcept;
    [[nodiscard]] std::uint32_t PixelAtlasGeneration() const noexcept;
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

    [[nodiscard]] TextureHandle CreateTextureRgba8(int width, int height,
                                                   std::span<const std::uint8_t> rgba,
                                                   TexFilter filter = TexFilter::Linear);
    void DestroyTexture(TextureHandle handle);

    void AddRectFilled(const Rect& r, Color32 col, float rounding);
    void AddRect(const Rect& r, Color32 col, float thickness, float rounding);
    void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl);
    void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness);
    void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col);
    void AddCircleFilled(Vec2 center, float radius, Color32 col);
    void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col);
    void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed);
    void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold);
    void AddGameTextFallback(Vec2 pos, float size, Color32 col, std::string_view text, bool bold);
    void AddImage(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint);
    void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint);
    void PushClipRect(const Rect& r, bool intersect);
    void PopClipRect();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

void CaptureTextInputEvent(const SDL_Event& event, TextInputEvent& out);

} // namespace ui
