#include "console/gpu/video.h"

#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <span>

namespace frontend::gpu_detail
{
namespace
{

bool SameSurface(std::span<const GpuVertex> a, std::span<const GpuVertex> b)
{
    if (a.size() != b.size() || a.front().a != b.front().a)
    {
        return false;
    }
    constexpr int kMaxTravel = 12;
    constexpr int kMaxWarp = 2;
    const int dx = a.front().x - b.front().x;
    const int dy = a.front().y - b.front().y;
    if (std::abs(dx) > kMaxTravel || std::abs(dy) > kMaxTravel)
    {
        return false;
    }
    // A projected seam may collapse or reopen between frames. Its high UV bytes
    // are a sampling correction, not part of the original texture coordinates.
    const bool seam = ((a.front().tpage | b.front().tpage) & kTpageTileSeamBit) != 0U;
    const int uv_mask = seam ? static_cast<int>(kByteMask) : -1;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if ((a[i].u & uv_mask) != (b[i].u & uv_mask) || (a[i].v & uv_mask) != (b[i].v & uv_mask) ||
            a[i].twin != b[i].twin || std::abs(a[i].x - b[i].x - dx) > kMaxWarp ||
            std::abs(a[i].y - b[i].y - dy) > kMaxWarp)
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

void SetFieldMidpoint(FieldMotion& motion, std::span<const GpuVertex> origin,
                      std::span<const GpuVertex> current)
{
    // Use one rounding rule for every shared edge. At 1x stay on the pixel grid
    // to avoid filtering sprites. Scaled targets can represent half pixels.
    const bool snap = motion.scale == 1U;
    const auto position = [snap](std::int16_t from, std::int16_t to)
    { return static_cast<std::int16_t>(snap ? 2 * std::midpoint(from, to) : from + to); };
    bool moved = false;
    for (std::size_t i = 0; i < origin.size(); ++i)
    {
        auto& vertex = motion.vertices[ActiveGpu().batch.vertex_count + i];
        vertex.x = position(origin[i].x, current[i].x);
        vertex.y = position(origin[i].y, current[i].y);
        const auto& a = origin[i].projected;
        const auto& b = current[i].projected;
        vertex.projected =
            a.depth > 0 && b.depth > 0
                ? ProjectedPoint{a.x + b.x, a.y + b.y, std::midpoint(a.depth, b.depth)}
                : ProjectedPoint{};
        moved |= vertex.projected.depth > 0 && (a.x != b.x || a.y != b.y);
        moved |= vertex.x != 2 * origin[i].x || vertex.y != 2 * origin[i].y;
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
    // Only resolve duplicates when one tile travels less than half as far as the rest.
    if (next != kNoMatch && (AxisAligned(points) || 2 * nearest >= next))
    {
        return nullptr;
    }
    return match;
}

FieldMotion::Surface* FindNamedSurface(FieldMotion::Page& previous, std::size_t bucket,
                                       const FieldMotion::Surface& current)
{
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        if (surface.name == current.name && surface.part == current.part &&
            surface.count == current.count && !surface.matched)
        {
            return &surface;
        }
    }
    return nullptr;
}

void TrackAnchoredVertices(FieldMotion& motion, std::size_t count)
{
    const auto& owner = motion.owner;
    const auto named = [&owner](const FieldMotion::Anchor& anchor)
    { return anchor.name == owner.name; };
    if (std::ranges::none_of(motion.current.anchors, named))
    {
        motion.current.anchors.push_back({owner.name, owner.anchor_x, owner.anchor_y});
    }
    ++motion.tracked;
    const auto origin = std::ranges::find_if(motion.previous.anchors, named);
    if (!motion.rendering || origin == motion.previous.anchors.end())
    {
        return;
    }
    ++motion.matched;
    const int snap = motion.scale == 1U ? 2 : 1;
    const int dx = (owner.anchor_x - origin->x) / snap * snap;
    const int dy = (owner.anchor_y - origin->y) / snap * snap;
    if (dx == 0 && dy == 0)
    {
        return;
    }
    ++motion.moved;
    for (std::size_t i = 0; i < count; ++i)
    {
        auto& vertex = motion.vertices[ActiveGpu().batch.vertex_count + i];
        vertex.x = static_cast<std::int16_t>(vertex.x - dx);
        vertex.y = static_cast<std::int16_t>(vertex.y - dy);
    }
}

const GpuVertex* PreviousCorner(const FieldMotion::Page& page, std::uint64_t key)
{
    if (page.corner_heads.empty())
    {
        return nullptr;
    }
    auto index = page.corner_heads[key % page.corner_heads.size()];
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

void TrackCorners(FieldMotion& motion, std::span<const GpuVertex> points)
{
    std::array<GpuVertex, kQuadVertices> origin{};
    auto& page = motion.current;
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const auto key = motion.sources[i];
        auto& head = page.corner_heads[key % page.corner_heads.size()];
        page.corners.push_back({key, head, page.surfaces.size() - 1U, i});
        head = page.corners.size();
        const auto* previous = PreviousCorner(motion.previous, key);
        origin[i] = previous ? *previous : points[i];
    }
    if (motion.rendering)
    {
        SetFieldMidpoint(motion, std::span{origin}.first(points.size()), points);
    }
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
    const auto bucket = static_cast<std::size_t>((name != 0U ? name + part : key ^ uv) %
                                                 motion.current.heads.size());
    auto& head = motion.current.heads[bucket];
    auto& surface = motion.current.surfaces.emplace_back(
        FieldMotion::Surface{{}, key, head, points.size(), name, part});
    std::ranges::copy(points, surface.vertices.begin());
    head = motion.current.surfaces.size();
    ++motion.current.remaining;
    ++motion.tracked;
    const bool shared = motion.sources.front() != 0;
    if (shared)
    {
        TrackCorners(motion, points);
    }
    if (!motion.rendering)
    {
        return;
    }
    auto* match = name != 0U ? FindNamedSurface(motion.previous, bucket, surface)
                             : FindPreviousSurface(motion.previous, bucket, key, points);
    if (match == nullptr)
    {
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
    // Signed 11-bit positions fit in half-pixel units. Unmatched geometry stays at
    // its endpoint. For matched quads the sum gives the exact midpoint in these units.
    for (const auto& source : verts)
    {
        auto& vertex = motion.vertices.emplace_back(source);
        vertex.projected.x *= 2;
        vertex.projected.y *= 2;
        vertex.x = static_cast<std::int16_t>(vertex.x * 2);
        vertex.y = static_cast<std::int16_t>(vertex.y * 2);
    }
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
    }
}

}
