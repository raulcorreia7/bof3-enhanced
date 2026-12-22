#include "console/gpu/video.h"

#include "base/math.h"
#include "gpu_sdl3_internal.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace frontend::gpu_detail
{
namespace
{

bool SameSurfaceUvAndTwin(std::span<const GpuVertex> a, std::span<const GpuVertex> b) noexcept
{
    // A projected seam may collapse or reopen between frames. Its high UV bytes
    // are a sampling correction, not part of the original texture coordinates.
    const bool seam = ((a.front().tpage | b.front().tpage) & kTpageTileSeamBit) != 0U;
    const int uv_mask = seam ? static_cast<int>(kByteMask) : -1;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if ((a[i].u & uv_mask) != (b[i].u & uv_mask) || (a[i].v & uv_mask) != (b[i].v & uv_mask) ||
            a[i].twin != b[i].twin)
        {
            return false;
        }
    }
    return true;
}

bool AxisAligned(std::span<const GpuVertex> q)
{
    return q.size() == kQuadVertices && q[0].x == q[2].x && q[0].y == q[1].y &&
           q[1].x == q.back().x && q[2].y == q.back().y;
}

bool SameSurface(std::span<const GpuVertex> a, std::span<const GpuVertex> b)
{
    if (a.size() != b.size() || a.front().a != b.front().a)
    {
        return false;
    }
    const bool flat_2d = AxisAligned(a) || AxisAligned(b);
    // Flat 2D tiles keep tight thresholds for 16 px disambiguation; non-axis-aligned 3D
    // perspective polygons allow AREA_CAMERA_STEP (22 px) at outer widescreen orbit radius.
    const int max_travel = flat_2d ? 15 : 22;
    const int max_warp = flat_2d ? 3 : 6;
    const int dx = a.front().x - b.front().x;
    const int dy = a.front().y - b.front().y;
    if (std::abs(dx) > max_travel || std::abs(dy) > max_travel)
    {
        return false;
    }
    if (!SameSurfaceUvAndTwin(a, b))
    {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::abs(a[i].x - b[i].x - dx) > max_warp || std::abs(a[i].y - b[i].y - dy) > max_warp)
        {
            return false;
        }
    }
    return true;
}

bool FractionalModeActive() noexcept
{
    return ActiveGpu().motion_state.motion_interpolation_mode >=
           static_cast<int>(MotionInterpolationMode::Smooth);
}

constexpr float kMidpointAlpha = 0.5F;

FieldMotion::MotionDelta MakeMatchedDelta(const GpuVertex& origin, const GpuVertex& current,
                                          bool has_sub, bool has_persp) noexcept
{
    return FieldMotion::MotionDelta{
        .from_x = has_sub ? origin.projected.x : static_cast<float>(origin.x),
        .from_y = has_sub ? origin.projected.y : static_cast<float>(origin.y),
        .from_depth = has_persp ? origin.projected.depth : 0.0F,
        .to_x = has_sub ? current.projected.x : static_cast<float>(current.x),
        .to_y = has_sub ? current.projected.y : static_cast<float>(current.y),
        .to_depth = has_persp ? current.projected.depth : 0.0F,
        .matched = true,
    };
}

FieldMotion::MotionDelta MakeStaticDelta(const GpuVertex& source) noexcept
{
    const bool has_sub = source.projected.depth != 0.0F;
    const bool has_persp = source.projected.depth > 0.0F;
    const float px = has_sub ? source.projected.x : static_cast<float>(source.x);
    const float py = has_sub ? source.projected.y : static_cast<float>(source.y);
    const float depth = has_persp ? source.projected.depth : 0.0F;
    return FieldMotion::MotionDelta{
        .from_x = px,
        .from_y = py,
        .from_depth = depth,
        .to_x = px,
        .to_y = py,
        .to_depth = depth,
        .matched = false,
    };
}

std::int16_t MidpointCoord(std::int16_t from, std::int16_t to, bool snap) noexcept
{
    return static_cast<std::int16_t>(snap ? 2 * std::midpoint(from, to) : from + to);
}

bool WriteMidpointVertex(FieldMotion& motion, std::size_t index, const GpuVertex& origin,
                         const GpuVertex& current, bool snap, bool record_frac) noexcept
{
    auto& vertex = motion.vertices[index];
    vertex.x = MidpointCoord(origin.x, current.x, snap);
    vertex.y = MidpointCoord(origin.y, current.y, snap);
    const auto& a = origin.projected;
    const auto& b = current.projected;
    const bool has_persp = a.depth > 0.0F && b.depth > 0.0F;
    const bool has_sub = a.depth != 0.0F && b.depth != 0.0F;
    vertex.projected = has_sub ? ProjectedPoint{a.x + b.x, a.y + b.y,
                                                has_persp ? std::midpoint(a.depth, b.depth) : -1.0F}
                               : ProjectedPoint{};
    if (record_frac && index < motion.batch_deltas.size())
    {
        motion.batch_deltas[index] = MakeMatchedDelta(origin, current, has_sub, has_persp);
    }
    const bool proj_moved = has_sub && (a.x != b.x || a.y != b.y);
    const bool mid_moved = vertex.x != 2 * origin.x || vertex.y != 2 * origin.y;
    return proj_moved || mid_moved || origin.x != current.x || origin.y != current.y;
}

