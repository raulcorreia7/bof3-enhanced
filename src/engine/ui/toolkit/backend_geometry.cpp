#include "engine/core/math/math.h"
#include "engine/ui/toolkit/backend_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

namespace ui::detail
{
namespace
{
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTessMaxError = 0.3F;
constexpr float kMiterInvLen2Max = 100.0F;
constexpr float kMinLen2 = 1.0e-12F;
constexpr Color32 kRgbMask = 0x00FFFFFFU;
constexpr int kArcQuarter = kArcTableSize / 4;
constexpr int kMinAutoSegs = 4;
constexpr int kMaxAutoSegs = 512;
constexpr std::size_t kQuadIndices = 6U;
constexpr std::size_t kThickIndicesPerSeg = 18U;
constexpr std::size_t kThinIndicesPerSeg = 12U;
constexpr std::uint32_t kThickVertsPerPt = 4U;
constexpr std::uint32_t kThinVertsPerPt = 3U;

Vec2 EdgeOutwardNormal(Vec2 a, Vec2 b) noexcept
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float d2 = (dx * dx) + (dy * dy);
    if (d2 <= kMinLen2)
    {
        return {0.0F, 0.0F};
    }
    const float inv = 1.0F / std::sqrt(d2);
    return {dy * inv, -dx * inv};
}

Vec2 MiterNormal(Vec2 n0, Vec2 n1) noexcept
{
    float mx = (n0.x + n1.x) * kHalf;
    float my = (n0.y + n1.y) * kHalf;
    const float d2 = (mx * mx) + (my * my);
    if (d2 > kMinLen2)
    {
        const float inv = std::min(1.0F / d2, kMiterInvLen2Max);
        mx *= inv;
        my *= inv;
    }
    return {mx, my};
}

int CalcCircleAutoSegmentCount(float radius) noexcept
{
    const float rad = std::ceil(radius);
    if (rad <= kTessMaxError)
    {
        return kMinAutoSegs;
    }
    const float ratio = 1.0F - (std::min(kTessMaxError, rad) / rad);
    const float step = std::acos(core::math::Clamp(ratio, -1.0F, 1.0F));
    if (step <= kMinLen2)
    {
        return kMaxAutoSegs;
    }
    const int raw = static_cast<int>(std::ceil(kPi / step));
    const int even = ((raw + 1) / 2) * 2;
    return core::math::Clamp(even, kMinAutoSegs, kMaxAutoSegs);
}

Vec2 ArcTableSample(int idx) noexcept
{
    static const std::array<Vec2, kArcTableSize> kLut = []
    {
        std::array<Vec2, kArcTableSize> table{};
        for (int i = 0; i < kArcTableSize; ++i)
        {
            const float a = static_cast<float>(i) / static_cast<float>(kArcTableSize) * kTwoPi;
            table[static_cast<std::size_t>(i)] = {std::cos(a), std::sin(a)};
        }
        return table;
    }();
    return kLut[static_cast<std::size_t>(core::math::PosMod(idx, kArcTableSize))];
}

void ComputePolylineMiters(std::span<const Vec2> pts, bool closed, std::vector<Vec2>& normals,
                           std::vector<Vec2>& miters)
{
    const std::size_t n = pts.size();
    normals.resize(n);
    const std::size_t segs = closed ? n : n - 1U;
    for (std::size_t i = 0U; i < segs; ++i)
    {
        normals[i] = EdgeOutwardNormal(pts[i], pts[(i + 1U) % n]);
    }
    if (!closed)
    {
        normals[n - 1U] = normals[n - 2U];
    }
    miters.resize(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const bool is_end = !closed && (i == 0U || i == n - 1U);
        miters[i] = is_end ? normals[i] : MiterNormal(normals[(i + n - 1U) % n], normals[i]);
    }
}

template <typename Pred, typename Fn>
void ForEachCmdVertex(NativeDrawList& list, Pred&& skip, Fn&& fn)
{
    list.tmp_seen.assign(list.vertices.size(), 0U);
    for (const NativeCmd& cmd : list.cmds)
    {
        if (skip(cmd))
        {
            continue;
        }
        for (std::uint32_t i = 0U; i < cmd.elem_count; ++i)
        {
            const auto vtx = list.indices[cmd.idx_offset + i];
            if (list.tmp_seen[vtx] == 0U)
            {
                list.tmp_seen[vtx] = 1U;
                fn(list.vertices[vtx]);
            }
        }
    }
}

void SubtractGlyphCover(std::vector<Rect>& parts, const Rect& cover)
{
    // Visit only the pieces present before this cut. The four strips are disjoint.
    for (std::size_t end = parts.size(); end != 0U;)
    {
        Rect r = parts[--end];
        if (!r.Overlaps(cover))
        {
            continue;
        }
        parts[end] = parts.back();
        parts.pop_back();
        if (r.y0 < cover.y0)
        {
            parts.push_back({r.x0, r.y0, r.x1, cover.y0});
            r.y0 = cover.y0;
        }
        if (r.y1 > cover.y1)
        {
            parts.push_back({r.x0, cover.y1, r.x1, r.y1});
            r.y1 = cover.y1;
        }
        if (r.x0 < cover.x0)
        {
            parts.push_back({r.x0, r.y0, cover.x0, r.y1});
        }
        if (r.x1 > cover.x1)
        {
            parts.push_back({cover.x1, r.y0, r.x1, r.y1});
        }
    }
}
} // namespace

