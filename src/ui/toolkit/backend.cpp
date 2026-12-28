#include "ui/toolkit/backend.h"

#include "base/math/math.h"
#include "base/memory/arena.h"
#include "base/text/utf8.h"
#include "engine/localization.h"
#include "platform/api/events.h"
#include "platform/api/handles.h"
#include "platform/api/host_os.h"
#include "platform/api/ui2d_renderer.h"
#include "platform/video/ui2d_sdl3.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/font_atlas.h"
#include "ui/toolkit/game_font.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{
constexpr float kHalf = 0.5F, kTwoPi = 2.0F * std::numbers::pi_v<float>,
                kPi = std::numbers::pi_v<float>, kTessMaxError = 0.3F, kMinRounding = 0.5F,
                kMiterInvLen2Max = 100.0F, kMinLen2 = 1.0e-12F;
constexpr Color32 kAlphaMask = 0xFF000000U, kRgbMask = 0x00FFFFFFU;
constexpr int kArcTableSize = 48, kArcQuarter = kArcTableSize / 4, kMinAutoSegs = 4,
              kMaxAutoSegs = 512;
constexpr std::size_t kTriVerts = 3U, kQuadIndices = 6U, kThickIndicesPerSeg = 18U,
                      kThinIndicesPerSeg = 12U;
constexpr std::uint32_t kThickVertsPerPt = 4U, kThinVertsPerPt = 3U;

bool IsTransparent(Color32 col) noexcept
{
    return (col & kAlphaMask) == 0U;
}

float Cross2(Vec2 a, Vec2 b, Vec2 c) noexcept
{
    return ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
}

float SignedArea2(std::span<const Vec2> pts) noexcept
{
    float area = 0.0F;
    const std::size_t n = pts.size();
    for (std::size_t i = 0U; i < n; ++i)
    {
        const Vec2& a = pts[i];
        const Vec2& b = pts[(i + 1U) % n];
        area += (a.x * b.y) - (b.x * a.y);
    }
    return area;
}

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
    const float step = std::acos(core::Clamp(ratio, -1.0F, 1.0F));
    if (step <= kMinLen2)
    {
        return kMaxAutoSegs;
    }
    const int raw = static_cast<int>(std::ceil(kPi / step));
    const int even = ((raw + 1) / 2) * 2;
    return core::Clamp(even, kMinAutoSegs, kMaxAutoSegs);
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
    return kLut[static_cast<std::size_t>(core::PosMod(idx, kArcTableSize))];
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
    int step = core::Clamp(kArcTableSize / auto_segs, 1, kArcQuarter);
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

bool PointInTriangleCw(Vec2 p, Vec2 a, Vec2 b, Vec2 c) noexcept
{
    return Cross2(a, b, p) >= 0.0F && Cross2(b, c, p) >= 0.0F && Cross2(c, a, p) >= 0.0F;
}

bool IsEar(std::span<const Vec2> pts, std::span<const std::uint32_t> ring, std::size_t idx) noexcept
{
    const std::size_t n = ring.size();
    const std::uint32_t i0 = ring[(idx + n - 1U) % n];
    const std::uint32_t i1 = ring[idx];
    const std::uint32_t i2 = ring[(idx + 1U) % n];
    const Vec2 a = pts[i0];
    const Vec2 b = pts[i1];
    const Vec2 c = pts[i2];
    if (Cross2(a, b, c) <= 0.0F)
    {
        return false;
    }
    for (std::size_t j = 0U; j < n; ++j)
    {
        const std::uint32_t v = ring[j];
        if (v == i0 || v == i1 || v == i2)
        {
            continue;
        }
        if (PointInTriangleCw(pts[v], a, b, c))
        {
            return false;
        }
    }
    return true;
}

