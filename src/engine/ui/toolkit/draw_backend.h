#pragma once

#include "engine/core/math/geometry.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ui
{

using core::math::Vec2;

enum class Device : std::uint8_t
{
    Keyboard,
    PlayStation,
    Xbox,
    Switch,
};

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

using core::math::Rect;

struct GameTextRun
{
    Vec2 pos;
    float size;
    Color32 color;
    std::string_view text;
    bool bold;
    std::span<const Rect> occluders{};
};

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
    float touch_scroll = 0.0F;
    bool mouse_left_clicked = false;
    bool mouse_left_down = false;
    bool mouse_right_clicked = false;
    std::array<bool, 4> arrow_down{};
};

class Backend;

} // namespace ui