void SetFieldMidpoint(FieldMotion& motion, std::span<const GpuVertex> origin,
                      std::span<const GpuVertex> current)
{
    // Use one rounding rule for every shared edge. At 1x stay on the pixel grid
    // to avoid filtering sprites. Scaled targets can represent half pixels.
    const bool snap = motion.scale == 1U;
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    const std::size_t base = ActiveGpu().batch.vertex_count;
    bool moved = false;
    for (std::size_t i = 0; i < origin.size(); ++i)
    {
        moved |= WriteMidpointVertex(motion, base + i, origin[i], current[i], snap, record_frac);
    }
    if (moved)
    {
        ++motion.moved;
    }
}

int SurfaceTravel(std::span<const GpuVertex> a, std::span<const GpuVertex> b)
{
    int distance = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        distance = std::max({distance, std::abs(a[i].x - b[i].x), std::abs(a[i].y - b[i].y)});
    }
    return distance;
}

FieldMotion::Surface* FindPreviousSurface(FieldMotion::Page& previous, std::size_t bucket,
                                          std::uint32_t key, std::span<const GpuVertex> points)
{
    FieldMotion::Surface* match = nullptr;
    constexpr int kNoMatch = std::numeric_limits<int>::max();
    int nearest = kNoMatch;
    int next = kNoMatch;
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        if (surface.matched || surface.name != 0U || surface.key != key ||
            !SameSurface(surface.Points(), points))
        {
            continue;
        }
        const int distance = SurfaceTravel(surface.Points(), points);
        if (distance < nearest)
        {
            next = nearest;
            nearest = distance;
            match = &surface;
        }
        else
        {
            next = std::min(next, distance);
        }
    }
    // Holding one repeated terrain tile still opens cracks as its neighbors scroll.
    // Resolve duplicates only when the nearest match is clearly closer than the runner-up.
    constexpr int kDisambigNum = 3;
    constexpr int kDisambigDen = 2;
    if (next != kNoMatch && (AxisAligned(points) || kDisambigNum * nearest >= kDisambigDen * next))
    {
        return nullptr;
    }
    return match;
}

bool IsNamedSurfaceCandidate(const FieldMotion::Surface& surface,
                             const FieldMotion::Surface& current,
                             std::span<const GpuVertex> cur_pts, int& out_distance)
{
    constexpr int kMaxNamedTravel = 28;
    if (surface.matched || surface.name != current.name || surface.count != current.count ||
        surface.key != current.key)
    {
        return false;
    }
    const auto prev_pts = surface.Points();
    if (!SameSurfaceUvAndTwin(prev_pts, cur_pts))
    {
        return false;
    }
    out_distance = SurfaceTravel(prev_pts, cur_pts);
    return out_distance <= kMaxNamedTravel;
}

FieldMotion::Surface* FindNamedSurface(FieldMotion::Page& previous, std::size_t bucket,
                                       const FieldMotion::Surface& current)
{
    constexpr int kNoMatch = std::numeric_limits<int>::max();
    constexpr int kDisambigNum = 3;
    constexpr int kDisambigDen = 2;
    FieldMotion::Surface* nearest_match = nullptr;
    int nearest = kNoMatch;
    int next = kNoMatch;
    const auto cur_pts = current.Points();
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        int distance = 0;
        if (!IsNamedSurfaceCandidate(surface, current, cur_pts, distance))
        {
            continue;
        }
        if (surface.part == current.part)
        {
            return &surface;
        }
        if (distance < nearest)
        {
            next = nearest;
            nearest = distance;
            nearest_match = &surface;
        }
        else
        {
            next = std::min(next, distance);
        }
    }
    return (next != kNoMatch && kDisambigNum * nearest >= kDisambigDen * next) ? nullptr
                                                                               : nearest_match;
}

void ShiftAnchoredMotionVertex(FieldMotion& motion, std::size_t idx, float raw_dx, float raw_dy,
                               int dx, int dy, bool snap, bool record_frac)
{
    auto& vertex = motion.vertices[idx];
    if (snap)
    {
        vertex.x = static_cast<std::int16_t>(vertex.x - dx);
        vertex.y = static_cast<std::int16_t>(vertex.y - dy);
    }
    else if (vertex.projected.depth != 0.0F)
    {
        vertex.projected.x -= raw_dx;
        vertex.projected.y -= raw_dy;
    }
    else
    {
        vertex.projected = {static_cast<float>(vertex.x) - raw_dx,
                            static_cast<float>(vertex.y) - raw_dy, -1.0F};
    }
    if (record_frac && idx < motion.batch_deltas.size())
    {
        auto& delta = motion.batch_deltas[idx];
        delta.from_x = delta.to_x - raw_dx;
        delta.from_y = delta.to_y - raw_dy;
        delta.from_depth = 0.0F;
        delta.to_depth = 0.0F;
        delta.matched = true;
    }
}

void TrackAnchoredVertices(FieldMotion& motion, std::size_t count)
{
    constexpr float kAnchorMoveEps = 0.001F;
    const auto& owner = motion.owner;
    const float cur_x = static_cast<float>(owner.anchor_x) + owner.sub_x;
    const float cur_y = static_cast<float>(owner.anchor_y) + owner.sub_y;
    const auto named = [&owner](const FieldMotion::Anchor& anchor)
    { return anchor.name == owner.name; };
    if (std::ranges::none_of(motion.current.anchors, named))
    {
        motion.current.anchors.push_back({owner.name, cur_x, cur_y});
    }
    ++motion.tracked;
    const auto origin = std::ranges::find_if(motion.previous.anchors, named);
    if (!motion.rendering || origin == motion.previous.anchors.end())
    {
        return;
    }
    ++motion.matched;
    const float raw_dx = cur_x - origin->x;
    const float raw_dy = cur_y - origin->y;
    if (std::fabs(raw_dx) <= kAnchorMoveEps && std::fabs(raw_dy) <= kAnchorMoveEps)
    {
        return;
    }
    ++motion.moved;
    const std::size_t base = ActiveGpu().batch.vertex_count;
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    const bool snap = motion.scale == 1U;
    const int dx = static_cast<int>(std::lround(raw_dx)) / 2 * 2;
    const int dy = static_cast<int>(std::lround(raw_dy)) / 2 * 2;
    for (std::size_t i = 0; i < count; ++i)
    {
        ShiftAnchoredMotionVertex(motion, base + i, raw_dx, raw_dy, dx, dy, snap, record_frac);
    }
}

