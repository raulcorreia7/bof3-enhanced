#pragma once

#include "base/geometry.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::ui
{

using core::Vec2;

struct Color4
{
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 0.0F;

    constexpr Color4() = default;

    constexpr Color4(float pr, float pg, float pb, float pa) : r(pr), g(pg), b(pb), a(pa) {}
};

using Color32 = std::uint32_t;

[[nodiscard]] constexpr Color32 Rgba32(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                       std::uint8_t a) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    return static_cast<Color32>(r) | (static_cast<Color32>(g) << kShiftG) |
           (static_cast<Color32>(b) << kShiftB) | (static_cast<Color32>(a) << kShiftA);
}

inline constexpr std::uint8_t kFullByte = 255U;
inline constexpr Color32 kWhite = Rgba32(kFullByte, kFullByte, kFullByte, kFullByte);

using TextureHandle = std::uint64_t;
inline constexpr TextureHandle kInvalidTexture = 0U;

struct NineSlice
{
    Vec2 uv_min{};
    Vec2 uv_max{};
    Vec2 uv_inner_min{};
    Vec2 uv_inner_max{};
    float border_l = 0.0F;
    float border_t = 0.0F;
    float border_r = 0.0F;
    float border_b = 0.0F;
};

struct TextInputEvent
{
    std::string text;
    bool backspace = false;
    bool enter = false;
    bool escape = false;
    bool tab = false;
    bool up = false;
    bool down = false;
    bool page_up = false;
    bool page_down = false;
};

using core::Rect;

enum class Layer : std::uint8_t
{
    Foreground = 0,
    Background = 1,
};

enum class ArrowKey : std::uint8_t
{
    Up = 0,
    Down = 1,
    Left = 2,
    Right = 3,
};

inline constexpr float kDefaultDisplayW = 1280.0F;
inline constexpr float kDefaultDisplayH = 720.0F;

struct InputState
{
    Vec2 display_size{kDefaultDisplayW, kDefaultDisplayH};
    Vec2 mouse_pos{-1.0F, -1.0F};
    Vec2 mouse_press_pos{-1.0F, -1.0F};
    float mouse_wheel = 0.0F;
    bool mouse_left_clicked = false;
    bool mouse_right_clicked = false;
    std::array<bool, 4> arrow_down{};
};

class IDrawBackend
{
public:
    virtual ~IDrawBackend() = default;

    virtual void SetLayer(Layer layer) = 0;
    [[nodiscard]] virtual InputState Input() const = 0;
    [[nodiscard]] virtual Vec2 MeasureText(std::string_view text, float size, bool bold) const = 0;
    virtual void AddRectFilled(const Rect& r, Color32 col, float rounding) = 0;
    virtual void AddRect(const Rect& r, Color32 col, float thickness, float rounding) = 0;
    virtual void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br,
                                         Color32 bl) = 0;
    virtual void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness) = 0;
    virtual void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) = 0;
    virtual void AddCircleFilled(Vec2 center, float radius, Color32 col) = 0;
    virtual void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col) = 0;
    virtual void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness,
                             bool closed) = 0;
    virtual void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold) = 0;
    virtual void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1,
                                Color32 tint) = 0;
    virtual void PushClipRect(const Rect& r, bool intersect) = 0;
    virtual void PopClipRect() = 0;

    [[nodiscard]] virtual Vec2 MeasureGameTextFallback(std::string_view text, float size,
                                                       bool bold) const
    {
        return MeasureText(text, size, bold);
    }

    virtual void AddGameTextFallback(Vec2 pos, float size, Color32 col, std::string_view text,
                                     bool bold)
    {
        AddText(pos, size, col, text, bold);
    }
};

} // namespace engine::ui