void TriangulateCwPolygon(std::span<const Vec2> pts, std::vector<std::uint32_t>& ring,
                          std::vector<std::uint32_t>& tris)
{
    tris.clear();
    const std::size_t n = pts.size();
    if (n < kTriVerts)
    {
        return;
    }
    ring.resize(n);
    std::iota(ring.begin(), ring.end(), 0U);
    std::size_t guard = n * n;
    while (ring.size() > kTriVerts && guard-- > 0U)
    {
        bool clipped = false;
        for (std::size_t i = 0U; i < ring.size(); ++i)
        {
            if (IsEar(pts, ring, i))
            {
                const std::size_t sz = ring.size();
                tris.push_back(ring[(i + sz - 1U) % sz]);
                tris.push_back(ring[i]);
                tris.push_back(ring[(i + 1U) % sz]);
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped)
        {
            break;
        }
    }
    if (ring.size() == kTriVerts)
    {
        tris.insert(tris.end(), {ring[0], ring[1], ring[2]});
    }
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

struct NativeCmd
{
    Rect clip{};
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    platform::GpuTextureHandle custom_tex{};
    TextureHandle managed_tex = kInvalidTexture;
    bool uses_atlas = false;
};

struct ManagedNativeTexture
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    const std::vector<std::uint8_t>* external_rgba = nullptr;
    platform::GpuTextureHandle gpu_tex{};
    bool uploaded = false;
    Backend::TexFilter filter = Backend::TexFilter::Linear;
    Backend::TexWrap wrap = Backend::TexWrap::Clamp;

    [[nodiscard]] const std::vector<std::uint8_t>& PixelBytes() const noexcept
    {
        return external_rgba != nullptr ? *external_rgba : rgba;
    }
};

struct NativeTextureTable
{
    struct Slot
    {
        ManagedNativeTexture tex;
        std::uint32_t generation = 1U;
        bool alive = false;
    };

    static constexpr unsigned kGenShift = 32U;
    static constexpr std::uint64_t kIndexMask = 0xFFFFFFFFULL;

    std::vector<Slot> slots;
    std::vector<std::uint32_t> free_indices;
    std::vector<TextureHandle> dirty_handles;

    [[nodiscard]] TextureHandle Allocate(ManagedNativeTexture&& tex)
    {
        std::uint32_t idx = 0U;
        if (!free_indices.empty())
        {
            idx = free_indices.back();
            free_indices.pop_back();
        }
        else
        {
            idx = static_cast<std::uint32_t>(slots.size());
            slots.emplace_back();
        }
        Slot& slot = slots[idx];
        slot.tex = std::move(tex);
        slot.alive = true;
        const auto handle = (static_cast<TextureHandle>(slot.generation) << kGenShift) |
                            static_cast<TextureHandle>(idx + 1U);
        if (!slot.tex.uploaded)
        {
            dirty_handles.push_back(handle);
        }
        return handle;
    }

    [[nodiscard]] ManagedNativeTexture* Find(TextureHandle handle) noexcept
    {
        return const_cast<ManagedNativeTexture*>(std::as_const(*this).Find(handle));
    }

    [[nodiscard]] const ManagedNativeTexture* Find(TextureHandle handle) const noexcept
    {
        if (handle == kInvalidTexture)
        {
            return nullptr;
        }
        const auto raw_idx = static_cast<std::uint32_t>(handle & kIndexMask);
        if (raw_idx == 0U || raw_idx > slots.size())
        {
            return nullptr;
        }
        const auto gen = static_cast<std::uint32_t>(handle >> kGenShift);
        const Slot& slot = slots[raw_idx - 1U];
        return (slot.alive && slot.generation == gen) ? &slot.tex : nullptr;
    }

    bool Free(TextureHandle handle, ManagedNativeTexture& out_tex)
    {
        ManagedNativeTexture* tex = Find(handle);
        if (tex == nullptr)
        {
            return false;
        }
        const auto idx = static_cast<std::uint32_t>(handle & kIndexMask) - 1U;
        Slot& slot = slots[idx];
        out_tex = std::move(slot.tex);
        slot.tex = {};
        slot.alive = false;
        slot.generation = (slot.generation == std::numeric_limits<std::uint32_t>::max())
                              ? 1U
                              : (slot.generation + 1U);
        free_indices.push_back(idx);
        return true;
    }

    void Clear()
    {
        slots.clear();
        free_indices.clear();
        dirty_handles.clear();
    }
};

struct NativeDrawList
{
    std::vector<DrawVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<NativeCmd> cmds;
    std::vector<Rect> clip_stack;
    std::vector<Vec2> tmp_normals;
    std::vector<Vec2> tmp_miters;
    std::vector<std::uint8_t> tmp_seen;
    core::memory::VirtualArena frame_scratch{1024UZ * 1024UZ};
    Vec2 white_uv{0.0F, 0.0F};

    void Reset(Vec2 display_size, Vec2 white)
    {
        vertices.clear();
        indices.clear();
        cmds.clear();
        clip_stack.assign({Rect{0.0F, 0.0F, display_size.x, display_size.y}});
        frame_scratch.Reset();
        white_uv = white;
    }

    [[nodiscard]] Rect CurrentClip() const noexcept
    {
        return clip_stack.empty() ? Rect{} : clip_stack.back();
    }

    NativeCmd& AcquireCmd(platform::GpuTextureHandle custom_tex,
                          TextureHandle managed_tex = kInvalidTexture, bool uses_atlas = false)
    {
        const Rect clip = CurrentClip();
        if (!cmds.empty())
        {
            NativeCmd& back = cmds.back();
            if (back.custom_tex == custom_tex && back.managed_tex == managed_tex &&
                back.uses_atlas == uses_atlas && back.clip.x0 == clip.x0 &&
                back.clip.y0 == clip.y0 && back.clip.x1 == clip.x1 && back.clip.y1 == clip.y1)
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
        });
        return cmds.back();
    }

    void PushQuad(Vec2 p0, Vec2 p1, Vec2 uv0, Vec2 uv1, Color32 c0, Color32 c1, Color32 c2,
                  Color32 c3, platform::GpuTextureHandle custom_tex = {},
                  TextureHandle managed_tex = kInvalidTexture, bool uses_atlas = false)
    {
        NativeCmd& cmd = AcquireCmd(custom_tex, managed_tex, uses_atlas);
        const auto base = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({p0.x, p0.y, uv0.x, uv0.y, c0});
        vertices.push_back({p1.x, p0.y, uv1.x, uv0.y, c1});
        vertices.push_back({p1.x, p1.y, uv1.x, uv1.y, c2});
        vertices.push_back({p0.x, p1.y, uv0.x, uv1.y, c3});
        const std::array<std::uint32_t, 6> q = {base, base + 1U, base + 2U,
                                                base, base + 2U, base + 3U};
        indices.insert(indices.end(), q.begin(), q.end());
        cmd.elem_count += static_cast<std::uint32_t>(q.size());
    }

    void AddFringePoly(std::span<const Vec2> cw_pts, std::span<const std::uint32_t> inner_tris,
                       Color32 col)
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
            vertices.push_back(
                {cw_pts[i].x + ox, cw_pts[i].y + oy, white_uv.x, white_uv.y, col_trans});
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

    void FillConvexPoly(std::span<const Vec2> cw_pts, Color32 col)
    {
        const std::size_t n = cw_pts.size();
        if (n < kTriVerts || IsTransparent(col))
        {
            return;
        }
        const core::memory::ArenaScope scratch_scope(frame_scratch.Get());
        const std::size_t tri_count = (n - 2U) * kTriVerts;
        std::vector<std::uint32_t> tris_fallback;
        std::span<std::uint32_t> tris =
            frame_scratch.Get().AllocSpanNoZero<std::uint32_t>(tri_count);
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

    void EmitPolylineGeometry(std::span<const Vec2> pts, std::span<const Vec2> miters,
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
        cmd.elem_count += static_cast<std::uint32_t>(
            segs * (is_thick ? kThickIndicesPerSeg : kThinIndicesPerSeg));
    }

    void StrokePolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
    {
        if (pts.size() < 2U || IsTransparent(col))
        {
            return;
        }
        ComputePolylineMiters(pts, closed, tmp_normals, tmp_miters);
        const float thick = std::max(thickness, 1.0F);
        EmitPolylineGeometry(pts, tmp_miters, (thick - 1.0F) * kHalf, thick > 1.0F, col, closed);
    }

    template <typename Pred, typename Fn> void ForEachCmdVertex(Pred&& skip, Fn&& fn)
    {
        tmp_seen.assign(vertices.size(), 0U);
        for (const NativeCmd& cmd : cmds)
        {
            if (skip(cmd))
            {
                continue;
            }
            for (std::uint32_t i = 0U; i < cmd.elem_count; ++i)
            {
                const auto vtx = indices[cmd.idx_offset + i];
                if (tmp_seen[vtx] == 0U)
                {
                    tmp_seen[vtx] = 1U;
                    fn(vertices[vtx]);
                }
            }
        }
    }

    void RescaleManagedTexV(TextureHandle target, float factor)
    {
        ForEachCmdVertex([target](const NativeCmd& c) { return c.managed_tex != target; },
                         [factor](DrawVertex& v) { v.v *= factor; });
    }

    void RescaleAtlasV(float factor)
    {
        ForEachCmdVertex(
            [](const NativeCmd& c)
            { return static_cast<bool>(c.custom_tex) || c.managed_tex != kInvalidTexture; },
            [factor](DrawVertex& v) { v.v *= factor; });
        white_uv.y *= factor;
    }

    void SetWhiteUv(Vec2 uv)
    {
        ForEachCmdVertex(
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
};

struct PackedPixelGlyph
{
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    int width = 0;
    int height = 0;
    int bearing_x = 0;
    int advance = 0;
    bool visible = false;
};

struct PixelFontAtlas
{
    static constexpr int kWidth = 512;
    static constexpr int kInitialHeight = 256;
    static constexpr int kMaxHeight = 2048;
    static constexpr int kPad = 1;
    static constexpr std::size_t kRgbaBytes = 4U;
    static constexpr std::size_t kAsciiCacheSize = 128U;
    static constexpr std::uint8_t kAsciiUnknown = 0U;
    static constexpr std::uint8_t kAsciiHit = 1U;
    static constexpr std::uint8_t kAsciiMiss = 2U;

    explicit PixelFontAtlas(bool is_hq = false) noexcept : hq(is_hq) {}

    int height = kInitialHeight;
    int cursor_x = kPad, cursor_y = kPad, row_h = 0;
    AtlasDirtyRect dirty_rect{};
    bool dirty = true, full_dirty = true, hq = false;
    std::uint32_t generation = 0U;

    struct NonAsciiGlyphEntry
    {
        char32_t cp = 0U;
        PackedPixelGlyph glyph{};
    };

    std::vector<std::uint8_t> rgba;
    std::vector<NonAsciiGlyphEntry> cache;
    std::array<PackedPixelGlyph, kAsciiCacheSize> ascii_cache{};
    std::array<std::uint8_t, kAsciiCacheSize> ascii_state{};
    TextureHandle tex_handle = kInvalidTexture;

    void Reset()
    {
        height = kInitialHeight;
        cursor_x = kPad;
        cursor_y = kPad;
        row_h = 0;
        const std::size_t bytes =
            static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(height) * kRgbaBytes;
        rgba.resize(bytes);
        std::ranges::fill(rgba, std::uint8_t{0U});
        cache.clear();
        ascii_state.fill(kAsciiUnknown);
        dirty = full_dirty = true;
        dirty_rect = {};
        ++generation;
    }

    bool EnsureSpace(int w, int h, int& out_x, int& out_y)
    {
        if (rgba.empty())
        {
            Reset();
        }
        if (cursor_x + w + kPad > kWidth)
        {
            cursor_x = kPad;
            cursor_y += row_h + kPad;
            row_h = 0;
        }
        while (cursor_y + h + kPad > height)
        {
            if (height >= kMaxHeight)
            {
                return false;
            }
            const int old_h = height;
            height = std::min(height * 2, kMaxHeight);
            rgba.resize(static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(height) *
                            kRgbaBytes,
                        0U);
            const float scale_v = static_cast<float>(old_h) / static_cast<float>(height);
            for (NonAsciiGlyphEntry& entry : cache)
            {
                entry.glyph.v0 *= scale_v;
                entry.glyph.v1 *= scale_v;
            }
            for (std::size_t i = 0U; i < kAsciiCacheSize; ++i)
            {
                if (ascii_state[i] == kAsciiHit)
                {
                    ascii_cache[i].v0 *= scale_v;
                    ascii_cache[i].v1 *= scale_v;
                }
            }
            ++generation;
        }
        out_x = cursor_x;
        out_y = cursor_y;
        cursor_x += w + kPad;
        row_h = std::max(row_h, h);
        return true;
    }

    void PutPixel(int x, int y) noexcept
    {
        const std::size_t off = ((static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth)) +
                                 static_cast<std::size_t>(x)) *
                                kRgbaBytes;
        constexpr std::uint8_t kOpaque = 255U;
        constexpr std::size_t kAlphaChannelOffset = 3U;
        rgba[off + 0U] = kOpaque;
        rgba[off + 1U] = kOpaque;
        rgba[off + 2U] = kOpaque;
        rgba[off + kAlphaChannelOffset] = kOpaque;
    }

    template <typename PixelFn>
    PackedPixelGlyph PackGlyphPixels(int w, int h, int bearing_x, int advance, bool has_ink,
                                     PixelFn&& is_set)
    {
        PackedPixelGlyph out{
            .width = w,
            .height = h,
            .bearing_x = bearing_x,
            .advance = advance,
        };
        if (!has_ink)
        {
            return out;
        }
        int px = 0;
        int py = 0;
        if (!EnsureSpace(w, h, px, py))
        {
            return out;
        }
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                if (is_set(x, y))
                {
                    PutPixel(px + x, py + y);
                }
            }
        }
        const float inv_w = 1.0F / static_cast<float>(kWidth);
        const float inv_h = 1.0F / static_cast<float>(height);
        out.u0 = static_cast<float>(px) * inv_w;
        out.v0 = static_cast<float>(py) * inv_h;
        out.u1 = static_cast<float>(px + w) * inv_w;
        out.v1 = static_cast<float>(py + h) * inv_h;
        out.visible = true;
        const int x0 =
            (!dirty || full_dirty || dirty_rect.Empty()) ? px : std::min(dirty_rect.x, px);
        const int y0 =
            (!dirty || full_dirty || dirty_rect.Empty()) ? py : std::min(dirty_rect.y, py);
        const int x1 = (!dirty || full_dirty || dirty_rect.Empty())
                           ? (px + w)
                           : std::max(dirty_rect.x + dirty_rect.w, px + w);
        const int y1 = (!dirty || full_dirty || dirty_rect.Empty())
                           ? (py + h)
                           : std::max(dirty_rect.y + dirty_rect.h, py + h);
        dirty_rect = {x0, y0, x1 - x0, y1 - y0};
        dirty = true;
        return out;
    }

    PackedPixelGlyph PackUpscaledGlyph(const UpscaledGlyphMask& glyph)
    {
        bool any = false;
        for (int y = 0; y < glyph.height && !any; ++y)
        {
            any = glyph.rows[static_cast<std::size_t>(y)] != 0U;
        }
        return PackGlyphPixels(glyph.width, glyph.height, glyph.bearing_x, glyph.advance, any,
                               [&glyph](int x, int y) noexcept { return glyph.Pixel(x, y); });
    }

    PackedPixelGlyph PackBitmap(const BitmapGlyph& bitmap)
    {
        if (hq)
        {
            return PackUpscaledGlyph(UpscaleBitmapGlyph2x(bitmap.rows, bitmap.width));
        }
        constexpr int kH = static_cast<int>(BitmapGlyph::kHeight);
        const bool any = std::ranges::any_of(bitmap.rows, [](std::uint16_t r) { return r != 0U; });
        const auto w = static_cast<std::size_t>(bitmap.width);
        return PackGlyphPixels(bitmap.width, kH, 0, bitmap.width, any,
                               [&bitmap, w](int x, int y) noexcept
                               {
                                   return (bitmap.rows[static_cast<std::size_t>(y)] &
                                           (1U << (w - 1U - static_cast<std::size_t>(x)))) != 0U;
                               });
    }

    PackedPixelGlyph PackGameGlyph(const GamePixelGlyph& glyph)
    {
        if (hq)
        {
            return PackUpscaledGlyph(UpscaleGameGlyph2x(glyph));
        }
        const bool any = std::ranges::any_of(glyph.rows, [](std::uint8_t r) { return r != 0U; });
        constexpr std::uint8_t kHighBitMask = 0x80U;
        return PackGlyphPixels(glyph.width, kGamePixelGlyphHeight, glyph.bearing_x, glyph.advance,
                               any,
                               [&glyph](int x, int y) noexcept
                               {
                                   return (glyph.rows[static_cast<std::size_t>(y)] &
                                           (kHighBitMask >> static_cast<unsigned>(x))) != 0U;
                               });
    }

    static const BitmapGlyph* FindHexGlyph(const Localization* localization, char32_t cp) noexcept
    {
        constexpr auto kFirstNonAscii = 0x80U;
        if (cp < kFirstNonAscii || localization == nullptr)
        {
            return nullptr;
        }
        for (const auto* font :
             {&localization->ModFont(), &localization->Font(), &localization->LanguageFont()})
        {
            if (const auto* glyph = font->Find(cp))
            {
                return glyph;
            }
        }
        return nullptr;
    }

    const PackedPixelGlyph* LookupOrPack(char32_t cp, const Localization* localization)
    {
        if (cp < kAsciiCacheSize)
        {
            const auto idx = static_cast<std::size_t>(cp);
            if (ascii_state[idx] == kAsciiHit)
            {
                return &ascii_cache[idx];
            }
            if (ascii_state[idx] == kAsciiMiss)
            {
                return nullptr;
            }
            if (const auto* game = LookupGamePixelGlyph(cp))
            {
                ascii_cache[idx] = PackGameGlyph(*game);
                ascii_state[idx] = kAsciiHit;
                return &ascii_cache[idx];
            }
            ascii_state[idx] = kAsciiMiss;
            return nullptr;
        }
        const auto it = std::ranges::lower_bound(cache, cp, {}, &NonAsciiGlyphEntry::cp);
        if (it != cache.end() && it->cp == cp)
        {
            return &it->glyph;
        }
        if (const auto* hex = FindHexGlyph(localization, cp))
        {
            return &cache.insert(it, NonAsciiGlyphEntry{.cp = cp, .glyph = PackBitmap(*hex)})
                        ->glyph;
        }
        if (const auto* game = LookupGamePixelGlyph(cp))
        {
            return &cache.insert(it, NonAsciiGlyphEntry{.cp = cp, .glyph = PackGameGlyph(*game)})
                        ->glyph;
        }
        return nullptr;
    }
};