const GpuVertex* PreviousCorner(const FieldMotion::Page& page, std::uint64_t key)
{
    if (page.corner_heads.empty())
    {
        return nullptr;
    }
    auto index = page.corner_heads[static_cast<std::size_t>(key % page.corner_heads.size())];
    while (index != 0U)
    {
        const auto& corner = page.corners[index - 1U];
        if (corner.key == key)
        {
            return &page.surfaces[corner.surface].vertices[corner.index];
        }
        index = corner.next;
    }
    return nullptr;
}

bool TrackCorners(FieldMotion& motion, std::span<const GpuVertex> points)
{
    std::array<GpuVertex, kQuadVertices> origin{};
    auto& page = motion.current;
    bool all_matched = true;
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const auto key = motion.sources[i];
        auto& head = page.corner_heads[static_cast<std::size_t>(key % page.corner_heads.size())];
        page.corners.push_back({key, head, page.surfaces.size() - 1U, i});
        head = page.corners.size();
        const auto* previous = PreviousCorner(motion.previous, key);
        if (previous)
        {
            origin[i] = *previous;
        }
        else
        {
            origin[i] = points[i];
            all_matched = false;
        }
    }
    if (motion.rendering)
    {
        SetFieldMidpoint(motion, std::span{origin}.first(points.size()), points);
    }
    return all_matched;
}

void TrackFieldSurface(FieldMotion& motion, std::span<const GpuVertex> points)
{
    const auto& first = points.front();
    constexpr auto kProjectionFlags =
        kTpageTileSeamBit | kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit;
    const auto page = static_cast<std::uint32_t>(first.tpage & ~kProjectionFlags);
    constexpr auto kFlatSurface = static_cast<std::uint32_t>(kTpageNoTextureBit) << kHalfWordShift;
    const auto key = (first.tpage & kTpageNoTextureBit) != 0U
                         ? kFlatSurface | (static_cast<std::uint32_t>(first.r) << kHalfWordShift) |
                               (static_cast<std::uint32_t>(first.g) << kByteShift) | first.b
                         : (page << kHalfWordShift) | first.clut;
    // Only the low UV bytes are common to both normal and seam-corrected tiles.
    // The full surface comparison below still rejects collisions.
    const std::uint32_t uv = (static_cast<std::uint32_t>(first.u) & kByteMask) |
                             ((static_cast<std::uint32_t>(first.v) & kByteMask) << kByteShift);
    const std::uint64_t name = motion.owner.name;
    const std::uint32_t part = motion.owner_part++;
    const auto bucket =
        static_cast<std::size_t>((name != 0U ? name : (key ^ uv)) % motion.current.heads.size());
    auto& head = motion.current.heads[bucket];
    auto& surface = motion.current.surfaces.emplace_back(
        FieldMotion::Surface{{}, key, head, points.size(), name, part});
    std::ranges::copy(points, surface.vertices.begin());
    head = motion.current.surfaces.size();
    ++motion.current.remaining;
    ++motion.tracked;
    const bool shared = motion.sources.front() != 0;
    const bool all_matched = shared ? TrackCorners(motion, points) : false;
    if (!motion.rendering)
    {
        return;
    }
    auto* match = name != 0U ? FindNamedSurface(motion.previous, bucket, surface)
                             : FindPreviousSurface(motion.previous, bucket, key, points);
    if (match == nullptr)
    {
        if (shared && all_matched)
        {
            ++motion.matched;
        }
        return;
    }
    ++motion.matched;
    if (!shared)
    {
        SetFieldMidpoint(motion, match->Points(), points);
    }
    match->matched = true;
    --motion.previous.remaining;
}

void AppendHalfPixelVertices(FieldMotion& motion, std::span<const GpuVertex> verts)
{
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    // Signed 11-bit positions fit in half-pixel units. Unmatched geometry stays at
    // its endpoint. For matched quads the sum gives the exact midpoint in these units.
    for (const auto& source : verts)
    {
        auto& vertex = motion.vertices.emplace_back(source);
        vertex.projected.x *= 2;
        vertex.projected.y *= 2;
        vertex.x = static_cast<std::int16_t>(vertex.x * 2);
        vertex.y = static_cast<std::int16_t>(vertex.y * 2);
        if (record_frac)
        {
            motion.batch_deltas.push_back(MakeStaticDelta(source));
        }
    }
}

