#pragma once

#include "engine/ui/toolkit/draw_backend.h"
#include "sdk/runtime/mod_ui.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

struct UIScaleParams
{
    float x = 1.0F;
    float y = 1.0F;
    float font = 1.0F;
};

struct UIFrame
{
    Vec2 size{kDefaultDisplayW, kDefaultDisplayH};
    float dpi = 1.0F;
    Rect game{};
    Rect safe{};
    float scale = 1.0F;
    float scale_x = 1.0F;
    float scale_y = 1.0F;
    float font_scale = 1.0F;

    [[nodiscard]] Rect Window() const { return {0.0F, 0.0F, size.x, size.y}; }

    [[nodiscard]] Rect Safe() const { return safe; }

    [[nodiscard]] float Px(float v) const { return v * scale; }

    [[nodiscard]] float PxX(float v) const { return v * scale_x; }

    [[nodiscard]] float PxY(float v) const { return v * scale_y; }

    [[nodiscard]] float FontPx(float v) const { return v * font_scale; }
};

[[nodiscard]] UIFrame MakeFrame(Vec2 size, float dpi, Rect game, Rect safe, UIScaleParams scales);

[[nodiscard]] UIFrame MakeFrame(Vec2 size, float dpi, Rect game, Rect safe = {},
                                float ui_scale = 1.0F);

enum class ProbeKind : unsigned char
{
    Region,
    Label,
    Value,
};

struct ProbeItem
{
    ProbeKind kind = ProbeKind::Region;
    std::string name;
    Rect rect;
};

struct Probe
{
    std::vector<ProbeItem> items;
};

class Canvas : public runtime::IModCanvas
{
public:
    Canvas(Backend* backend, const UIFrame& frame, Probe* probe = nullptr,
           Layer layer = Layer::Foreground)
        : m_backend(backend), m_frame(frame), m_probe(probe), m_layer(layer)
    {
    }

    [[nodiscard]] const UIFrame& Frame() const { return m_frame; }

    [[nodiscard]] runtime::ModCanvasFrame CanvasFrame() const override
    {
        return {.size = m_frame.size, .safe = m_frame.safe, .dpi = m_frame.dpi};
    }

    [[nodiscard]] float Px(float v) const { return m_frame.Px(v); }

    [[nodiscard]] float PxX(float v) const { return m_frame.PxX(v); }

    [[nodiscard]] float PxY(float v) const { return m_frame.PxY(v); }

    [[nodiscard]] float FontPx(float v) const { return m_frame.FontPx(v); }

    [[nodiscard]] InputState Input() const;

    void SetPixelFontHQ(bool enabled) const;
    [[nodiscard]] Vec2 Measure(std::string_view text, float size, bool bold = false) const;
    [[nodiscard]] Vec2 MeasureGameTextFallback(std::string_view text, float size, bool bold) const;
    [[nodiscard]] std::string Fit(std::string_view text, float size, float max_w,
                                  bool bold = false) const;

    void Text(Vec2 pos, float size, Color32 col, std::string_view text, bool bold = false,
              bool outline = false) const override;
    void GameTextFallback(Vec2 pos, float size, Color32 col, std::string_view text,
                          bool bold) const;
    void Fill(const Rect& r, Color32 col, float rounding = 0.0F) const override;
    void FillMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br,
                        Color32 bl) const override;
    void Border(const Rect& r, Color32 col, float thickness, float rounding = 0.0F) const override;
    void Line(Vec2 a, Vec2 b, Color32 col, float thickness = 1.0F) const override;
    void TriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) const override;
    void CircleFilled(Vec2 center, float radius, Color32 col) const override;
    void Polyline(std::span<const Vec2> pts, Color32 col, float thickness,
                  bool closed = false) const;
    void Image(TextureHandle texture, const Rect& dst, Vec2 uv0 = {0.0F, 0.0F},
               Vec2 uv1 = {1.0F, 1.0F}, Color32 tint = kWhite) const;
    void DrawNineSlice(TextureHandle texture, const Rect& dst, const NineSlice& ns,
                       Color32 tint = kWhite) const;
    void DrawTiled(TextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Vec2 tile_px,
                   Color32 tint = kWhite) const;
    void PushClipRect(const Rect& r, bool intersect = true) const override;
    void PopClipRect() const override;

    void Note(ProbeKind kind, std::string_view name, const Rect& r) const;

private:
    Backend* m_backend;
    UIFrame m_frame;
    Probe* m_probe;
    Layer m_layer;
};

[[nodiscard]] Color32 Color(Color4 c, float alpha = 1.0F);

enum class Anchor : unsigned char
{
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
    TopCenter,
    BottomCenter,
};

class Placer
{
public:
    static constexpr std::size_t kMaxPlaced = 32U;

    explicit Placer(const Rect& bounds, float gap) noexcept : m_bounds(bounds), m_gap(gap) {}

    [[nodiscard]] Rect Place(Anchor anchor, Vec2 size, float margin,
                             std::span<const Rect> avoid = {}) noexcept;

private:
    Rect m_bounds;
    float m_gap;
    std::array<Rect, kMaxPlaced> m_placed{};
    std::size_t m_count = 0U;
};

} // namespace ui