platform::GpuTextureHandle ResolveNativeGPUTexture(const NativeCmd& c,
                                                   platform::GpuTextureHandle atlas_tex,
                                                   const ManagedNativeTexture* managed_tex) noexcept
{
    if (c.custom_tex)
    {
        return c.custom_tex;
    }
    if (c.managed_tex != kInvalidTexture)
    {
        return managed_tex != nullptr ? managed_tex->gpu_tex : platform::GpuTextureHandle{};
    }
    return c.uses_atlas ? atlas_tex : platform::GpuTextureHandle{};
}

void AppendNativeListToGPU(const NativeDrawList& list, platform::GpuTextureHandle atlas_tex,
                           const NativeTextureTable& textures,
                           std::vector<platform::gfx::UI2dVertex>& verts,
                           std::vector<std::uint32_t>& idxs,
                           std::vector<platform::gfx::UI2dDrawCmd>& cmds)
{
    const auto base_vtx = static_cast<std::uint32_t>(verts.size());
    const auto base_idx = static_cast<std::uint32_t>(idxs.size());
    static_assert(sizeof(DrawVertex) == sizeof(platform::gfx::UI2dVertex) &&
                  offsetof(DrawVertex, col) == offsetof(platform::gfx::UI2dVertex, col));
    if (!list.vertices.empty())
    {
        verts.resize(verts.size() + list.vertices.size());
        std::memcpy(static_cast<void*>(verts.data() + base_vtx), list.vertices.data(),
                    list.vertices.size() * sizeof(DrawVertex));
    }
    idxs.reserve(idxs.size() + list.indices.size());
    idxs.insert(idxs.end(), list.indices.begin(), list.indices.end());
    cmds.reserve(cmds.size() + list.cmds.size());
    for (const NativeCmd& c : list.cmds)
    {
        auto filter = platform::gfx::UITexFilter::Linear;
        float tex_w = 0.0F;
        float tex_h = 0.0F;
        const ManagedNativeTexture* managed =
            (c.managed_tex != kInvalidTexture) ? textures.Find(c.managed_tex) : nullptr;
        if (managed != nullptr)
        {
            filter = static_cast<platform::gfx::UITexFilter>(managed->filter);
            tex_w = static_cast<float>(managed->width);
            tex_h = static_cast<float>(managed->height);
        }
        cmds.push_back(platform::gfx::UI2dDrawCmd{
            .clip_x0 = c.clip.x0,
            .clip_y0 = c.clip.y0,
            .clip_x1 = c.clip.x1,
            .clip_y1 = c.clip.y1,
            .elem_count = c.elem_count,
            .idx_offset = base_idx + c.idx_offset,
            .vtx_offset = base_vtx,
            .texture = ResolveNativeGPUTexture(c, atlas_tex, managed),
            .tex_w = tex_w,
            .tex_h = tex_h,
            .filter = filter,
            .repeat = managed != nullptr && managed->wrap == Backend::TexWrap::Repeat,
        });
    }
}