bool StageMotionSlice(const GpuVertex* verts, std::size_t vert_count, const std::uint16_t* indices,
                      std::size_t idx_count, Uint32& out_vtx_xfer, Uint32& out_idx_xfer,
                      Uint32& out_vbuf_off, Uint32& out_ibuf_off, Uint32& out_vtx_bytes,
                      Uint32& out_idx_bytes, bool& out_vbuf_cycle, bool& out_ibuf_cycle)
{
    constexpr Uint32 kAlign = 16U;
    GpuContext& gpu = ActiveGpu();
    out_vtx_bytes = static_cast<Uint32>(vert_count * sizeof(GpuVertex));
    out_idx_bytes = static_cast<Uint32>(idx_count * sizeof(std::uint16_t));
    const Uint32 vtx_aligned = (out_vtx_bytes + kAlign - 1U) & ~(kAlign - 1U);
    const Uint32 total_bytes = out_idx_bytes > 0U ? (vtx_aligned + out_idx_bytes) : out_vtx_bytes;
    bool xfer_cycle = true;
    AllocGpuRingSlot(total_bytes, kVtxTransferRingBytes, gpu.res.vtx_transfer_used,
                     gpu.res.vtx_transfer_cycle, out_vtx_xfer, xfer_cycle);
    out_idx_xfer = out_vtx_xfer + vtx_aligned;
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out_vtx_xfer, verts, out_vtx_bytes);
    if (out_idx_bytes > 0U && indices != nullptr)
    {
        std::memcpy(mapped + out_idx_xfer, indices, out_idx_bytes);
    }
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());
    AllocGpuRingSlot(out_vtx_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle,
                     out_vbuf_off, out_vbuf_cycle);
    if (out_idx_bytes > 0U)
    {
        AllocGpuRingSlot(out_idx_bytes, kIbufRingBytes, gpu.res.ibuf_used, gpu.res.ibuf_cycle,
                         out_ibuf_off, out_ibuf_cycle);
    }
    return true;
}

bool StageMotionVertexSlice(Uint32& out_xfer_off, Uint32& out_vbuf_off, Uint32& out_bytes,
                            bool& out_vbuf_cycle)
{
    GpuContext& gpu = ActiveGpu();
    out_bytes = static_cast<Uint32>(gpu.motion_state.motion.vertices.size() * sizeof(GpuVertex));
    bool xfer_cycle = true;
    AllocGpuRingSlot(out_bytes, kVtxTransferRingBytes, gpu.res.vtx_transfer_used,
                     gpu.res.vtx_transfer_cycle, out_xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out_xfer_off, gpu.motion_state.motion.vertices.data(), out_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());
    AllocGpuRingSlot(out_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle, out_vbuf_off,
                     out_vbuf_cycle);
    return true;
}