float Cross2(Vec2 a, Vec2 b, Vec2 c) noexcept
{
    return ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
}

void AppendArcFast(std::vector<Vec2>& path, Vec2 center, float radius, int min_sample,
                   int max_sample)
{
    if (radius < kMinRounding)
    {
        path.push_back(center);
        return;
    }
    const int auto_segs = CalcCircleAutoSegmentCount(radius);
    int step = core::math::Clamp(kArcTableSize / auto_segs, 1, kArcQuarter);
    const int next_step = step;
    const int range = max_sample - min_sample;
    bool extra_max = false;
    if (step > 1)
    {
        const int overstep = range % step;
        if (overstep > 0)
        {
            extra_max = true;
            if (range > 0)
            {
                step -= (step - overstep) / 2;
            }
        }
    }
    for (int a = min_sample; a <= max_sample; a += step, step = next_step)
    {
        const Vec2 sc = ArcTableSample(a);
        path.emplace_back(center.x + (sc.x * radius), center.y + (sc.y * radius));
    }
    if (extra_max)
    {
        const Vec2 sc = ArcTableSample(max_sample);
        path.emplace_back(center.x + (sc.x * radius), center.y + (sc.y * radius));
    }
}

void BuildRectPath(std::vector<Vec2>& path, Vec2 a, Vec2 b, float rounding)
{
    path.clear();
    float rad = rounding;
    if (rad >= kMinRounding)
    {
        rad = std::min(
            {rad, (std::fabs(b.x - a.x) * kHalf) - 1.0F, (std::fabs(b.y - a.y) * kHalf) - 1.0F});
    }
    if (rad < kMinRounding)
    {
        path.assign({a, {b.x, a.y}, b, {a.x, b.y}});
        return;
    }
    AppendArcFast(path, {a.x + rad, a.y + rad}, rad, kArcQuarter * 2, kArcQuarter * 3);
    AppendArcFast(path, {b.x - rad, a.y + rad}, rad, kArcQuarter * 3, kArcTableSize);
    AppendArcFast(path, {b.x - rad, b.y - rad}, rad, 0, kArcQuarter);
    AppendArcFast(path, {a.x + rad, b.y - rad}, rad, kArcQuarter, kArcQuarter * 2);
}