int RegisterNativeCaptureTex(TextureHandle handle, const NativeTextureTable& textures,
                             std::vector<std::pair<TextureHandle, int>>& seen, DrawFrameData& out)
{
    for (const auto& [cached_handle, cached_idx] : seen)
    {
        if (cached_handle == handle)
        {
            return cached_idx;
        }
    }
    const ManagedNativeTexture* tex = textures.Find(handle);
    if (tex == nullptr || tex->PixelBytes().empty())
    {
        return -1;
    }
    const int idx = static_cast<int>(out.textures.size());
    out.textures.push_back(CPUTextureView{
        .pixels = tex->PixelBytes().data(),
        .width = tex->width,
        .height = tex->height,
        .alpha8 = false,
    });
    seen.emplace_back(handle, idx);
    return idx;
}

void AppendNativeListToCapture(const NativeDrawList& list, const NativeTextureTable& textures,
                               std::vector<std::pair<TextureHandle, int>>& seen, DrawFrameData& out)
{
    const auto base_vtx = static_cast<std::uint32_t>(out.vertices.size());
    const auto base_idx = static_cast<std::uint32_t>(out.indices.size());
    out.vertices.reserve(out.vertices.size() + list.vertices.size());
    out.vertices.insert(out.vertices.end(), list.vertices.begin(), list.vertices.end());
    out.indices.reserve(out.indices.size() + list.indices.size());
    out.indices.insert(out.indices.end(), list.indices.begin(), list.indices.end());
    out.cmds.reserve(out.cmds.size() + list.cmds.size());
    for (const NativeCmd& c : list.cmds)
    {
        int tex_idx = 0;
        if (c.custom_tex)
        {
            tex_idx = -1;
        }
        else if (c.managed_tex != kInvalidTexture)
        {
            tex_idx = RegisterNativeCaptureTex(c.managed_tex, textures, seen, out);
        }
        out.cmds.push_back(DrawCommand{
            .clip = c.clip,
            .elem_count = c.elem_count,
            .idx_offset = base_idx + c.idx_offset,
            .vtx_offset = base_vtx,
            .texture_index = tex_idx,
        });
    }
}

} // namespace

struct Backend::Impl
{
    explicit Impl(const Localization* localization)
        : m_localization(localization), m_atlas(localization),
          m_font_revision(localization != nullptr ? localization->FontRevision() : 0U)
    {
    }

    ~Impl() { Shutdown(); }

    bool InitGPU(platform::WindowHandle window, platform::GpuDeviceHandle device,
                 platform::TextureFormat color_format)
    {
        Shutdown();
        if (!m_batcher.Init(device, color_format))
        {
            Shutdown();
            return false;
        }
        m_window = window;
        m_gpu_mode = true;
        m_ready = true;
        return true;
    }

    bool EnsureSwapchainFormat(platform::TextureFormat color_format)
    {
        return m_gpu_mode && m_ready && m_batcher.EnsureSwapchainFormat(color_format);
    }

    bool InitHeadless()
    {
        Shutdown();
        m_gpu_mode = false;
        m_ready = true;
        return true;
    }

    void Shutdown()
    {
        SetTextInputActive(false);
        for (NativeTextureTable::Slot& slot : m_textures.slots)
        {
            if (slot.alive)
            {
                m_batcher.ReleaseTexture(slot.tex.gpu_tex);
            }
        }
        m_textures.Clear();
        if (m_atlas_tex)
        {
            m_batcher.ReleaseTexture(m_atlas_tex);
            m_atlas_tex = {};
        }
        m_atlas_tex_w = 0;
        m_atlas_tex_h = 0;
        m_atlas.Reset();
        for (PixelFontAtlas& pixel_atlas : m_pixel_atlases)
        {
            pixel_atlas.tex_handle = kInvalidTexture;
            pixel_atlas.Reset();
        }
        m_batcher.Shutdown();
        m_window = {};
        m_gpu_mode = false;
        m_ready = false;
    }

    void HandlePointerButton(const platform::PointerButtonEvent& ptr)
    {
        m_mouse_pos = {ptr.x, ptr.y};
        if (ptr.is_down)
        {
            if (ptr.is_left)
            {
                m_left_pressed = true;
                m_left_press_pos = {ptr.x, ptr.y};
            }
            else if (ptr.is_right)
            {
                m_right_pressed = true;
            }
            return;
        }
        if (ptr.is_up && ptr.is_left && m_left_pressed)
        {
            m_pending_left_click = true;
            m_pending_left_press_pos = m_left_press_pos;
            m_left_pressed = false;
        }
        else if (ptr.is_up && ptr.is_right && m_right_pressed)
        {
            m_pending_right_click = true;
            m_right_pressed = false;
        }
    }

    void ResetTouchFinger() noexcept
    {
        m_touch_finger_id.reset();
        m_touch_dragging = false;
        m_left_pressed = false;
    }

    void HandleTouchMotion(Vec2 pos) noexcept
    {
        constexpr float kTouchDragSlopPx = 10.0F;
        constexpr float kTouchScrollStepPx = 28.0F;
        m_mouse_pos = pos;
        const float dx = pos.x - m_touch_start.x;
        const float dy_start = pos.y - m_touch_start.y;
        const float slop = kTouchDragSlopPx * m_dpi;
        if (!m_touch_dragging && ((dx * dx) + (dy_start * dy_start)) >= (slop * slop))
        {
            m_touch_dragging = true;
            m_left_pressed = false;
        }
        if (m_touch_dragging)
        {
            m_pending_wheel += (pos.y - m_touch_last.y) / (kTouchScrollStepPx * m_dpi);
        }
        m_touch_last = pos;
    }

    void HandleTouchEvent(const platform::HostEvent& event) noexcept
    {
        const auto& f = event.touch;
        const Vec2 pos{f.x * m_display_size.x, f.y * m_display_size.y};
        if (event.type == platform::HostEventType::FingerDown)
        {
            if (!m_touch_finger_id.has_value())
            {
                m_touch_finger_id = f.finger_id;
                m_touch_start = m_touch_last = m_mouse_pos = m_left_press_pos = pos;
                m_touch_dragging = false;
                m_left_pressed = true;
            }
            return;
        }
        if (m_touch_finger_id != f.finger_id)
        {
            return;
        }
        if (event.type == platform::HostEventType::FingerMotion)
        {
            HandleTouchMotion(pos);
            return;
        }
        if (event.type == platform::HostEventType::FingerUp && !m_touch_dragging)
        {
            m_mouse_pos = pos;
            m_pending_left_click = true;
            m_pending_left_press_pos = m_left_press_pos;
        }
        ResetTouchFinger();
    }