// The canonical passes have already consumed the original geometry. Sub-allocate just the vertex
// slice for this extra pass and reuse the indices, texture samples and ordering of the batch.
void UploadFieldMidpointPass(SDL_GPUCommandBuffer* cmd, Uint32 xfer_off, Uint32 vbuf_off,
                             Uint32 bytes, bool vbuf_cycle, bool needs_dst, int extra,
                             const SDL_Rect& clip, int units_per_pixel)
{
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion_state.motion;
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    SDL_Rect dst_rect{};
    if (needs_dst)
    {
        dst_rect = ScaleRect(VerticesBoundsInClip(motion.vertices.data(), motion.vertices.size(),
                                                  extra, clip, units_per_pixel),
                             motion.scale);
        PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                          motion.msaa_dst.Get(), motion.width * motion.scale,
                          static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                          motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{gpu.res.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{gpu.res.vbuf.Get(), vbuf_off, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, vbuf_cycle);
    if (dst_src != nullptr)
    {
        CopyTextureRegion(copy, dst_src, dst_copy, dst_rect);
    }
    SDL_EndGPUCopyPass(copy);
}

struct StagedMotionSlice
{
    Uint32 vtx_xfer = 0U;
    Uint32 idx_xfer = 0U;
    Uint32 vbuf_off = 0U;
    Uint32 ibuf_off = 0U;
    Uint32 vtx_bytes = 0U;
    Uint32 idx_bytes = 0U;
    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
};

struct ScopedBatchState
{
    explicit ScopedBatchState(GpuContext& ctx) noexcept
        : gpu(ctx), scissor(ctx.batch.scissor), runs(std::move(ctx.batch.batch_runs)),
          tex_runs(std::move(ctx.batch.batch_tex_runs)), idx_count(ctx.batch.index_count),
          vtx_count(ctx.batch.vertex_count), clip(ctx.batch.clip_to_viewport),
          off_x(ctx.draw_offset_x), off_y(ctx.draw_offset_y), set_mask(ctx.set_mask),
          check_mask(ctx.check_mask), layer(ctx.present.scene_layer),
          ibuf_off(ctx.res.batch_ibuf_offset)
    {
    }

    ScopedBatchState(const ScopedBatchState&) = delete;
    ScopedBatchState& operator=(const ScopedBatchState&) = delete;

    ~ScopedBatchState() noexcept
    {
        gpu.batch.scissor = scissor;
        gpu.batch.batch_runs = std::move(runs);
        gpu.batch.batch_tex_runs = std::move(tex_runs);
        gpu.batch.index_count = idx_count;
        gpu.batch.vertex_count = vtx_count;
        gpu.batch.clip_to_viewport = clip;
        gpu.draw_offset_x = off_x;
        gpu.draw_offset_y = off_y;
        gpu.set_mask = set_mask;
        gpu.check_mask = check_mask;
        gpu.present.scene_layer = layer;
        gpu.res.batch_ibuf_offset = ibuf_off;
    }

    GpuContext& gpu;
    SDL_Rect scissor;
    std::vector<BatchDrawRun> runs;
    std::vector<BatchTexRun> tex_runs;
    std::size_t idx_count;
    std::size_t vtx_count;
    bool clip;
    int off_x;
    int off_y;
    bool set_mask;
    bool check_mask;
    psx::SceneLayer layer;
    std::uint32_t ibuf_off;
};

void RecordFractionalBatch(const GpuContext& gpu, FieldMotion& motion, bool needs_dst,
                           bool draw_upscaled)
{
    if (!motion.fractional.valid || !FractionalModeActive() ||
        motion.batch_deltas.size() != gpu.batch.vertex_count)
    {
        return;
    }
    constexpr std::size_t kMaxFractionalVertices = 262144U;
    auto& frac = motion.fractional;
    if (frac.vertices.size() + gpu.batch.vertex_count > kMaxFractionalVertices)
    {
        frac.valid = false;
        return;
    }
    FieldMotion::MotionBatch batch{
        .first_vertex = frac.vertices.size(),
        .vertex_count = gpu.batch.vertex_count,
        .first_index = frac.indices.size(),
        .index_count = gpu.batch.index_count,
        .runs = gpu.batch.batch_runs,
        .tex_runs = draw_upscaled ? gpu.batch.batch_tex_runs : std::vector<BatchTexRun>{},
        .scissor = gpu.batch.scissor,
        .draw_offset_x = gpu.draw_offset_x,
        .draw_offset_y = gpu.draw_offset_y,
        .scene_layer = gpu.present.scene_layer,
        .needs_dst = needs_dst,
        .use_upscaled = draw_upscaled,
        .clip_to_viewport = gpu.batch.clip_to_viewport,
        .set_mask = gpu.set_mask,
        .check_mask = gpu.check_mask,
    };
    const auto vcount = static_cast<std::ptrdiff_t>(gpu.batch.vertex_count);
    const auto icount = static_cast<std::ptrdiff_t>(gpu.batch.index_count);
    frac.vertices.insert(frac.vertices.end(), gpu.batch.vertices.begin(),
                         gpu.batch.vertices.begin() + vcount);
    frac.deltas.insert(frac.deltas.end(), motion.batch_deltas.begin(), motion.batch_deltas.end());
    frac.indices.insert(frac.indices.end(), gpu.batch.indices.begin(),
                        gpu.batch.indices.begin() + icount);
    frac.has_light_mask =
        frac.has_light_mask || gpu.present.scene_layer != psx::SceneLayer::Inactive;
    frac.batches.push_back(std::move(batch));
}

bool MotionTargetReady(const GpuContext& gpu) noexcept
{
    constexpr std::size_t kMatchesPerMiss = 3U;
    const unsigned scale =
        WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale();
    const auto& motion = gpu.motion_state.motion;
    const bool match_ok = motion.matched >= (motion.tracked - motion.matched) * kMatchesPerMiss &&
                          motion.matched >= motion.previous.remaining * kMatchesPerMiss;
    const bool size_ok = motion.scale == scale && std::cmp_equal(motion.width, WideLogicalWidth());
    const bool display_ok = !gpu.present.debug_show_vram && !gpu.display_rgb24 && gpu.disp_on &&
                            IsWidescreenScene() && motion.target;
    return motion.rendering && motion.moved != 0U && match_ok && size_ok && display_ok;
}

bool ResolveFractionalAlpha(const GpuContext& gpu, int mode, std::uint64_t dt,
                            float& out_alpha) noexcept
{
    const auto& motion = gpu.motion_state.motion;
    if (mode == static_cast<int>(MotionInterpolationMode::Standard) || !motion.fractional_present)
    {
        out_alpha = kMidpointAlpha;
        return dt == 2U;
    }
    if (dt != 1U && dt != 2U)
    {
        return false;
    }
    const float va = core::Clamp(motion.pending_alpha, 0.0F, 1.0F);
    const float raw = dt == 1U ? (kMidpointAlpha * va) : (kMidpointAlpha + (kMidpointAlpha * va));
    constexpr float kSkipMinAlpha = 0.005F;
    constexpr float kMaxAlpha = 0.99F;
    if (raw < kSkipMinAlpha)
    {
        return false;
    }
    const float clamped = std::min(raw, kMaxAlpha);
    const bool has_frac = motion.fractional.valid &&
                          motion.fractional.tex_cache_gen == gpu.tex_cache.tex_scale_generation;
    constexpr float kMidEps = 0.05F;
    if (!has_frac && std::fabs(clamped - kMidpointAlpha) > kMidEps)
    {
        return false;
    }
    out_alpha = has_frac ? clamped : kMidpointAlpha;
    return true;
}

struct CameraMotionField
{
    static constexpr float kCenterX = 160.0F;
    static constexpr float kCenterY = 120.0F;

    float tx = 0.0F;
    float ty = 0.0F;
    float a = 0.0F;
    float b = 0.0F;

    [[nodiscard]] float Dx(float x, float y) const noexcept
    {
        return tx + (a * (x - kCenterX)) - (b * (y - kCenterY));
    }

    [[nodiscard]] float Dy(float x, float y) const noexcept
    {
        return ty + (b * (x - kCenterX)) + (a * (y - kCenterY));
    }

    [[nodiscard]] bool NonZero() const noexcept
    {
        return tx != 0.0F || ty != 0.0F || a != 0.0F || b != 0.0F;
    }
};

struct CameraFitAccum
{
    std::size_t n = 0U;
    double sum_rx = 0.0;
    double sum_ry = 0.0;
    double sum_dx = 0.0;
    double sum_dy = 0.0;
    double sum_rr = 0.0;
    double sum_xdx = 0.0;
    double sum_ydy = 0.0;
    double sum_xdy = 0.0;
    double sum_ydx = 0.0;

    void Add(double rx, double ry, double dx, double dy) noexcept
    {
        ++n;
        sum_rx += rx;
        sum_ry += ry;
        sum_dx += dx;
        sum_dy += dy;
        sum_rr += (rx * rx) + (ry * ry);
        sum_xdx += rx * dx;
        sum_ydy += ry * dy;
        sum_xdy += rx * dy;
        sum_ydx += ry * dx;
    }

    [[nodiscard]] bool Solve(CameraMotionField& out) const noexcept
    {
        if (n == 0U)
        {
            return false;
        }
        const auto count = static_cast<double>(n);
        const double mean_rx = sum_rx / count;
        const double mean_ry = sum_ry / count;
        const double mean_dx = sum_dx / count;
        const double mean_dy = sum_dy / count;
        const double srr = sum_rr - (((sum_rx * sum_rx) + (sum_ry * sum_ry)) / count);
        constexpr std::size_t kMinSimilarityCount = 8U;
        constexpr double kMinRadialVar = 100.0;
        double a = 0.0;
        double b = 0.0;
        if (n >= kMinSimilarityCount && srr >= kMinRadialVar)
        {
            const double dot =
                (sum_xdx + sum_ydy) - (((sum_rx * sum_dx) + (sum_ry * sum_dy)) / count);
            const double cross =
                (sum_xdy - sum_ydx) - (((sum_rx * sum_dy) - (sum_ry * sum_dx)) / count);
            a = dot / srr;
            b = cross / srr;
        }
        const double tx = mean_dx - (a * mean_rx) + (b * mean_ry);
        const double ty = mean_dy - (b * mean_rx) - (a * mean_ry);
        constexpr double kMaxScaleRot = 0.15;
        constexpr double kMaxTranslation = 32.0;
        if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(tx) || !std::isfinite(ty) ||
            std::fabs(a) > kMaxScaleRot || std::fabs(b) > kMaxScaleRot ||
            std::fabs(tx) > kMaxTranslation || std::fabs(ty) > kMaxTranslation)
        {
            return false;
        }
        out = CameraMotionField{.tx = static_cast<float>(tx),
                                .ty = static_cast<float>(ty),
                                .a = static_cast<float>(a),
                                .b = static_cast<float>(b)};
        return true;
    }
};

CameraFitAccum AccumulateCameraFitPass(const FieldMotion::FractionalFrame& frac,
                                       const CameraMotionField* filter,
                                       float max_residual_sq) noexcept
{
    CameraFitAccum accum{};
    for (const auto& d : frac.deltas)
    {
        if (!d.matched || d.from_depth <= 0.0F || d.to_depth <= 0.0F)
        {
            continue;
        }
        const float dx = d.to_x - d.from_x;
        const float dy = d.to_y - d.from_y;
        if (filter != nullptr)
        {
            const float err_x = dx - filter->Dx(d.to_x, d.to_y);
            const float err_y = dy - filter->Dy(d.to_x, d.to_y);
            if ((err_x * err_x) + (err_y * err_y) > max_residual_sq)
            {
                continue;
            }
        }
        accum.Add(static_cast<double>(d.to_x) - CameraMotionField::kCenterX,
                  static_cast<double>(d.to_y) - CameraMotionField::kCenterY,
                  static_cast<double>(dx), static_cast<double>(dy));
    }
    return accum;
}

bool FitCameraMotionField(const FieldMotion::FractionalFrame& frac, CameraMotionField& out) noexcept
{
    constexpr float kMaxResidualSq = 36.0F;
    CameraMotionField initial{};
    if (!AccumulateCameraFitPass(frac, nullptr, kMaxResidualSq).Solve(initial))
    {
        return false;
    }
    if (!AccumulateCameraFitPass(frac, &initial, kMaxResidualSq).Solve(out))
    {
        out = initial;
    }
    return true;
}

void InterpolateSingleVertex(GpuVertex& v, const FieldMotion::MotionDelta& d, float alpha,
                             bool snap, bool has_cam, const CameraMotionField& cam_field) noexcept
{
    float from_x = d.from_x;
    float from_y = d.from_y;
    float from_depth = d.from_depth;
    if (!d.matched)
    {
        // In Fluid mode, newly entering PGXP world edge vertices backfill from the fitted
        // 2D similarity camera velocity field so outer tiles glide smoothly during rotation.
        if (!has_cam || d.from_depth <= 0.0F)
        {
            return;
        }
        from_x = d.to_x - cam_field.Dx(d.to_x, d.to_y);
        from_y = d.to_y - cam_field.Dy(d.to_x, d.to_y);
        from_depth = d.to_depth;
    }
    const float ix = from_x + ((d.to_x - from_x) * alpha);
    const float iy = from_y + ((d.to_y - from_y) * alpha);
    if (snap)
    {
        v.x = static_cast<std::int16_t>(std::lround(ix));
        v.y = static_cast<std::int16_t>(std::lround(iy));
        v.projected = {};
        return;
    }
    const float depth = (from_depth > 0.0F && d.to_depth > 0.0F)
                            ? (from_depth + ((d.to_depth - from_depth) * alpha))
                            : -1.0F;
    v.projected = ProjectedPoint{ix, iy, depth};
}

void InterpolateFractionalVertices(FieldMotion::FractionalFrame& frac, float alpha, bool snap,
                                   bool backfill_world_edges)
{
    CameraMotionField cam_field{};
    const bool has_cam =
        backfill_world_edges && FitCameraMotionField(frac, cam_field) && cam_field.NonZero();
    frac.scratch_vertices = frac.vertices;
    for (std::size_t i = 0; i < frac.scratch_vertices.size(); ++i)
    {
        InterpolateSingleVertex(frac.scratch_vertices[i], frac.deltas[i], alpha, snap, has_cam,
                                cam_field);
    }
}

void ClearFractionalTargets(FieldMotion& motion)
{
    const auto& frac = motion.fractional;
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const SDL_Rect clear_1x{0, motion.page, kWideBaseWidth, kPageHeight};
    const SDL_Rect clear_rect = ScaleRect(WideScissorRect(clear_1x, frac.extra_cols), motion.scale);
    FillTargetRect(motion.target.Get(), motion.width * motion.scale,
                   static_cast<unsigned>(kWideBaseHeight) * motion.scale, clear_rect, frac.clear_r,
                   frac.clear_g, frac.clear_b);
    motion.msaa_dirty_rect = motion.msaa_target ? clear_rect : SDL_Rect{0, 0, 0, 0};
    motion.msaa_needs_resolve = false;
    if (!frac.has_light_mask)
    {
        return;
    }
    if (auto* midpoint_mask = PostPass(PostSlot::LightMidpoint).target.Get())
    {
        FillTargetRect(midpoint_mask, motion.width, kWideBaseHeight,
                       {0, motion.page, static_cast<int>(motion.width), kPageHeight}, 0, 0, 0);
    }
    if (auto* midpoint_mat = PostPass(PostSlot::MaterialNormalMidpoint).target.Get())
    {
        FillTargetRect(midpoint_mat, motion.width, kWideBaseHeight,
                       {0, motion.page, static_cast<int>(motion.width), kPageHeight}, 128, 128,
                       217);
    }
}

void UploadFractionalBatch(SDL_GPUCommandBuffer* cmd, GpuContext& gpu, FieldMotion& motion,
                           const FieldMotion::MotionBatch& batch, const GpuVertex* vptr,
                           const SDL_Rect& clip, const StagedMotionSlice& slice)
{
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    SDL_Rect dst_rect{};
    if (batch.needs_dst)
    {
        dst_rect = ScaleRect(
            VerticesBoundsInClip(vptr, batch.vertex_count, motion.fractional.extra_cols, clip, 1),
            motion.scale);
        PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                          motion.msaa_dst.Get(), motion.width * motion.scale,
                          static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                          motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{gpu.res.vtx_transfer.Get(), slice.vtx_xfer};
    const SDL_GPUBufferRegion vdst{gpu.res.vbuf.Get(), slice.vbuf_off, slice.vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, slice.vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.res.vtx_transfer.Get(), slice.idx_xfer};
    const SDL_GPUBufferRegion idst{gpu.res.ibuf.Get(), slice.ibuf_off, slice.idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, slice.ibuf_cycle);
    if (dst_src != nullptr)
    {
        CopyTextureRegion(copy, dst_src, dst_copy, dst_rect);
    }
    SDL_EndGPUCopyPass(copy);
}

bool ReplayFractionalBatch(SDL_GPUCommandBuffer* cmd, GpuContext& gpu, FieldMotion& motion,
                           const FieldMotion::MotionBatch& batch)
{
    const auto& frac = motion.fractional;
    const GpuVertex* vptr = frac.scratch_vertices.data() + batch.first_vertex;
    const std::uint16_t* iptr = frac.indices.data() + batch.first_index;
    StagedMotionSlice slice{};
    if (!StageMotionSlice(vptr, batch.vertex_count, iptr, batch.index_count, slice.vtx_xfer,
                          slice.idx_xfer, slice.vbuf_off, slice.ibuf_off, slice.vtx_bytes,
                          slice.idx_bytes, slice.vbuf_cycle, slice.ibuf_cycle))
    {
        return false;
    }
    gpu.batch.scissor = batch.scissor;
    gpu.batch.batch_runs = batch.runs;
    gpu.batch.batch_tex_runs = batch.tex_runs;
    gpu.batch.index_count = batch.index_count;
    gpu.batch.vertex_count = batch.vertex_count;
    gpu.batch.clip_to_viewport = batch.clip_to_viewport;
    gpu.draw_offset_x = batch.draw_offset_x;
    gpu.draw_offset_y = batch.draw_offset_y;
    gpu.set_mask = batch.set_mask;
    gpu.check_mask = batch.check_mask;
    gpu.present.scene_layer = batch.scene_layer;
    gpu.res.batch_ibuf_offset = slice.ibuf_off;

    const auto clip = BatchWideClip(frac.extra_cols);
    UploadFractionalBatch(cmd, gpu, motion, batch, vptr, clip, slice);
    DrawBatchToTarget(cmd, {.target = motion.target.Get(),
                            .dst_tex = motion.dst.Get(),
                            .msaa_target = motion.msaa_target.Get(),
                            .msaa_dst_tex = motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &motion.msaa_needs_resolve,
                            .vbuf_offset = slice.vbuf_off,
                            .ibuf_offset = slice.ibuf_off,
                            .scale = motion.scale,
                            .offset_x_extra = frac.extra_cols,
                            .target_w = static_cast<int>(motion.width),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = clip,
                            .use_upscaled = batch.use_upscaled,
                            .canonical = !HasDisplayTarget() && frac.extra_cols == 0,
                            .needs_dst = batch.needs_dst,
                            .units_per_pixel = 1.0F});
    if (batch.scene_layer != psx::SceneLayer::Inactive && gpu.LightingEnabled())
    {
        DispatchLightMask(cmd, PostSlot::LightMidpoint, slice.vbuf_off, 1.0F);
        DispatchMaterialNormal(cmd, PostSlot::MaterialNormalMidpoint, slice.vbuf_off, 1.0F);
    }
    return true;
}

}

void TrackFieldVertices(const GpuVertex* verts, std::size_t count, bool textured)
{
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion_state.motion;
    if (!IsMainDisplayScissor(gpu.batch.scissor) || gpu.batch.scissor.y < motion.page ||
        gpu.batch.scissor.y + gpu.batch.scissor.h > motion.page + kWideBaseHeight / 2)
    {
        motion.rendering = false;
        return;
    }
    if (motion.rendering)
    {
        AppendHalfPixelVertices(motion, {verts, count});
    }
    if (gpu.draw_offset_x != 0 || gpu.draw_offset_y != motion.page)
    {
        return;
    }
    if (motion.owner.anchored && motion.owner.name != 0U)
    {
        TrackAnchoredVertices(motion, count);
        return;
    }
    if (count != kTriVertices && count != kQuadVertices)
    {
        return;
    }
    // Opaque flat polygons can back a textured wall tile. They need the same camera motion
    // so the backing stays covered at the midpoint.
    constexpr auto kFlatPolygonMask = kTpagePolygonBit | kTpageCanDitherBit;
    const bool flat_opaque =
        (verts->tpage & kFlatPolygonMask) == kTpagePolygonBit && verts->a == kOpaqueAlpha;
    if (textured || flat_opaque || motion.sources.front() != 0)
    {
        TrackFieldSurface(motion, {verts, count});
    }
}

void DrawFieldMidpoint(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_upscaled)
{
    constexpr int kHalfPixelUnits = 2;
    auto& gpu = ActiveGpu();
    auto& motion = gpu.motion_state.motion;
    Uint32 xfer_off = 0U;
    Uint32 vbuf_off = 0U;
    Uint32 bytes = 0U;
    bool vbuf_cycle = true;
    if (!StageMotionVertexSlice(xfer_off, vbuf_off, bytes, vbuf_cycle))
    {
        motion.rendering = false;
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    const auto clip = BatchWideClip(extra);
    UploadFieldMidpointPass(cmd, xfer_off, vbuf_off, bytes, vbuf_cycle, needs_dst, extra, clip,
                            kHalfPixelUnits);
    DrawBatchToTarget(cmd, {.target = motion.target.Get(),
                            .dst_tex = motion.dst.Get(),
                            .msaa_target = motion.msaa_target.Get(),
                            .msaa_dst_tex = motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &motion.msaa_needs_resolve,
                            .vbuf_offset = vbuf_off,
                            .ibuf_offset = gpu.res.batch_ibuf_offset,
                            .scale = motion.scale,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = clip,
                            .use_upscaled = draw_upscaled,
                            .canonical = !HasDisplayTarget() && extra == 0,
                            .needs_dst = needs_dst,
                            .units_per_pixel = kHalfPixelUnits});
    if (gpu.present.scene_layer != psx::SceneLayer::Inactive)
    {
        DispatchLightMask(cmd, PostSlot::LightMidpoint, vbuf_off, kHalfPixelUnits);
        DispatchMaterialNormal(cmd, PostSlot::MaterialNormalMidpoint, vbuf_off, kHalfPixelUnits);
    }
    RecordFractionalBatch(gpu, motion, needs_dst, draw_upscaled);
}

bool CanPresentFieldMotion(const GpuContext& gpu, float& out_alpha) noexcept
{
    const int mode = gpu.motion_state.motion_interpolation_mode;
    if (mode <= static_cast<int>(MotionInterpolationMode::Off) || !MotionTargetReady(gpu))
    {
        return false;
    }
    const std::uint64_t tick = CurrentVideoTick();
    const std::uint64_t draw_tick = gpu.motion_state.motion.draw_tick;
    if (tick <= draw_tick)
    {
        return false;
    }
    return ResolveFractionalAlpha(gpu, mode, tick - draw_tick, out_alpha);
}

bool NeedsFractionalReplay(const FieldMotion& motion, float alpha) noexcept
{
    constexpr float kAlphaEps = 0.015F;
    const float rendered = motion.target_is_midpoint ? kMidpointAlpha : motion.rendered_alpha;
    return std::fabs(alpha - rendered) > kAlphaEps;
}

void ReplayFractionalBatches(SDL_GPUCommandBuffer* cmd, GpuContext& gpu, FieldMotion& motion)
{
    const ScopedBatchState saved(gpu);
    for (const auto& batch : motion.fractional.batches)
    {
        if (batch.vertex_count == 0U || batch.index_count == 0U)
        {
            continue;
        }
        if (!ReplayFractionalBatch(cmd, gpu, motion, batch))
        {
            break;
        }
    }
}

void PrepareFractionalMotionForPresent(SDL_GPUCommandBuffer* cmd)
{
    auto& gpu = ActiveGpu();
    float alpha = 0.0F;
    if (!FractionalModeActive() || !CanPresentFieldMotion(gpu, alpha))
    {
        return;
    }
    auto& motion = gpu.motion_state.motion;
    if (!NeedsFractionalReplay(motion, alpha))
    {
        return;
    }
    auto& frac = motion.fractional;
    if (!frac.valid || frac.tex_cache_gen != gpu.tex_cache.tex_scale_generation ||
        frac.vertices.size() != frac.deltas.size() || !motion.target)
    {
        frac.valid = false;
        return;
    }
    const bool fluid = gpu.motion_state.motion_interpolation_mode ==
                       static_cast<int>(MotionInterpolationMode::Fluid);
    InterpolateFractionalVertices(frac, alpha, motion.scale == 1U, fluid);
    ClearFractionalTargets(motion);
    ReplayFractionalBatches(cmd, gpu, motion);
    motion.rendered_alpha = alpha;
    motion.target_is_midpoint = false;
}

}
