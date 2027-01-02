#pragma once

#include "engine/core/memory/arena.h"
#include "engine/platform/api/handles.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/draw_backend.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ui::detail
{

inline constexpr float kHalf = 0.5F;
inline constexpr float kMinRounding = 0.5F;
inline constexpr int kArcTableSize = 48;
inline constexpr std::size_t kTriVerts = 3U;

[[nodiscard]] constexpr bool IsTransparent(Color32 col) noexcept
{
    constexpr Color32 kAlphaMask = 0xFF000000U;
    return (col & kAlphaMask) == 0U;
}

[[nodiscard]] float Cross2(Vec2 a, Vec2 b, Vec2 c) noexcept;
void AppendArcFast(std::vector<Vec2>& path, Vec2 center, float radius, int min_sample,
                   int max_sample);
void BuildRectPath(std::vector<Vec2>& path, Vec2 a, Vec2 b, float rounding);

struct NativeCmd
{
    Rect clip{};
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    platform::GpuTextureHandle custom_tex{};
    TextureHandle managed_tex = kInvalidTexture;
    bool uses_atlas = false;
    platform::gfx::UI2dBlendMode blend = platform::gfx::UI2dBlendMode::Straight;
    bool shared_edges = false;
};

struct NativeDrawList
{
    struct Clip
    {
        Rect bounds;
        bool shared_edges = false;
    };

    std::vector<DrawVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<NativeCmd> cmds;
    std::vector<Clip> clip_stack;
    std::vector<Rect> tmp_glyph_parts;
    std::vector<Vec2> tmp_normals;
    std::vector<Vec2> tmp_miters;
    std::vector<std::uint8_t> tmp_seen;
    core::memory::VirtualArena frame_scratch{1024UZ * 1024UZ};
    Vec2 white_uv{0.0F, 0.0F};

    void Reset(Vec2 display_size, Vec2 white);
    [[nodiscard]] Rect CurrentClip() const noexcept;
    NativeCmd&
    AcquireCmd(platform::GpuTextureHandle custom_tex, TextureHandle managed_tex = kInvalidTexture,
               bool uses_atlas = false,
               platform::gfx::UI2dBlendMode blend = platform::gfx::UI2dBlendMode::Straight);
    void PushQuad(Vec2 p0, Vec2 p1, Vec2 uv0, Vec2 uv1, Color32 c0, Color32 c1, Color32 c2,
                  Color32 c3, platform::GpuTextureHandle custom_tex = {},
                  TextureHandle managed_tex = kInvalidTexture, bool uses_atlas = false);
    void AddFringePoly(std::span<const Vec2> cw_pts, std::span<const std::uint32_t> inner_tris,
                       Color32 col);
    void FillConvexPoly(std::span<const Vec2> cw_pts, Color32 col);
    void EmitPolylineGeometry(std::span<const Vec2> pts, std::span<const Vec2> miters,
                              float half_inner, bool is_thick, Color32 col, bool closed);
    void StrokePolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed);
    void RescaleManagedTexV(TextureHandle target, float factor);
    void RescaleAtlasV(float factor);
    void SetWhiteUv(Vec2 uv);
};

struct GlyphPass
{
    NativeDrawList& list;
    Color32 color;
    std::span<const Rect> occluders;

    void PushGlyph(const Rect& bounds, const Rect& uv,
                   TextureHandle texture = kInvalidTexture) const
    {
        if (occluders.empty())
        {
            Emit(bounds, uv, texture);
            return;
        }
        PushClipped(bounds, uv, texture);
    }

private:
    void Emit(const Rect& bounds, const Rect& uv, TextureHandle texture) const
    {
        list.PushQuad(bounds.Min(), bounds.Max(), uv.Min(), uv.Max(), color, color, color, color,
                      {}, texture, texture == kInvalidTexture);
    }

    void PushClipped(const Rect& bounds, const Rect& uv, TextureHandle texture) const;
};

} // namespace ui::detail