    static bool IsTouchFingerEvent(platform::HostEventType type) noexcept
    {
        return type == platform::HostEventType::FingerDown ||
               type == platform::HostEventType::FingerMotion ||
               type == platform::HostEventType::FingerUp ||
               type == platform::HostEventType::FingerCanceled;
    }

    static bool IsSyntheticTouchMouseEvent(const platform::HostEvent& event) noexcept
    {
        if (event.type == platform::HostEventType::MouseButtonDown ||
            event.type == platform::HostEventType::MouseButtonUp ||
            event.type == platform::HostEventType::MouseMotion)
        {
            return event.pointer.from_touch;
        }
        return false;
    }

    void ProcessEvent(const platform::HostEvent& event)
    {
        if (m_text_input_active)
        {
            CaptureTextInputEvent(event, m_text_input);
        }
        if (IsTouchFingerEvent(event.type))
        {
            HandleTouchEvent(event);
            return;
        }
        if (IsSyntheticTouchMouseEvent(event))
        {
            return;
        }
        platform::PointerButtonEvent ptr{};
        if (platform::ReadPointerButtonEvent(event, ptr))
        {
            HandlePointerButton(ptr);
        }
        else if (event.type == platform::HostEventType::MouseMotion)
        {
            m_mouse_pos = {event.pointer.x, event.pointer.y};
        }
        else if (event.type == platform::HostEventType::MouseWheel)
        {
            m_mouse_pos = {event.pointer.mouse_x, event.pointer.mouse_y};
            m_pending_wheel += event.pointer.wheel_flipped ? -event.pointer.y : event.pointer.y;
        }
        else if (event.type == platform::HostEventType::KeyDown ||
                 event.type == platform::HostEventType::KeyUp)
        {
            UpdateArrowKey(event.key.key, event.type == platform::HostEventType::KeyDown);
        }
        else if (event.type == platform::HostEventType::WindowFocusLost ||
                 event.type == platform::HostEventType::WillEnterBackground)
        {
            ClearTransientInput();
        }
        else if (event.type == platform::HostEventType::WindowResized ||
                 event.type == platform::HostEventType::WindowFocusGained)
        {
            m_metrics_dirty = true;
        }
    }

    void RefreshWindowMetrics() noexcept
    {
        if (!m_window || (!m_metrics_dirty && m_cached_fb.x > 0.0F && m_cached_fb.y > 0.0F))
        {
            return;
        }
        int w = 0, h = 0;
        if (platform::HostOs().WindowSize(m_window, w, h) && w > 0 && h > 0)
        {
            m_display_size = {static_cast<float>(w), static_cast<float>(h)};
        }
        const float scale = platform::HostOs().WindowDisplayScale(m_window);
        m_dpi = std::isfinite(scale) && scale > 0.0F ? scale : 1.0F;
        if (platform::HostOs().WindowSizeInPixels(m_window, w, h) && w > 0 && h > 0)
        {
            m_cached_fb = {static_cast<float>(w), static_cast<float>(h)};
        }
        m_metrics_dirty = false;
    }

    void UpdateFrameMetrics(Vec2 display_size)
    {
        if (const std::uint64_t rev = m_localization ? m_localization->FontRevision() : 0U;
            m_font_revision != rev)
        {
            m_atlas.Reset();
            m_pixel_atlases[0].Reset();
            m_pixel_atlases[1].Reset();
            m_font_revision = rev;
        }
        if (m_gpu_mode)
        {
            RefreshWindowMetrics();
        }
        else if (std::isfinite(display_size.x) && std::isfinite(display_size.y) &&
                 display_size.x > 0.0F && display_size.y > 0.0F)
        {
            m_display_size = display_size;
            m_dpi = 1.0F;
        }
    }

    void BeginFrame(Vec2 display_size)
    {
        if (!m_ready)
        {
            return;
        }
        // Change atlases only between frames so draw commands retain valid UVs.
        UpdateFrameMetrics(display_size);
        m_frame_wheel = std::exchange(m_pending_wheel, 0.0F);
        m_frame_left_click = std::exchange(m_pending_left_click, false);
        m_frame_left_press_pos = std::exchange(m_pending_left_press_pos, Vec2{-1.0F, -1.0F});
        m_frame_right_click = std::exchange(m_pending_right_click, false);
        const Vec2 white = m_atlas.Ready() ? m_atlas.WhiteUv() : Vec2{kHalf, kHalf};
        m_bg.Reset(m_display_size, white);
        m_fg.Reset(m_display_size, white);
        m_layer = Layer::Foreground;
    }

    void EndFrame() {}

    void PrepareGPU(platform::CommandBufferHandle cmd)
    {
        if (!m_ready || !m_gpu_mode || !cmd)
        {
            return;
        }
        SyncAtlasTexture(cmd);
        SyncManagedTextures(cmd);
        m_gpu_verts.clear();
        m_gpu_indices.clear();
        m_gpu_cmds.clear();
        AppendNativeListToGPU(m_bg, m_atlas_tex, m_textures, m_gpu_verts, m_gpu_indices,
                              m_gpu_cmds);
        AppendNativeListToGPU(m_fg, m_atlas_tex, m_textures, m_gpu_verts, m_gpu_indices,
                              m_gpu_cmds);
        if (!m_gpu_cmds.empty())
        {
            m_batcher.Prepare(cmd, m_gpu_verts, m_gpu_indices);
        }
    }

    [[nodiscard]] bool HasGPUDrawCommands() const noexcept { return !m_gpu_cmds.empty(); }

    void RenderGPU(platform::CommandBufferHandle cmd, platform::RenderPassHandle pass)
    {
        if (!m_ready || !m_gpu_mode || !cmd || !pass)
        {
            return;
        }
        RefreshWindowMetrics();
        const Vec2 fb = m_window ? m_cached_fb : m_display_size;
        if (m_display_size.x <= 0.0F || m_display_size.y <= 0.0F || fb.x <= 0.0F || fb.y <= 0.0F)
        {
            return;
        }
        m_batcher.Render(cmd, pass, m_display_size.x, m_display_size.y, fb.x, fb.y, m_gpu_cmds);
    }

    void SetLayer(Layer layer) { m_layer = layer; }

    [[nodiscard]] InputState Input() const
    {
        return InputState{
            .display_size = m_display_size,
            .mouse_pos = m_mouse_pos,
            .mouse_press_pos = m_frame_left_press_pos,
            .mouse_wheel = m_frame_wheel,
            .mouse_left_clicked = m_frame_left_click,
            .mouse_left_down = m_left_pressed,
            .mouse_right_clicked = m_frame_right_click,
            .arrow_down = m_arrow_down,
        };
    }

    void ClearTransientInput()
    {
        m_arrow_down.fill(false);
        m_left_pressed = false;
        m_right_pressed = false;
        m_pending_left_click = false;
        m_pending_right_click = false;
        m_pending_left_press_pos = {-1.0F, -1.0F};
        m_pending_wheel = 0.0F;
        m_touch_finger_id.reset();
        m_touch_dragging = false;
        m_frame_left_click = false;
        m_frame_right_click = false;
        m_frame_left_press_pos = {-1.0F, -1.0F};
        m_frame_wheel = 0.0F;
        m_text_input = {};
    }

    void SetTextInputActive(bool active)
    {
        if (m_text_input_active == active)
        {
            return;
        }
        m_text_input_active = active;
        if (!active)
        {
            m_text_input = {};
        }
        if (m_window)
        {
            if (active)
            {
                platform::HostOs().StartTextInput(m_window);
            }
            else
            {
                platform::HostOs().StopTextInput(m_window);
            }
        }
    }

    [[nodiscard]] TextInputEvent ConsumeTextInput() { return std::exchange(m_text_input, {}); }

    void SetPixelFontHQ(bool enabled) noexcept { m_pixel_hq = enabled; }

    [[nodiscard]] bool PixelFontHQ() const noexcept { return m_pixel_hq; }

    [[nodiscard]] std::uint32_t PixelAtlasGeneration() const noexcept
    {
        return ActivePixelAtlas().generation;
    }

