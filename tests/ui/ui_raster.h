#pragma once

#include "engine/core/math/math.h"
#include "engine/platform/window/host.h"
#include "engine/ui/toolkit/backend.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace runtime::ui_test
{

class Raster
{
public:
    Raster(int w, int h, bool bilinear = false)
        : m_w(w), m_h(h), m_bilinear(bilinear),
          m_px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 0U)
    {
        constexpr std::uint8_t kBgR = 24U;
        constexpr std::uint8_t kBgG = 40U;
        constexpr std::uint8_t kBgB = 30U;
        constexpr std::uint8_t kBgA = 255U;
        for (std::size_t i = 0; i < m_px.size(); i += 4U)
        {
            m_px[i] = kBgR;
            m_px[i + 1U] = kBgG;
            m_px[i + 2U] = kBgB;
            m_px[i + 3U] = kBgA;
        }
    }

    void Draw(const ui::DrawFrameData& data)
    {
        for (const ui::DrawCommand& cmd : data.cmds)
        {
            const ui::CPUTextureView* tex =
                (cmd.texture_index >= 0 &&
                 static_cast<std::size_t>(cmd.texture_index) < data.textures.size())
                    ? &data.textures[static_cast<std::size_t>(cmd.texture_index)]
                    : nullptr;
            for (std::uint32_t i = 0U; i + 2U < cmd.elem_count; i += 3U)
            {
                const std::uint32_t* idx = data.indices.data() + cmd.idx_offset + i;
                Triangle(data.vertices.data() + cmd.vtx_offset, idx, cmd.clip, tex, cmd.blend);
            }
        }
    }

    [[nodiscard]] bool Save(const std::string& path) const
    {
        return platform::SaveRgba32PNG(path, m_px, m_w, m_h);
    }

    [[nodiscard]] int Width() const noexcept { return m_w; }

    [[nodiscard]] int Height() const noexcept { return m_h; }

    [[nodiscard]] std::span<const std::uint8_t> Pixels() const noexcept { return m_px; }

    [[nodiscard]] static bool SaveRgba(const std::string& path, int w, int h,
                                       std::span<const std::uint8_t> rgba)
    {
        return platform::SaveRgba32PNG(path, rgba, w, h);
    }

private:
    static float Edge(ui::Vec2 a, ui::Vec2 b, float px, float py) noexcept
    {
        return ((b.x - a.x) * (py - a.y)) - ((b.y - a.y) * (px - a.x));
    }

    static ui::Color4 Unpack(ui::Color32 c) noexcept
    {
        constexpr ui::Color32 kMask = 0xFFU;
        constexpr unsigned kShiftG = 8U;
        constexpr unsigned kShiftB = 16U;
        constexpr unsigned kShiftA = 24U;
        return {static_cast<float>(c & kMask), static_cast<float>((c >> kShiftG) & kMask),
                static_cast<float>((c >> kShiftB) & kMask),
                static_cast<float>((c >> kShiftA) & kMask)};
    }

    static ui::Color4 FetchTexel(const ui::CPUTextureView* tex, int tx, int ty) noexcept
    {
        constexpr float kByteMax = 255.0F;
        tx = core::math::Clamp(tx, 0, tex->width - 1);
        ty = core::math::Clamp(ty, 0, tex->height - 1);
        const std::size_t stride = tex->alpha8 ? 1U : 4U;
        const std::uint8_t* t =
            tex->pixels + (((static_cast<std::size_t>(ty) * static_cast<std::size_t>(tex->width)) +
                            static_cast<std::size_t>(tx)) *
                           stride);
        if (tex->alpha8)
        {
            return {1.0F, 1.0F, 1.0F, static_cast<float>(t[0]) / kByteMax};
        }
        return {static_cast<float>(t[0]) / kByteMax, static_cast<float>(t[1]) / kByteMax,
                static_cast<float>(t[2]) / kByteMax, static_cast<float>(t[3]) / kByteMax};
    }

    void SampleTexture(const ui::CPUTextureView* tex, float u, float v, ui::Color4& col) const
    {
        if (tex == nullptr || tex->pixels == nullptr || tex->width <= 0 || tex->height <= 0)
        {
            return;
        }
        if (!m_bilinear)
        {
            const ui::Color4 s =
                FetchTexel(tex, static_cast<int>(u * static_cast<float>(tex->width)),
                           static_cast<int>(v * static_cast<float>(tex->height)));
            col.r *= s.r;
            col.g *= s.g;
            col.b *= s.b;
            col.a *= s.a;
            return;
        }
        constexpr float kHalf = 0.5F;
        const float fx = (u * static_cast<float>(tex->width)) - kHalf;
        const float fy = (v * static_cast<float>(tex->height)) - kHalf;
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(std::floor(fy));
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const ui::Color4 s00 = FetchTexel(tex, x0, y0);
        const ui::Color4 s10 = FetchTexel(tex, x0 + 1, y0);
        const ui::Color4 s01 = FetchTexel(tex, x0, y0 + 1);
        const ui::Color4 s11 = FetchTexel(tex, x0 + 1, y0 + 1);
        const float w00 = (1.0F - tx) * (1.0F - ty);
        const float w10 = tx * (1.0F - ty);
        const float w01 = (1.0F - tx) * ty;
        const float w11 = tx * ty;
        col.r *= (s00.r * w00) + (s10.r * w10) + (s01.r * w01) + (s11.r * w11);
        col.g *= (s00.g * w00) + (s10.g * w10) + (s01.g * w01) + (s11.g * w11);
        col.b *= (s00.b * w00) + (s10.b * w10) + (s01.b * w01) + (s11.b * w11);
        col.a *= (s00.a * w00) + (s10.a * w10) + (s01.a * w01) + (s11.a * w11);
    }

    void Triangle(const ui::DrawVertex* verts, const std::uint32_t* idx, const ui::Rect& clip,
                  const ui::CPUTextureView* tex, platform::gfx::UI2dBlendMode blend)
    {
        constexpr float kMinArea = 1.0e-6F;
        constexpr float kHalf = 0.5F;
        constexpr float kEdgeTiePx = 1.0F / 256.0F;
        const ui::DrawVertex& v0 = verts[idx[0]];
        const ui::DrawVertex& v1 = verts[idx[1]];
        const ui::DrawVertex& v2 = verts[idx[2]];
        const ui::Vec2 p0{v0.x, v0.y};
        const ui::Vec2 p1{v1.x, v1.y};
        const ui::Vec2 p2{v2.x, v2.y};
        const float area = Edge(p0, p1, p2.x, p2.y);
        if (std::fabs(area) < kMinArea)
        {
            return;
        }
        const int x0 = std::max({0, static_cast<int>(clip.x0),
                                 static_cast<int>(std::floor(std::min({p0.x, p1.x, p2.x})))});
        const int x1 = std::min({m_w - 1, static_cast<int>(clip.x1) - 1,
                                 static_cast<int>(std::ceil(std::max({p0.x, p1.x, p2.x})))});
        const int y0 = std::max({0, static_cast<int>(clip.y0),
                                 static_cast<int>(std::floor(std::min({p0.y, p1.y, p2.y})))});
        const int y1 = std::min({m_h - 1, static_cast<int>(clip.y1) - 1,
                                 static_cast<int>(std::ceil(std::max({p0.y, p1.y, p2.y})))});
        const float winding = area < 0.0F ? -1.0F : 1.0F;
        const auto covers = [winding](float edge, ui::Vec2 a, ui::Vec2 b)
        {
            const float distance_px = edge * winding / std::hypot(b.x - a.x, b.y - a.y);
            if (winding < 0.0F)
            {
                std::swap(a, b);
            }
            const bool owns_edge = b.y > a.y || (b.y == a.y && b.x < a.x);
            return distance_px > kEdgeTiePx || (distance_px >= -kEdgeTiePx && owns_edge);
        };
        const ui::Color4 c0 = Unpack(v0.col);
        const ui::Color4 c1 = Unpack(v1.col);
        const ui::Color4 c2 = Unpack(v2.col);
        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                const float px = static_cast<float>(x) + kHalf;
                const float py = static_cast<float>(y) + kHalf;
                const float e0 = Edge(p1, p2, px, py);
                const float e1 = Edge(p2, p0, px, py);
                const float e2 = Edge(p0, p1, px, py);
                if (!covers(e0, p1, p2) || !covers(e1, p2, p0) || !covers(e2, p0, p1))
                {
                    continue;
                }
                const float w0 = e0 / area;
                const float w1 = e1 / area;
                const float w2 = 1.0F - w0 - w1;
                ui::Color4 col{(c0.r * w0) + (c1.r * w1) + (c2.r * w2),
                               (c0.g * w0) + (c1.g * w1) + (c2.g * w2),
                               (c0.b * w0) + (c1.b * w1) + (c2.b * w2),
                               (c0.a * w0) + (c1.a * w1) + (c2.a * w2)};
                const float u = (v0.u * w0) + (v1.u * w1) + (v2.u * w2);
                const float v = (v0.v * w0) + (v1.v * w1) + (v2.v * w2);
                SampleTexture(tex, u, v, col);
                Blend(x, y, col, blend);
            }
        }
    }

    void Blend(int x, int y, const ui::Color4& col, platform::gfx::UI2dBlendMode blend)
    {
        constexpr float kByteMax = 255.0F;
        constexpr float kRound = 0.5F;
        std::uint8_t* d = &m_px[((static_cast<std::size_t>(y) * static_cast<std::size_t>(m_w)) +
                                 static_cast<std::size_t>(x)) *
                                4U];
        const float a = col.a / kByteMax;
        const float inv_a = 1.0F - a;
        const float bias = m_bilinear ? kRound : 0.0F;
        const bool premul = blend == platform::gfx::UI2dBlendMode::Premultiplied;
        const float sr = premul ? col.r : (col.r * a);
        const float sg = premul ? col.g : (col.g * a);
        const float sb = premul ? col.b : (col.b * a);
        d[0] = static_cast<std::uint8_t>(
            core::math::Clamp(sr + (static_cast<float>(d[0]) * inv_a) + bias, 0.0F, kByteMax));
        d[1] = static_cast<std::uint8_t>(
            core::math::Clamp(sg + (static_cast<float>(d[1]) * inv_a) + bias, 0.0F, kByteMax));
        d[2] = static_cast<std::uint8_t>(
            core::math::Clamp(sb + (static_cast<float>(d[2]) * inv_a) + bias, 0.0F, kByteMax));
    }

    int m_w;
    int m_h;
    bool m_bilinear = false;
    std::vector<std::uint8_t> m_px;
};

} // namespace engine::ui_test