void NativeDrawList::Reset(Vec2 display_size, Vec2 white)
{
    vertices.clear();
    indices.clear();
    cmds.clear();
    clip_stack.assign({Clip{{0.0F, 0.0F, display_size.x, display_size.y}}});
    frame_scratch.Reset();
    white_uv = white;
}

Rect NativeDrawList::CurrentClip() const noexcept
{
    return clip_stack.empty() ? Rect{} : clip_stack.back().bounds;
}

NativeCmd& NativeDrawList::AcquireCmd(platform::GpuTextureHandle custom_tex,
                                      TextureHandle managed_tex, bool uses_atlas,
                                      platform::gfx::UI2dBlendMode blend)
{
    const Rect clip = CurrentClip();
    const bool shared_edges = !clip_stack.empty() && clip_stack.back().shared_edges;
    if (!cmds.empty())
    {
        NativeCmd& back = cmds.back();
        if (back.custom_tex == custom_tex && back.managed_tex == managed_tex &&
            back.uses_atlas == uses_atlas && back.blend == blend && back.clip.x0 == clip.x0 &&
            back.clip.y0 == clip.y0 && back.clip.x1 == clip.x1 && back.clip.y1 == clip.y1 &&
            back.shared_edges == shared_edges)
        {
            return back;
        }
    }
    cmds.push_back(NativeCmd{
        .clip = clip,
        .elem_count = 0U,
        .idx_offset = static_cast<std::uint32_t>(indices.size()),
        .custom_tex = custom_tex,
        .managed_tex = managed_tex,
        .uses_atlas = uses_atlas,
        .blend = blend,
        .shared_edges = shared_edges,
    });
    return cmds.back();
}

void NativeDrawList::PushQuad(Vec2 p0, Vec2 p1, Vec2 uv0, Vec2 uv1, Color32 c0, Color32 c1,
                              Color32 c2, Color32 c3, platform::GpuTextureHandle custom_tex,
                              TextureHandle managed_tex, bool uses_atlas)
{
    NativeCmd& cmd = AcquireCmd(custom_tex, managed_tex, uses_atlas);
    const auto base = static_cast<std::uint32_t>(vertices.size());
    vertices.push_back({p0.x, p0.y, uv0.x, uv0.y, c0});
    vertices.push_back({p1.x, p0.y, uv1.x, uv0.y, c1});
    vertices.push_back({p1.x, p1.y, uv1.x, uv1.y, c2});
    vertices.push_back({p0.x, p1.y, uv0.x, uv1.y, c3});
    constexpr auto kIndices = 6U;
    const auto offset = indices.size();
    indices.resize(offset + kIndices);
    auto* out = indices.data() + offset;
    out[0] = base;
    out[1] = base + 1U;
    out[2] = base + 2U;
    out[3] = base;
    out[4] = base + 2U;
    out[5] = base + 3U;
    cmd.elem_count += kIndices;
}

void GlyphPass::PushClipped(const Rect& bounds, const Rect& uv, TextureHandle texture) const
{
    const auto overlaps = [&](const Rect& r) { return bounds.Overlaps(r) && !r.Empty(); };
    auto cut = std::find_if(occluders.begin(), occluders.end(), overlaps);
    if (cut == occluders.end())
    {
        Emit(bounds, uv, texture);
        return;
    }
    if (bounds.Empty() || bounds.Inside(*cut))
    {
        return;
    }
    auto& parts = list.tmp_glyph_parts;
    parts.assign(1U, list.CurrentClip());
    do
    {
        SubtractGlyphCover(parts, *cut);
        if (parts.empty())
        {
            return;
        }
        cut = std::find_if(cut + 1, occluders.end(), overlaps);
    } while (cut != occluders.end());

    // Keep the original triangles. Interpolating new UVs changes samples at a cut edge.
    for (const Rect& part : parts)
    {
        if (bounds.Overlaps(part))
        {
            list.clip_stack.push_back({part, true});
            Emit(bounds, uv, texture);
            list.clip_stack.pop_back();
        }
    }
}