    [[nodiscard]] PixelFontAtlas& ActivePixelAtlas() const noexcept
    {
        return m_pixel_atlases[m_pixel_hq ? 1U : 0U];
    }

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold,
                                   FontLayout layout) const
    {
        if (text.empty() || size <= 0.0F || !EnsureAtlas())
        {
            return {};
        }
        if (layout == FontLayout::Game)
        {
            return MeasureGameText(text, size, bold);
        }
        return m_atlas.MeasureText(text, size, bold, layout);
    }

    [[nodiscard]] Vec2 MeasureGameText(std::string_view text, float size, bool bold) const
    {
        float line_w = 0.0F;
        float max_w = 0.0F;
        float total_h = size;
        std::size_t idx = 0U;
        while (idx < text.size())
        {
            const std::size_t start = idx;
            const char32_t cp = core::NextUTF8Codepoint(text, idx);
            if (cp == U'\r')
            {
                continue;
            }
            if (cp == U'\n')
            {
                max_w = std::max(max_w, line_w);
                line_w = 0.0F;
                total_h += size;
                continue;
            }
            PixelFontAtlas& atlas = ActivePixelAtlas();
            const std::uint32_t prev_gen = atlas.generation;
            const int prev_h = atlas.height;
            if (const auto* pg = atlas.LookupOrPack(cp, m_localization))
            {
                if (atlas.generation != prev_gen && atlas.height > prev_h &&
                    atlas.tex_handle != kInvalidTexture)
                {
                    const float factor =
                        static_cast<float>(prev_h) / static_cast<float>(atlas.height);
                    m_bg.RescaleManagedTexV(atlas.tex_handle, factor);
                    m_fg.RescaleManagedTexV(atlas.tex_handle, factor);
                }
                const float scale = size / static_cast<float>(pg->height);
                line_w += static_cast<float>(pg->advance) * scale;
            }
            else
            {
                line_w +=
                    m_atlas
                        .MeasureText(text.substr(start, idx - start), size, bold, FontLayout::Game)
                        .x;
            }
        }
        return {std::max(max_w, line_w), total_h};
    }

    [[nodiscard]] std::string FitText(std::string_view text, float size, float max_w, bool bold,
                                      FontLayout layout) const
    {
        if (text.empty() || size <= 0.0F || !EnsureAtlas())
        {
            constexpr float kRoundingSlack = 0.5F;
            return 0.0F <= max_w + kRoundingSlack ? std::string(text) : std::string("...");
        }
        return m_atlas.FitText(text, size, max_w, bold, layout);
    }

    [[nodiscard]] DrawFrameData CaptureDrawData()
    {
        DrawFrameData out;
        if (!m_ready)
        {
            return out;
        }
        static constexpr std::array<std::uint8_t, 4> kWhitePixel = {255U, 255U, 255U, 255U};
        out.textures.push_back(m_atlas.Ready() ? m_atlas.TextureView()
                                               : CPUTextureView{kWhitePixel.data(), 1, 1, false});
        m_capture_seen.clear();
        AppendNativeListToCapture(m_bg, m_textures, m_capture_seen, out);
        AppendNativeListToCapture(m_fg, m_textures, m_capture_seen, out);
        return out;
    }

    [[nodiscard]] TextureHandle CreateTextureRgba8(int width, int height,
                                                   std::span<const std::uint8_t> rgba,
                                                   Backend::TexFilter filter, Backend::TexWrap wrap)
    {
        constexpr std::size_t kRgbaBytes = 4U;
        if (width <= 0 || height <= 0)
        {
            return kInvalidTexture;
        }
        const auto w = static_cast<std::size_t>(width);
        const auto h = static_cast<std::size_t>(height);
        if (w > std::numeric_limits<std::size_t>::max() / h)
        {
            return kInvalidTexture;
        }
        const std::size_t pixels = w * h;
        if (pixels > std::numeric_limits<std::size_t>::max() / kRgbaBytes)
        {
            return kInvalidTexture;
        }
        const std::size_t expected = pixels * kRgbaBytes;
        if (rgba.size() < expected)
        {
            return kInvalidTexture;
        }
        ManagedNativeTexture tex;
        tex.width = width;
        tex.height = height;
        tex.filter = filter;
        tex.wrap = wrap;
        tex.rgba.assign(rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(expected));
        return m_textures.Allocate(std::move(tex));
    }

    void DestroyTexture(TextureHandle handle)
    {
        ManagedNativeTexture released;
        if (!m_textures.Free(handle, released))
        {
            return;
        }
        m_batcher.ReleaseTexture(released.gpu_tex);
    }

    void AddRectFilled(const Rect& r, Color32 col, float rounding)
    {
        if (IsTransparent(col) || r.Empty())
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        if (rounding < kMinRounding)
        {
            dl.PushQuad(r.Min(), r.Max(), dl.white_uv, dl.white_uv, col, col, col, col);
            return;
        }
        BuildRectPath(m_tmp_path, r.Min(), r.Max(), rounding);
        dl.FillConvexPoly(m_tmp_path, col);
    }

    void AddRect(const Rect& r, Color32 col, float thickness, float rounding)
    {
        if (IsTransparent(col))
        {
            return;
        }
        BuildRectPath(m_tmp_path, {r.x0 + kHalf, r.y0 + kHalf}, {r.x1 - kHalf, r.y1 - kHalf},
                      rounding);
        ActiveList().StrokePolyline(m_tmp_path, col, thickness, true);
    }

    void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl)
    {
        if (IsTransparent(tl | tr | br | bl))
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        dl.PushQuad(r.Min(), r.Max(), dl.white_uv, dl.white_uv, tl, tr, br, bl);
    }

    void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness)
    {
        const std::array<Vec2, 2> pts = {{{a.x + kHalf, a.y + kHalf}, {b.x + kHalf, b.y + kHalf}}};
        ActiveList().StrokePolyline(pts, col, thickness, false);
    }

    void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col)
    {
        std::array<Vec2, kTriVerts> pts = {{a, b, c}};
        if (Cross2(a, b, c) < 0.0F)
        {
            std::swap(pts[1], pts[2]);
        }
        ActiveList().FillConvexPoly(pts, col);
    }

    void AddCircleFilled(Vec2 center, float radius, Color32 col)
    {
        if (IsTransparent(col) || radius < kMinRounding)
        {
            return;
        }
        m_tmp_path.clear();
        AppendArcFast(m_tmp_path, center, radius, 0, kArcTableSize);
        if (!m_tmp_path.empty())
        {
            m_tmp_path.pop_back();
        }
        ActiveList().FillConvexPoly(m_tmp_path, col);
    }

    void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col)
    {
        if (pts.size() < kTriVerts || IsTransparent(col))
        {
            return;
        }
        m_tmp_path.assign(pts.begin(), pts.end());
        if (SignedArea2(m_tmp_path) < 0.0F)
        {
            std::ranges::reverse(m_tmp_path);
        }
        TriangulateCwPolygon(m_tmp_path, m_tmp_ring, m_tmp_tris);
        ActiveList().AddFringePoly(m_tmp_path, m_tmp_tris, col);
    }

    void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
    {
        ActiveList().StrokePolyline(pts, col, thickness, closed);
    }

    void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold,
                 FontLayout layout)
    {
        if (!m_ready || IsTransparent(col) || size <= 0.0F || text.empty() || !EnsureAtlas())
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        const float baked_size = FontAtlas::QuantizeSize(size * m_dpi);
        const float scale = size / baked_size;
        const float origin_x = std::round(pos.x * m_dpi) / m_dpi;
        float x = origin_x;
        float y = std::round(pos.y * m_dpi) / m_dpi;
        std::size_t idx = 0U;
        while (idx < text.size())
        {
            const char32_t cp = core::NextUTF8Codepoint(text, idx);
            if (cp == U'\r')
            {
                continue;
            }
            if (cp == U'\n')
            {
                x = origin_x;
                y += size;
                continue;
            }
            if (layout == FontLayout::Game)
            {
                EmitGameGlyph(dl, cp, size, baked_size, bold, scale, col, x, y);
            }
            else
            {
                EmitGlyph(dl, cp, baked_size, bold, layout, scale, col, x, y);
            }
        }
    }

    void PushTexturedQuad(const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint,
                          platform::GpuTextureHandle custom, TextureHandle managed)
    {
        if ((!custom && managed == kInvalidTexture) || IsTransparent(tint) || dst.Empty())
        {
            return;
        }
        ActiveList().PushQuad(dst.Min(), dst.Max(), uv0, uv1, tint, tint, tint, tint, custom,
                              managed);
    }

    void AddImage(platform::GpuTextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1,
                  Color32 tint)
    {
        PushTexturedQuad(dst, uv0, uv1, tint, texture, kInvalidTexture);
    }

    void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint)
    {
        PushTexturedQuad(dst, uv0, uv1, tint, {}, handle);
    }

    void PushClipRect(const Rect& r, bool intersect)
    {
        NativeDrawList& dl = ActiveList();
        Rect next = r;
        if (intersect && !dl.clip_stack.empty())
        {
            const Rect& cur = dl.clip_stack.back();
            next = Rect{std::max(next.x0, cur.x0), std::max(next.y0, cur.y0),
                        std::min(next.x1, cur.x1), std::min(next.y1, cur.y1)};
        }
        dl.clip_stack.push_back(next);
    }

    void PopClipRect()
    {
        NativeDrawList& dl = ActiveList();
        if (dl.clip_stack.size() > 1U)
        {
            dl.clip_stack.pop_back();
        }
    }

