#pragma once

#include <cmath>

namespace core::math
{

struct Vec2
{
    float x = 0.0F;
    float y = 0.0F;

    constexpr Vec2() = default;

    constexpr Vec2(float px, float py) : x(px), y(py) {}

    [[nodiscard]] constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }

    [[nodiscard]] constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }

    [[nodiscard]] constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }

    [[nodiscard]] float Length() const { return std::hypot(x, y); }
};

struct Insets
{
    float left = 0.0F;
    float top = 0.0F;
    float right = 0.0F;
    float bottom = 0.0F;
};

struct Rect
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;

    [[nodiscard]] float W() const { return x1 - x0; }

    [[nodiscard]] float H() const { return y1 - y0; }

    [[nodiscard]] bool Empty() const { return x1 <= x0 || y1 <= y0; }

    [[nodiscard]] Rect Inset(float d) const { return {x0 + d, y0 + d, x1 - d, y1 - d}; }

    [[nodiscard]] Rect Deflate(const Insets& in) const
    {
        return {x0 + in.left, y0 + in.top, x1 - in.right, y1 - in.bottom};
    }

    [[nodiscard]] bool Contains(Vec2 p) const
    {
        return p.x >= x0 && p.x < x1 && p.y >= y0 && p.y < y1;
    }

    [[nodiscard]] bool Overlaps(const Rect& o) const
    {
        return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1;
    }

    [[nodiscard]] bool Inside(const Rect& o) const
    {
        return x0 >= o.x0 && y0 >= o.y0 && x1 <= o.x1 && y1 <= o.y1;
    }

    [[nodiscard]] Vec2 Min() const { return {x0, y0}; }

    [[nodiscard]] Vec2 Max() const { return {x1, y1}; }

    [[nodiscard]] Vec2 Centre() const { return {(x0 + x1) / 2.0F, (y0 + y1) / 2.0F}; }
};

} // namespace core::math

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using math::Insets;
using math::Rect;
using math::Vec2;
} // namespace core