void NativeDrawList::AddFringePoly(std::span<const Vec2> cw_pts,
                                   std::span<const std::uint32_t> inner_tris, Color32 col)
{
    const std::size_t n = cw_pts.size();
    if (n < kTriVerts || IsTransparent(col))
    {
        return;
    }
    const core::memory::ArenaScope scratch_scope(frame_scratch.Get());
    std::vector<Vec2> normals_fallback;
    std::span<Vec2> normals = frame_scratch.Get().AllocSpanNoZero<Vec2>(n);
    if (normals.empty())
    {
        normals_fallback.resize(n);
        normals = normals_fallback;
    }
    for (std::size_t i = 0U; i < n; ++i)
    {
        normals[i] = EdgeOutwardNormal(cw_pts[i], cw_pts[(i + 1U) % n]);
    }
    NativeCmd& cmd = AcquireCmd({});
    const auto base = static_cast<std::uint32_t>(vertices.size());
    const Color32 col_trans = col & kRgbMask;
    for (std::size_t i = 0U; i < n; ++i)
    {
        const Vec2 dm = MiterNormal(normals[(i + n - 1U) % n], normals[i]);
        const float ox = dm.x * kHalf;
        const float oy = dm.y * kHalf;
        vertices.push_back({cw_pts[i].x - ox, cw_pts[i].y - oy, white_uv.x, white_uv.y, col});
        vertices.push_back({cw_pts[i].x + ox, cw_pts[i].y + oy, white_uv.x, white_uv.y, col_trans});
    }
    for (const std::uint32_t tri_v : inner_tris)
    {
        indices.push_back(base + (tri_v * 2U));
    }
    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto i0 = static_cast<std::uint32_t>(i);
        const auto i1 = static_cast<std::uint32_t>((i + 1U) % n);
        const std::uint32_t in0 = base + (i0 * 2U);
        const std::uint32_t out0 = in0 + 1U;
        const std::uint32_t in1 = base + (i1 * 2U);
        const std::uint32_t out1 = in1 + 1U;
        const std::array<std::uint32_t, kQuadIndices> quad = {in1, in0, out0, out0, out1, in1};
        indices.insert(indices.end(), quad.begin(), quad.end());
    }
    cmd.elem_count += static_cast<std::uint32_t>(inner_tris.size() + (n * kQuadIndices));
}

void NativeDrawList::FillConvexPoly(std::span<const Vec2> cw_pts, Color32 col)
{
    const std::size_t n = cw_pts.size();
    if (n < kTriVerts || IsTransparent(col))
    {
        return;
    }
    const core::memory::ArenaScope scratch_scope(frame_scratch.Get());
    const std::size_t tri_count = (n - 2U) * kTriVerts;
    std::vector<std::uint32_t> tris_fallback;
    std::span<std::uint32_t> tris = frame_scratch.Get().AllocSpanNoZero<std::uint32_t>(tri_count);
    if (tris.empty())
    {
        tris_fallback.resize(tri_count);
        tris = tris_fallback;
    }
    std::size_t out_idx = 0U;
    for (std::size_t i = 2U; i < n; ++i)
    {
        tris[out_idx++] = 0U;
        tris[out_idx++] = static_cast<std::uint32_t>(i - 1U);
        tris[out_idx++] = static_cast<std::uint32_t>(i);
    }
    AddFringePoly(cw_pts, tris, col);
}