private:
    void EnsurePixelTexture(PixelFontAtlas& atlas)
    {
        if (atlas.rgba.empty())
        {
            atlas.Reset();
        }
        if (atlas.tex_handle == kInvalidTexture)
        {
            ManagedNativeTexture tex;
            tex.width = PixelFontAtlas::kWidth;
            tex.height = atlas.height;
            tex.filter = Backend::TexFilter::Nearest;
            tex.external_rgba = &atlas.rgba;
            tex.uploaded = false;
            atlas.tex_handle = m_textures.Allocate(std::move(tex));
        }
    }

    void EmitGameGlyph(NativeDrawList& dl, char32_t cp, float size, float baked_size, bool bold,
                       float scale, Color32 col, float& x, float y)
    {
        PixelFontAtlas& atlas = ActivePixelAtlas();
        const std::uint32_t prev_gen = atlas.generation;
        const int prev_h = atlas.height;
        const auto* pg = atlas.LookupOrPack(cp, m_localization);
        if (pg == nullptr)
        {
            EmitGlyph(dl, cp, baked_size, bold, FontLayout::Game, scale, col, x, y);
            return;
        }
        if (atlas.tex_handle == kInvalidTexture)
        {
            EnsurePixelTexture(atlas);
        }
        if (atlas.generation != prev_gen && atlas.height > prev_h)
        {
            const float factor = static_cast<float>(prev_h) / static_cast<float>(atlas.height);
            m_bg.RescaleManagedTexV(atlas.tex_handle, factor);
            m_fg.RescaleManagedTexV(atlas.tex_handle, factor);
        }
        const float cell_scale = size / static_cast<float>(pg->height);
        if (pg->visible)
        {
            const float gx = x - (static_cast<float>(pg->bearing_x) * cell_scale);
            const float gw = static_cast<float>(pg->width) * cell_scale;
            const float gh = static_cast<float>(pg->height) * cell_scale;
            dl.PushQuad({gx, y}, {gx + gw, y + gh}, {pg->u0, pg->v0}, {pg->u1, pg->v1}, col, col,
                        col, col, {}, atlas.tex_handle, false);
        }
        x += static_cast<float>(pg->advance) * cell_scale;
    }

    void EmitGlyph(NativeDrawList& dl, char32_t cp, float baked_size, bool bold, FontLayout layout,
                   float scale, Color32 col, float& x, float y)
    {
        const std::uint32_t prev_gen = m_atlas.Generation();
        const int prev_h = m_atlas.Height();
        const BakedGlyph* g = m_atlas.GetGlyph(cp, baked_size, bold, layout);
        if (m_atlas.Generation() != prev_gen && m_atlas.Height() > 0)
        {
            const float factor =
                prev_h > 0 ? static_cast<float>(prev_h) / static_cast<float>(m_atlas.Height())
                           : kHalf;
            m_bg.RescaleAtlasV(factor);
            m_fg.RescaleAtlasV(factor);
        }
        if (g == nullptr)
        {
            return;
        }
        if (g->visible)
        {
            dl.PushQuad({x + (g->x0 * scale), y + (g->y0 * scale)},
                        {x + (g->x1 * scale), y + (g->y1 * scale)}, {g->u0, g->v0}, {g->u1, g->v1},
                        col, col, col, col, {}, kInvalidTexture, true);
        }
        x += g->advance_x * scale;
    }

    NativeDrawList& ActiveList() noexcept { return m_layer == Layer::Background ? m_bg : m_fg; }

    void UpdateArrowKey(platform::KeyCode key, bool down) noexcept
    {
        switch (key)
        {
        case platform::KeyCode::Up:
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Up)] = down;
            break;
        case platform::KeyCode::Down:
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Down)] = down;
            break;
        case platform::KeyCode::Left:
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Left)] = down;
            break;
        case platform::KeyCode::Right:
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Right)] = down;
            break;
        default:
            break;
        }
    }

    bool EnsureAtlas() const
    {
        if (m_atlas.Ready())
        {
            return true;
        }
        if (!m_atlas.Init())
        {
            return false;
        }
        m_bg.SetWhiteUv(m_atlas.WhiteUv());
        m_fg.SetWhiteUv(m_atlas.WhiteUv());
        return true;
    }

    void SyncAtlasTexture(platform::CommandBufferHandle cmd)
    {
        if (!m_atlas.Ready())
        {
            return;
        }
        const bool recreated =
            !m_atlas_tex || m_atlas_tex_w != m_atlas.Width() || m_atlas_tex_h != m_atlas.Height();
        if (recreated)
        {
            m_batcher.ReleaseTexture(m_atlas_tex);
            m_atlas_tex = m_batcher.CreateRgba8Texture(m_atlas.Width(), m_atlas.Height());
            m_atlas_tex_w = 0;
            m_atlas_tex_h = 0;
            if (!m_atlas_tex)
            {
                return;
            }
            m_atlas_tex_w = m_atlas.Width();
            m_atlas_tex_h = m_atlas.Height();
            m_batcher.UploadTextureRgba8(cmd, m_atlas_tex, m_atlas_tex_w, m_atlas_tex_h,
                                         m_atlas.Pixels());
            m_atlas.ClearDirty();
            return;
        }
        if (const AtlasDirtyRect dirty = m_atlas.DirtyRect(); !dirty.Empty())
        {
            m_batcher.UploadTextureRgba8(cmd, m_atlas_tex, m_atlas.Width(), m_atlas.Height(),
                                         m_atlas.Pixels(), {dirty.x, dirty.y, dirty.w, dirty.h});
            m_atlas.ClearDirty();
        }
    }

    void SyncManagedTextures(platform::CommandBufferHandle cmd)
    {
        auto upload =
            [&](ManagedNativeTexture& tex, int target_h, bool resize, const AtlasDirtyRect& sub)
        {
            if (resize || !tex.gpu_tex)
            {
                m_batcher.ReleaseTexture(tex.gpu_tex);
                tex.height = target_h;
                tex.gpu_tex = m_batcher.CreateRgba8Texture(tex.width, tex.height);
            }
            if (tex.gpu_tex)
            {
                m_batcher.UploadTextureRgba8(cmd, tex.gpu_tex, tex.width, tex.height,
                                             tex.PixelBytes(), {sub.x, sub.y, sub.w, sub.h});
                tex.uploaded = true;
            }
        };
        for (PixelFontAtlas& atlas : m_pixel_atlases)
        {
            if (atlas.dirty && atlas.tex_handle != kInvalidTexture)
            {
                if (ManagedNativeTexture* tex = m_textures.Find(atlas.tex_handle); tex != nullptr)
                {
                    const bool resize = tex->height != atlas.height;
                    upload(*tex, atlas.height, resize,
                           (resize || atlas.full_dirty) ? AtlasDirtyRect{} : atlas.dirty_rect);
                }
                atlas.dirty = atlas.full_dirty = false;
                atlas.dirty_rect = {};
            }
        }
        for (const TextureHandle handle : m_textures.dirty_handles)
        {
            if (ManagedNativeTexture* tex = m_textures.Find(handle);
                tex != nullptr && !tex->uploaded && tex->external_rgba == nullptr)
            {
                upload(*tex, tex->height, false, {});
            }
        }
        m_textures.dirty_handles.clear();
    }

    const Localization* m_localization = nullptr;
    mutable FontAtlas m_atlas;
    mutable std::array<PixelFontAtlas, 2> m_pixel_atlases{{
        PixelFontAtlas{false},
        PixelFontAtlas{true},
    }};
    bool m_pixel_hq = false;
    std::uint64_t m_font_revision = 0U;
    platform::gfx::UI2dBatcher m_batcher;
    platform::WindowHandle m_window{};
    platform::GpuTextureHandle m_atlas_tex{};
    int m_atlas_tex_w = 0;
    int m_atlas_tex_h = 0;
    bool m_gpu_mode = false;
    bool m_ready = false;
    Layer m_layer = Layer::Foreground;

    Vec2 m_display_size{kDefaultDisplayW, kDefaultDisplayH}, m_cached_fb{0.0F, 0.0F};
    float m_dpi = 1.0F, m_pending_wheel = 0.0F, m_frame_wheel = 0.0F;
    bool m_metrics_dirty = true, m_left_pressed = false, m_right_pressed = false,
         m_pending_left_click = false, m_frame_left_click = false, m_pending_right_click = false,
         m_frame_right_click = false;
    Vec2 m_mouse_pos{-1.0F, -1.0F}, m_left_press_pos{-1.0F, -1.0F},
        m_pending_left_press_pos{-1.0F, -1.0F}, m_frame_left_press_pos{-1.0F, -1.0F};
    std::optional<std::uint64_t> m_touch_finger_id;
    Vec2 m_touch_start{-1.0F, -1.0F};
    Vec2 m_touch_last{-1.0F, -1.0F};
    bool m_touch_dragging = false;
    bool m_text_input_active = false;
    TextInputEvent m_text_input;
    decltype(InputState::arrow_down) m_arrow_down{};

    NativeTextureTable m_textures;
    std::vector<std::pair<TextureHandle, int>> m_capture_seen;

    mutable NativeDrawList m_bg;
    mutable NativeDrawList m_fg;
    std::vector<Vec2> m_tmp_path;
    std::vector<std::uint32_t> m_tmp_ring;
    std::vector<std::uint32_t> m_tmp_tris;
    std::vector<platform::gfx::UI2dVertex> m_gpu_verts;
    std::vector<std::uint32_t> m_gpu_indices;
    std::vector<platform::gfx::UI2dDrawCmd> m_gpu_cmds;
};

Backend::Backend(const Localization* localization) : m_impl(std::make_unique<Impl>(localization)) {}

Backend::~Backend() = default;

bool Backend::InitGPU(platform::WindowHandle window, platform::GpuDeviceHandle device,
                      platform::TextureFormat color_format)
{
    return m_impl->InitGPU(window, device, color_format);
}

bool Backend::EnsureSwapchainFormat(platform::TextureFormat color_format)
{
    return m_impl->EnsureSwapchainFormat(color_format);
}

bool Backend::InitHeadless()
{
    return m_impl->InitHeadless();
}

void Backend::Shutdown()
{
    m_impl->Shutdown();
}

void Backend::ProcessEvent(const platform::HostEvent& event)
{
    m_impl->ProcessEvent(event);
}

void Backend::BeginFrame(Vec2 display_size)
{
    m_impl->BeginFrame(display_size);
}

void Backend::EndFrame()
{
    m_impl->EndFrame();
}

void Backend::PrepareGPU(platform::CommandBufferHandle cmd)
{
    m_impl->PrepareGPU(cmd);
}

bool Backend::HasGPUDrawCommands() const noexcept
{
    return m_impl->HasGPUDrawCommands();
}

void Backend::RenderGPU(platform::CommandBufferHandle cmd, platform::RenderPassHandle pass)
{
    m_impl->RenderGPU(cmd, pass);
}

void Backend::SetLayer(Layer layer)
{
    m_impl->SetLayer(layer);
}

InputState Backend::Input() const
{
    return m_impl->Input();
}

void Backend::SetTextInputActive(bool active)
{
    m_impl->SetTextInputActive(active);
}

void Backend::ClearTransientInput()
{
    m_impl->ClearTransientInput();
}

TextInputEvent Backend::ConsumeTextInput()
{
    return m_impl->ConsumeTextInput();
}

void Backend::SetPixelFontHQ(bool enabled)
{
    m_impl->SetPixelFontHQ(enabled);
}

bool Backend::PixelFontHQ() const noexcept
{
    return m_impl->PixelFontHQ();
}

std::uint32_t Backend::PixelAtlasGeneration() const noexcept
{
    return m_impl->PixelAtlasGeneration();
}

Vec2 Backend::MeasureText(std::string_view text, float size, bool bold) const
{
    return m_impl->MeasureText(text, size, bold, FontLayout::Default);
}

Vec2 Backend::MeasureGameTextFallback(std::string_view text, float size, bool bold) const
{
    return m_impl->MeasureText(text, size, bold, FontLayout::Game);
}

std::string Backend::FitText(std::string_view text, float size, float max_w, bool bold) const
{
    return m_impl->FitText(text, size, max_w, bold, FontLayout::Default);
}

DrawFrameData Backend::CaptureDrawData()
{
    return m_impl->CaptureDrawData();
}

TextureHandle Backend::CreateTextureRgba8(int width, int height, std::span<const std::uint8_t> rgba,
                                          TexFilter filter, TexWrap wrap)
{
    return m_impl->CreateTextureRgba8(width, height, rgba, filter, wrap);
}

void Backend::DestroyTexture(TextureHandle handle)
{
    m_impl->DestroyTexture(handle);
}

void Backend::AddRectFilled(const Rect& r, Color32 col, float rounding)
{
    m_impl->AddRectFilled(r, col, rounding);
}

void Backend::AddRect(const Rect& r, Color32 col, float thickness, float rounding)
{
    m_impl->AddRect(r, col, thickness, rounding);
}

void Backend::AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl)
{
    m_impl->AddRectFilledMultiColor(r, tl, tr, br, bl);
}

void Backend::AddLine(Vec2 a, Vec2 b, Color32 col, float thickness)
{
    m_impl->AddLine(a, b, col, thickness);
}

void Backend::AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col)
{
    m_impl->AddTriangleFilled(a, b, c, col);
}

void Backend::AddCircleFilled(Vec2 center, float radius, Color32 col)
{
    m_impl->AddCircleFilled(center, radius, col);
}

void Backend::AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col)
{
    m_impl->AddConcavePolyFilled(pts, col);
}

void Backend::AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
{
    m_impl->AddPolyline(pts, col, thickness, closed);
}

void Backend::AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold)
{
    m_impl->AddText(pos, size, col, text, bold, FontLayout::Default);
}

void Backend::AddGameTextFallback(Vec2 pos, float size, Color32 col, std::string_view text,
                                  bool bold)
{
    m_impl->AddText(pos, size, col, text, bold, FontLayout::Game);
}

void Backend::AddImage(platform::GpuTextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1,
                       Color32 tint)
{
    m_impl->AddImage(texture, dst, uv0, uv1, tint);
}

void Backend::AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1,
                             Color32 tint)
{
    m_impl->AddTextureQuad(handle, dst, uv0, uv1, tint);
}

void Backend::PushClipRect(const Rect& r, bool intersect)
{
    m_impl->PushClipRect(r, intersect);
}

void Backend::PopClipRect()
{
    m_impl->PopClipRect();
}

} // namespace ui