void NativeDrawList::EmitPolylineGeometry(std::span<const Vec2> pts, std::span<const Vec2> miters,
                                          float half_inner, bool is_thick, Color32 col, bool closed)
{
    const std::size_t n = pts.size();
    if (n < 2U)
    {
        return;
    }
    const std::size_t segs = closed ? n : n - 1U;
    NativeCmd& cmd = AcquireCmd({});
    const auto base = static_cast<std::uint32_t>(vertices.size());
    const Color32 col_trans = col & kRgbMask;
    const float half_outer = half_inner + 1.0F;
    const auto push = [&](float x, float y, Color32 c)
    { vertices.push_back({x, y, white_uv.x, white_uv.y, c}); };
    for (std::size_t i = 0U; i < n; ++i)
    {
        const Vec2& p = pts[i];
        const Vec2& m = miters[i];
        if (is_thick)
        {
            push(p.x + (m.x * half_inner), p.y + (m.y * half_inner), col);
            push(p.x - (m.x * half_inner), p.y - (m.y * half_inner), col);
            push(p.x + (m.x * half_outer), p.y + (m.y * half_outer), col_trans);
            push(p.x - (m.x * half_outer), p.y - (m.y * half_outer), col_trans);
        }
        else
        {
            push(p.x, p.y, col);
            push(p.x + m.x, p.y + m.y, col_trans);
            push(p.x - m.x, p.y - m.y, col_trans);
        }
    }
    const std::uint32_t vpp = is_thick ? kThickVertsPerPt : kThinVertsPerPt;
    for (std::size_t i = 0U; i < segs; ++i)
    {
        const std::uint32_t a = base + (static_cast<std::uint32_t>(i) * vpp);
        const std::uint32_t b = base + (static_cast<std::uint32_t>((i + 1U) % n) * vpp);
        const std::array<std::uint32_t, kThickIndicesPerSeg> thick_strip = {
            b,      a,      a + 1U, a + 1U, b + 1U, b,      b,      a,      a + 2U,
            a + 2U, b + 2U, b,      b + 1U, a + 1U, a + 3U, a + 3U, b + 3U, b + 1U};
        const std::array<std::uint32_t, kThinIndicesPerSeg> thin_strip = {
            b, a, a + 2U, a + 2U, b + 2U, b, b + 1U, a + 1U, a, a, b, b + 1U};
        const auto strip = is_thick ? std::span<const std::uint32_t>(thick_strip)
                                    : std::span<const std::uint32_t>(thin_strip);
        indices.insert(indices.end(), strip.begin(), strip.end());
    }
    cmd.elem_count +=
        static_cast<std::uint32_t>(segs * (is_thick ? kThickIndicesPerSeg : kThinIndicesPerSeg));
}

void NativeDrawList::StrokePolyline(std::span<const Vec2> pts, Color32 col, float thickness,
                                    bool closed)
{
    if (pts.size() < 2U || IsTransparent(col))
    {
        return;
    }
    ComputePolylineMiters(pts, closed, tmp_normals, tmp_miters);
    const float thick = std::max(thickness, 1.0F);
    EmitPolylineGeometry(pts, tmp_miters, (thick - 1.0F) * kHalf, thick > 1.0F, col, closed);
}

void NativeDrawList::RescaleManagedTexV(TextureHandle target, float factor)
{
    ForEachCmdVertex(
        *this, [target](const NativeCmd& c) { return c.managed_tex != target; },
        [factor](DrawVertex& v) { v.v *= factor; });
}

void NativeDrawList::RescaleAtlasV(float factor)
{
    ForEachCmdVertex(
        *this, [](const NativeCmd& c)
        { return static_cast<bool>(c.custom_tex) || c.managed_tex != kInvalidTexture; },
        [factor](DrawVertex& v) { v.v *= factor; });
    white_uv.y *= factor;
}

void NativeDrawList::SetWhiteUv(Vec2 uv)
{
    ForEachCmdVertex(
        *this,
        [](const NativeCmd& c)
        {
            return static_cast<bool>(c.custom_tex) || c.uses_atlas ||
                   c.managed_tex != kInvalidTexture;
        },
        [uv](DrawVertex& v)
        {
            v.u = uv.x;
            v.v = uv.y;
        });
    white_uv = uv;
}

} // namespace ui::detail
