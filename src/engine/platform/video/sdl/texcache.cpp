#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/hash.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "internal.h"
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <span>
#include <utility>

namespace platform::gfx::detail
{

std::size_t TexScaleKeyHash::operator()(const TexScaleKey& k) const noexcept
{
    constexpr std::size_t kKeyBytes = 24U;
    constexpr std::size_t kOffClut = 8U;
    constexpr std::size_t kOffTwin = 16U;
    constexpr std::size_t kOffW = 20U;
    constexpr std::size_t kOffH = 22U;
    std::array<std::uint8_t, kKeyBytes> buf{};
    std::memcpy(buf.data(), &k.tex_hash, sizeof(k.tex_hash));
    std::memcpy(buf.data() + kOffClut, &k.clut_hash, sizeof(k.clut_hash));
    std::memcpy(buf.data() + kOffTwin, &k.twin, sizeof(k.twin));
    std::memcpy(buf.data() + kOffW, &k.tex_w, sizeof(k.tex_w));
    std::memcpy(buf.data() + kOffH, &k.tex_h, sizeof(k.tex_h));
    std::uint64_t h = core::hash::FastHash64(buf);
    constexpr unsigned kMixShift = 13U;
    constexpr unsigned kAlgoShift = 21U;
    constexpr unsigned kItemShift = 29U;
    constexpr unsigned kHiddenShift = 32U;
    h ^= (static_cast<std::uint64_t>(k.bpp) << 1U) ^
         (static_cast<std::uint64_t>(k.scale) << kMixShift) ^
         (static_cast<std::uint64_t>(k.algo) << kAlgoShift) ^
         (static_cast<std::uint64_t>(k.item_key) << kItemShift) ^
         (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(k.hidden)) << kHiddenShift);
    return static_cast<std::size_t>(h ^ k.source_palette);
}

std::uint64_t HashTextureUpload(std::span<const std::uint16_t> words) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        return core::hash::FastHash64(core::AsBytes(words));
    }
    return core::hash::Fnv1a64Le16(words);
}

namespace
{

constexpr int kSectorSide = 32;
constexpr int kPageUnitW = 64;
constexpr int kPageH = 256;
constexpr int kPageMask = 255;
constexpr unsigned kBppShift = 7U;
constexpr unsigned kPageYShift = 4U;
constexpr unsigned kPageXMask = 0x0FU;
constexpr unsigned kClutMaskX = 63U;
constexpr unsigned kClutMaskY = 511U;
constexpr unsigned kClutShiftY = 6U;
constexpr int kClutUnitX = 16;
constexpr int kClut4Count = 16;
constexpr int kClut8Count = 256;

bool RectContains(const SDL_Rect& outer, const SDL_Rect& inner) noexcept
{
    return outer.x <= inner.x && outer.y <= inner.y && (outer.x + outer.w) >= (inner.x + inner.w) &&
           (outer.y + outer.h) >= (inner.y + inner.h);
}

SDL_Rect IntersectRect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w);
    const int y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0)
    {
        return {0, 0, 0, 0};
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

std::uint64_t MixRectIntoHash(std::uint64_t base_hash, int rx, int ry, int rw, int rh) noexcept
{
    const std::array<std::int32_t, 4> dims{rx, ry, rw, rh};
    return core::hash::Fnv1a64Update(base_hash,
                                     core::hash::AsBytes(std::span<const std::int32_t>(dims)));
}

std::uint64_t HashShadowRect(const SDL_Rect& r) noexcept
{
    const auto& shadow = ActiveGPU().targets.rgb24_shadow;
    const auto width = static_cast<std::size_t>(r.w);
    if (r.w == kSectorSide && r.h == kSectorSide)
    {
        // Raw texture packs name the contiguous LoadImage data, without the VRAM pitch.
        std::array<std::uint16_t, kSectorSide * kSectorSide> words;
        for (std::size_t y = 0; y < kSectorSide; ++y)
        {
            const auto start =
                (static_cast<std::size_t>(r.y) + y) * kVRAMWidth + static_cast<std::size_t>(r.x);
            std::memcpy(words.data() + y * width, shadow.data() + start, width * sizeof(words[0]));
        }
        return HashTextureUpload(words);
    }
    if (r.h == 1)
    {
        const std::span<const std::uint16_t> row_span(
            shadow.data() + (static_cast<std::size_t>(r.y) * kVRAMWidth) +
                static_cast<std::size_t>(r.x),
            width);
        return core::hash::FastHash64(core::hash::AsBytes(row_span));
    }
    std::uint64_t h = core::hash::kFnv1a64OffsetBasis;
    for (int row = 0; row < r.h; ++row)
    {
        const std::span<const std::uint16_t> row_span(
            shadow.data() + (static_cast<std::size_t>(r.y + row) * kVRAMWidth) +
                static_cast<std::size_t>(r.x),
            width);
        h ^= core::hash::FastHash64(core::hash::AsBytes(row_span));
        h *= core::hash::kFnv1a64Prime;
    }
    return h;
}

// Only cache validated rectangles. Collisions replace the previous digest.
std::uint64_t CachedShadowHash(const SDL_Rect& r) noexcept
{
    const auto offset =
        (static_cast<std::size_t>(r.y) * kVRAMWidth) + static_cast<std::size_t>(r.x);
    const auto shape = (static_cast<std::size_t>(r.h) * kVRAMWidth) + static_cast<std::size_t>(r.w);
    auto& entry =
        ActiveGPU().targets.shadow_hashes[(offset * kVRAMHeight + shape) % kShadowHashSlots];
    if (!SDL_RectsEqual(&entry.rect, &r))
    {
        entry = {r, HashShadowRect(r)};
    }
    return entry.hash;
}

void InvalidateShadowHashes(const SDL_Rect& dirty) noexcept
{
    for (auto& entry : ActiveGPU().targets.shadow_hashes)
    {
        if (entry.rect.w != 0 && RectsIntersect(entry.rect, dirty))
        {
            entry.rect = {};
        }
    }
}

bool ComputeClutHash(int bpp, std::uint16_t clut, std::uint64_t& out_hash) noexcept
{
    if (bpp >= 2)
    {
        out_hash = 0U;
        return true;
    }
    const int count = (bpp == 0) ? kClut4Count : kClut8Count;
    const int cx = static_cast<int>(clut & kClutMaskX) * kClutUnitX;
    const int cy = static_cast<int>((clut >> kClutShiftY) & kClutMaskY);
    const int first_w = std::min(count, kVRAMWidth - cx);
    if (!AreShadowTilesValid({cx, cy, first_w, 1}))
    {
        return false;
    }
    if (first_w == count)
    {
        out_hash = CachedShadowHash({cx, cy, count, 1});
        return true;
    }
    if (!AreShadowTilesValid({0, cy, count - first_w, 1}))
    {
        return false;
    }
    std::array<std::uint16_t, kClut8Count> words{};
    const auto* row =
        ActiveGPU().targets.rgb24_shadow.data() + (static_cast<std::size_t>(cy) * kVRAMWidth);
    std::memcpy(words.data(), row + cx, static_cast<std::size_t>(first_w) * sizeof(std::uint16_t));
    std::memcpy(words.data() + first_w, row,
                static_cast<std::size_t>(count - first_w) * sizeof(std::uint16_t));
    out_hash = core::hash::FastHash64(core::hash::AsBytes(
        std::span<const std::uint16_t>(words.data(), static_cast<std::size_t>(count))));
    return true;
}

constexpr int kTexels4bpp = 4;
constexpr int kTexels8bpp = 2;
constexpr int kScale2x = 2;
constexpr int kScale4x = 4;
constexpr int kScale8x = 8;
constexpr int kScale16x = 16;

int TexelsPerWord(int bpp) noexcept
{
    if (bpp == 0)
    {
        return kTexels4bpp;
    }
    return bpp == 1 ? kTexels8bpp : 1;
}

struct SampledPageSpec
{
    int page_x = 0;
    int page_y = 0;
    int bpp = 0;
    int texels_per_word = kTexels4bpp;
    SDL_Rect page_vram{0, 0, 0, 0};
    SDL_Rect need_vram{0, 0, 0, 0};
    bool has_window = false;
};

} // namespace

SDL_Rect IsolatedSpriteRect(const GPUVertex& v) noexcept
{
    const bool is_poly = (v.tpage & kTpagePolygonBit) != 0U;
    const bool sprite_quad = (v.tpage & kTpageSpriteQuadBit) != 0U;
    if (v.twin != kDefaultTwin || (is_poly && !sprite_quad))
    {
        return {};
    }
    // An unclipped sprite quad's trailing edges are one texel beyond the sampled span.
    const bool clipped_sprite = sprite_quad && ((v.tpage & kTpageSpriteQuadClippedBit) != 0U);
    const bool shrink_trailing = sprite_quad && !clipped_sprite;
    const bool flipped_u = (v.tpage & kTpageSpriteQuadFlipUBit) != 0U;
    int min_u = v.u_min + static_cast<int>(shrink_trailing && flipped_u);
    int max_u = v.u_max - static_cast<int>(shrink_trailing && !flipped_u);
    int min_v = v.v_min;
    int max_v = v.v_max - static_cast<int>(shrink_trailing);
    if (min_u >= 0 && max_u >= min_u && (min_u & ~kPageMask) == (max_u & ~kPageMask))
    {
        min_u &= kPageMask;
        max_u &= kPageMask;
    }
    if (min_v >= 0 && max_v >= min_v && (min_v & ~kPageMask) == (max_v & ~kPageMask))
    {
        min_v &= kPageMask;
        max_v &= kPageMask;
    }
    if (min_u < 0 || min_v < 0 || max_u < min_u || max_v < min_v || max_u > kPageMask ||
        max_v > kPageMask)
    {
        return {};
    }
    return {min_u, min_v, max_u - min_u + 1, max_v - min_v + 1};
}

namespace
{

void ComputeSampledTexelBounds(const GPUVertex& v, bool has_window, int& min_u, int& max_u,
                               int& min_v, int& max_v) noexcept
{
    min_u = 0;
    max_u = kPageMask;
    min_v = 0;
    max_v = kPageMask;
    if (has_window)
    {
        const auto mx = static_cast<int>(v.twin & kByteMask);
        const auto my = static_cast<int>((v.twin >> kByteShift) & kByteMask);
        const auto ox = static_cast<int>((v.twin >> kHalfWordShift) & kByteMask);
        const auto oy = static_cast<int>((v.twin >> kTopByteShift) & kByteMask);
        min_u = ox;
        max_u = ox | mx;
        min_v = oy;
        max_v = oy | my;
        return;
    }
    const bool wrap_u =
        (v.u_max - v.u_min >= kPageMask) || ((v.u_min & ~kPageMask) != (v.u_max & ~kPageMask));
    const bool wrap_v =
        (v.v_max - v.v_min >= kPageMask) || ((v.v_min & ~kPageMask) != (v.v_max & ~kPageMask));
    if (!wrap_u)
    {
        min_u = v.u_min & kPageMask;
        max_u = v.u_max & kPageMask;
    }
    if (!wrap_v)
    {
        min_v = v.v_min & kPageMask;
        max_v = v.v_max & kPageMask;
    }
}

bool BuildSampledPageSpec(const GPUVertex& v, const SDL_Rect& isolated,
                          SampledPageSpec& out) noexcept
{
    out.bpp = std::min(static_cast<int>((v.tpage >> kBppShift) & kTwoBitMask), 2);
    out.page_x = static_cast<int>(v.tpage & kPageXMask) * kPageUnitW;
    out.page_y = static_cast<int>((v.tpage >> kPageYShift) & 1U) * kPageH;
    out.texels_per_word = TexelsPerWord(out.bpp);
    const int page_words_w = kPageH / out.texels_per_word;
    if (out.page_x + page_words_w > kVRAMWidth)
    {
        return false;
    }
    out.page_vram = {out.page_x, out.page_y, page_words_w, kPageH};
    out.has_window = (v.twin != kDefaultTwin);

    int min_u = 0;
    int max_u = 0;
    int min_v = 0;
    int max_v = 0;
    if (isolated.w > 0)
    {
        min_u = isolated.x;
        max_u = isolated.x + isolated.w - 1;
        min_v = isolated.y;
        max_v = isolated.y + isolated.h - 1;
    }
    else
    {
        ComputeSampledTexelBounds(v, out.has_window, min_u, max_u, min_v, max_v);
    }
    const int x0 = out.page_x + (min_u / out.texels_per_word);
    const int x1 = out.page_x + (max_u / out.texels_per_word) + 1;
    out.need_vram = {x0, out.page_y + min_v, x1 - x0, max_v - min_v + 1};
    return out.need_vram.w > 0 && out.need_vram.h > 0 &&
           (out.need_vram.x + out.need_vram.w) <= kVRAMWidth &&
           (out.need_vram.y + out.need_vram.h) <= kVRAMHeight;
}

VRAMUploadEntry* FindCoveringUpload(const SDL_Rect& need_vram) noexcept
{
    auto& targets = ActiveGPU().targets;
    const RegionIndex::CellMask& mask = targets.region_index.CellAt(need_vram.x, need_vram.y);
    for (std::size_t w = 0U; w < kRegionGridWords; ++w)
    {
        std::uint64_t bits = mask[w];
        while (bits != 0U)
        {
            const std::size_t idx = (w << 6U) + static_cast<std::size_t>(std::countr_zero(bits));
            bits &= bits - 1U;
            VRAMUploadEntry& entry = targets.upload_cache[idx];
            if (entry.valid && RectContains(entry.rect, need_vram))
            {
                return &entry;
            }
        }
    }
    return nullptr;
}

bool IsClutAnimating(int bpp, std::uint16_t clut) noexcept
{
    if (bpp >= 2)
    {
        return false;
    }
    constexpr std::uint64_t kClutActiveWindow = 8U;
    constexpr std::uint8_t kMinChurn = 2U;
    const auto cy = static_cast<std::size_t>((clut >> kClutShiftY) & kClutMaskY);
    const auto& gpu = ActiveGPU();
    const std::uint64_t frame = gpu.present.stats.total_frames + 1U;
    return gpu.targets.clut_row_churn[cy] >= kMinChurn &&
           frame <= gpu.targets.clut_row_last_tick[cy] + kClutActiveWindow;
}

bool IsTexturePageStreaming(const SampledPageSpec& spec) noexcept
{
    const auto& gpu = ActiveGPU();
    if (gpu.res.headless_mode || !gpu.res.window_claim)
    {
        return false;
    }
    constexpr int kPageCols = 16;
    constexpr int kPageWordWidth = 64;
    constexpr int kPageRowHeight = 256;
    constexpr std::uint64_t kStreamActiveWindow = 12U;
    constexpr std::uint8_t kMinStreamChurn = 3U;
    const int px = std::clamp(spec.page_x / kPageWordWidth, 0, kPageCols - 1);
    const int py = spec.page_y >= kPageRowHeight ? 1 : 0;
    const std::size_t slot = (static_cast<std::size_t>(py) * static_cast<std::size_t>(kPageCols)) +
                             static_cast<std::size_t>(px);
    const std::uint64_t frame = gpu.present.stats.total_frames + 1U;
    return gpu.targets.page_upload_churn[slot] >= kMinStreamChurn &&
           frame <= gpu.targets.page_upload_last_tick[slot] + kStreamActiveWindow;
}

bool ResolveRegionAndHash(const SampledPageSpec& spec, bool isolated, bool trim_region,
                          SDL_Rect& out_vram, std::uint64_t& out_hash) noexcept
{
    if (VRAMUploadEntry* entry = FindCoveringUpload(spec.need_vram))
    {
        entry->last_used = ++ActiveGPU().targets.upload_cache_clock;
        SDL_Rect region = IntersectRect(entry->rect, spec.page_vram);
        if (spec.has_window || isolated || trim_region)
        {
            region = IntersectRect(region, spec.need_vram);
        }
        if (region.w <= 0 || region.h <= 0)
        {
            return false;
        }
        out_vram = region;
        const bool exact = region.x == entry->rect.x && region.y == entry->rect.y &&
                           region.w == entry->rect.w && region.h == entry->rect.h;
        out_hash = exact ? entry->hash
                         : MixRectIntoHash(entry->hash, region.x - entry->rect.x,
                                           region.y - entry->rect.y, region.w, region.h);
        return true;
    }
    if (!AreShadowTilesValid(spec.need_vram))
    {
        return false;
    }
    out_vram = spec.need_vram;
    const auto& restored = ActiveGPU().targets.restored_tiles;
    if (restored && !isolated && !trim_region && !spec.has_window && spec.bpp < 2)
    {
        // EMI_SectorUploadImage aligns each 32x32-word terrain block to its own
        // origin. MMPX needs the same neighboring texels after loading a snapshot.
        const auto& need = spec.need_vram;
        const SDL_Rect sector{need.x / kSectorSide * kSectorSide,
                              need.y / kSectorSide * kSectorSide, kSectorSide, kSectorSide};
        if (RectContains(sector, need) && AreTileBitsSet(*restored, sector) &&
            AreShadowTilesValid(sector))
        {
            out_vram = sector;
        }
    }
    out_hash = CachedShadowHash(out_vram);
    return true;
}

bool EnsureTexScaleTransfer(Uint32 need_bytes)
{
    auto& gpu = ActiveGPU();
    if (gpu.tex_cache.tex_scale_transfer && gpu.tex_cache.tex_scale_transfer_bytes >= need_bytes)
    {
        return true;
    }
    const auto full_page = static_cast<Uint32>(kPageH * gpu.present.texture_scale) *
                           static_cast<Uint32>(kPageH * gpu.present.texture_scale) *
                           kRgbaBytesPerPixel;
    const Uint32 alloc_bytes = std::max(need_bytes, full_page);
    if (gpu.tex_cache.tex_scale_transfer)
    {
        FlushTextureUploadBatch();
        // SDL3 defers release of in-flight transfer buffers until submitted work completes.
        gpu.tex_cache.tex_scale_transfer.Reset();
    }
    SDL_GPUDevice* dev = gpu.res.device.get();
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, alloc_bytes, 0};
    gpu.tex_cache.tex_scale_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
    gpu.tex_cache.tex_scale_transfer_bytes = gpu.tex_cache.tex_scale_transfer ? alloc_bytes : 0U;
    gpu.tex_cache.tex_scale_transfer_used = 0U;
    gpu.tex_cache.tex_scale_transfer_cycle = true;
    return static_cast<bool>(gpu.tex_cache.tex_scale_transfer);
}

void EvictForBudget(std::uint64_t need_bytes, std::uint64_t pinned_clock)
{
    auto& cache = ActiveGPU().tex_cache;
    std::size_t skipped_pinned = 0U;
    while (cache.tex_scale_cache_bytes + need_bytes > cache.tex_scale_budget_bytes &&
           !cache.tex_scale_lru.Empty())
    {
        const std::uint32_t victim_slot = cache.tex_scale_lru.SelectVictim();
        if (victim_slot == core::cache::CachePool<TexScaleKey>::kInvalid)
        {
            break;
        }
        const TexScaleKey victim_key = cache.tex_scale_lru.At(victim_slot);
        const auto victim = cache.tex_scale_cache.find(victim_key);
        if (victim == cache.tex_scale_cache.end())
        {
            cache.tex_scale_lru.Erase(victim_slot);
            continue;
        }
        if (victim->second.last_used > pinned_clock)
        {
            if (++skipped_pinned >= cache.tex_scale_lru.Size())
            {
                break;
            }
            continue;
        }
        skipped_pinned = 0U;
        cache.tex_scale_cache_bytes -= victim->second.bytes;
        cache.tex_scale_lru.Erase(victim_slot);
        cache.tex_scale_cache.erase(victim);
        ++cache.tex_scale_evictions;
        ++cache.tex_scale_generation;
    }
}

struct ComputeUpscaleUbo
{
    int src_w = 0;
    int src_h = 0;
    int scale = 2;
    int twin_active = 0;
    int twin_mask_x = static_cast<int>(kByteMask);
    int twin_mask_y = static_cast<int>(kByteMask);
    int twin_off_x = 0;
    int twin_off_y = 0;
    int twin_origin_u = 0;
    int twin_origin_v = 0;
    int pad0 = 0;
    int pad1 = 0;
};

constexpr Uint32 kComputeGroupSize = 8U;

bool UploadPixelsToTexture(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* dst_tex, unsigned w,
                           unsigned h, std::span<const std::uint32_t> pixels)
{
    if (cmd == nullptr || dst_tex == nullptr || pixels.size_bytes() > UINT32_MAX)
    {
        return false;
    }
    auto& gpu = ActiveGPU();
    auto& batch = gpu.tex_cache.upload_batch;
    if (batch.cmd != nullptr && batch.cmd != cmd)
    {
        FlushTextureUploadBatch();
    }
    const auto bytes = static_cast<Uint32>(pixels.size() * sizeof(std::uint32_t));
    if (!EnsureTexScaleTransfer(bytes))
    {
        return false;
    }
    Uint32 aligned =
        (gpu.tex_cache.tex_scale_transfer_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = gpu.tex_cache.tex_scale_transfer_cycle;
    if (cycle || aligned < gpu.tex_cache.tex_scale_transfer_used ||
        aligned > gpu.tex_cache.tex_scale_transfer_bytes - bytes)
    {
        FlushTextureUploadBatch(cmd);
        aligned = 0U;
        cycle = true;
    }
    SDL_GPUDevice* dev = gpu.res.device.get();
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, gpu.tex_cache.tex_scale_transfer.Get(), cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + aligned, pixels.data(), bytes);
    SDL_UnmapGPUTransferBuffer(dev, gpu.tex_cache.tex_scale_transfer.Get());
    gpu.tex_cache.tex_scale_transfer_used = aligned + bytes;
    gpu.tex_cache.tex_scale_transfer_cycle = false;

    batch.cmd = cmd;
    batch.uploads.push_back(PendingTextureUpload{dst_tex, aligned, w, h});
    return true;
}

GPUTextureHandle CreateRgbaTexture(unsigned w, unsigned h, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    return {dev, CreateFrameTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      SDL_GPU_SAMPLECOUNT_1, usage)};
}

SDL_GPUComputePipeline* EnsureUpscaleComputePipe(UpscalerComputeKind kind)
{
    if (kind != UpscalerComputeKind::Mmpx)
    {
        return nullptr;
    }
    return ActiveGPU().tex_cache.upscale_compute_pipe.Resolve(
        "upscale_mmpx.comp", {kUpscaleMmpxCompSpv, kUpscaleMmpxCompSpvLen}, kComputeGroupSize,
        kComputeGroupSize, 1U);
}

SDL_GPUTexture* EnsureComputeScratchTex(UpscaleScratch& slot, unsigned w, unsigned h,
                                        SDL_GPUTextureUsageFlags usage)
{
    if (!slot.texture || slot.width < w || slot.height < h)
    {
        const auto width = std::max(slot.width, w);
        const auto height = std::max(slot.height, h);
        auto texture = CreateRgbaTexture(width, height, usage);
        if (!texture)
        {
            return nullptr;
        }
        slot = {std::move(texture), width, height};
    }
    return slot.texture.Get();
}

ComputeUpscaleUbo MakeComputeUbo(int src_w, int src_h, int scale,
                                 const TexWindowParams& twin) noexcept
{
    return {
        .src_w = src_w,
        .src_h = src_h,
        .scale = scale,
        .twin_active = twin.active ? 1 : 0,
        .twin_mask_x = twin.mask_x,
        .twin_mask_y = twin.mask_y,
        .twin_off_x = twin.off_x,
        .twin_off_y = twin.off_y,
        .twin_origin_u = twin.origin_u,
        .twin_origin_v = twin.origin_v,
    };
}

bool DispatchUpscalePass(SDL_GPUComputePipeline* pipe, SDL_GPUTexture* src, SDL_GPUTexture* dst,
                         const ComputeUpscaleUbo& ubo, unsigned dispatch_w, unsigned dispatch_h)
{
    const SDL_GPUStorageTextureReadWriteBinding rw_binding{
        .texture = dst,
        .mip_level = 0U,
        .layer = 0U,
        .cycle = false,
        .padding1 = 0U,
        .padding2 = 0U,
        .padding3 = 0U,
    };
    const auto cmd = AcquireCmd();
    const ScopedComputePass pass(cmd, &rw_binding, 1U);
    if (!pass)
    {
        return false;
    }
    SDL_BindGPUComputePipeline(pass.Get(), pipe);
    const SDL_GPUTextureSamplerBinding samp{src, ActiveGPU().res.sampler.Get()};
    SDL_BindGPUComputeSamplers(pass.Get(), 0U, &samp, 1U);
    SDL_PushGPUComputeUniformData(cmd, 0U, &ubo, sizeof(ubo));
    const Uint32 gx = (dispatch_w + kComputeGroupSize - 1U) / kComputeGroupSize;
    const Uint32 gy = (dispatch_h + kComputeGroupSize - 1U) / kComputeGroupSize;
    SDL_DispatchGPUCompute(pass.Get(), gx, gy, 1U);
    return true;
}

GPUTextureHandle BuildGPUComputeUpscaledTexture(UpscalerComputeKind kind,
                                                const TexWindowParams& twin, int src_w, int src_h,
                                                int scale, std::span<const std::uint32_t> src_px)
{
    SDL_GPUComputePipeline* pipe = EnsureUpscaleComputePipe(kind);
    if (pipe == nullptr)
    {
        return {};
    }
    auto& cache = ActiveGPU().tex_cache;
    const auto w = static_cast<unsigned>(src_w);
    const auto h = static_cast<unsigned>(src_h);
    const auto up_w = static_cast<unsigned>(src_w * scale);
    const auto up_h = static_cast<unsigned>(src_h * scale);
    // Finish allocating before the upload. A texture creation can force a command submission.
    auto* src = EnsureComputeScratchTex(cache.compute_src, w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    auto* dst =
        EnsureComputeScratchTex(cache.compute_out, up_w, up_h, TextureComputePipeline::kUsage);
    auto* mid = scale > kScale2x
                    ? EnsureComputeScratchTex(cache.compute_mid, up_w / kScale2x, up_h / kScale2x,
                                              TextureComputePipeline::kUsage)
                    : nullptr;
    if (!src || !dst || (scale > kScale2x && !mid))
    {
        return {};
    }
    // Keep cached upscaled textures SAMPLER-only so AMD RADV retains DCC compression.
    GPUTextureHandle out = CreateRgbaTexture(up_w, up_h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!out || !UploadPixelsToTexture(AcquireCmd(), src, w, h, src_px))
    {
        return {};
    }
    FlushTextureUploadBatch();
    const bool ok = RunMmpxPasses(
        src_w, src_h, scale, twin,
        [&](int width, int height, const TexWindowParams& window, bool to_dst)
        {
            auto* next = to_dst ? dst : mid;
            const auto ubo = MakeComputeUbo(width, height, kScale2x, window);
            const bool dispatched = DispatchUpscalePass(
                pipe, src, next, ubo, static_cast<unsigned>(width), static_cast<unsigned>(height));
            src = next;
            return dispatched;
        });
    if (!ok)
    {
        return {};
    }
    const ScopedCopyPass copy(AcquireCmd());
    if (!copy)
    {
        return {};
    }
    const SDL_GPUTextureLocation copy_src{dst, 0U, 0U, 0U, 0U, 0U};
    const SDL_GPUTextureLocation copy_dst{out.Get(), 0U, 0U, 0U, 0U, 0U};
    SDL_CopyGPUTextureToTexture(copy.Get(), &copy_src, &copy_dst, up_w, up_h, 1U, false);
    return out;
}

TexWindowParams BuildTexWindowParams(const SampledPageSpec& spec, const GPUVertex& v,
                                     const SDL_Rect& texel_rect) noexcept
{
    return {
        .mask_x = static_cast<std::uint8_t>(v.twin & kByteMask),
        .mask_y = static_cast<std::uint8_t>((v.twin >> kByteShift) & kByteMask),
        .off_x = static_cast<std::uint8_t>((v.twin >> kHalfWordShift) & kByteMask),
        .off_y = static_cast<std::uint8_t>((v.twin >> kTopByteShift) & kByteMask),
        .origin_u = texel_rect.x,
        .origin_v = texel_rect.y,
        .active = spec.has_window,
    };
}

GPUTextureHandle BuildCPUUpscaledTexture(GPUContext& gpu, const ITextureUpscaler& upscaler,
                                         const TexWindowParams& twin_params,
                                         const SDL_Rect& texel_rect, std::size_t dst_pixels)
{
    gpu.tex_cache.tex_scale_dst_scratch.resize(dst_pixels);
    const std::size_t scratch_pixels =
        upscaler.ScratchPixels(texel_rect.w, texel_rect.h, gpu.present.texture_scale);
    std::span<std::uint32_t> mid_scratch{};
    if (scratch_pixels > 0U)
    {
        gpu.tex_cache.tex_scale_mid_scratch.resize(scratch_pixels);
        mid_scratch = std::span<std::uint32_t>(gpu.tex_cache.tex_scale_mid_scratch)
                          .subspan(0U, scratch_pixels);
    }
    upscaler.Upscale({.src = gpu.tex_cache.tex_scale_src_scratch,
                      .width = texel_rect.w,
                      .height = texel_rect.h,
                      .scale = gpu.present.texture_scale,
                      .twin = twin_params,
                      .dst = gpu.tex_cache.tex_scale_dst_scratch,
                      .scratch = mid_scratch});
    return CreateAndUploadUpscaledTexture(
        static_cast<unsigned>(texel_rect.w * gpu.present.texture_scale),
        static_cast<unsigned>(texel_rect.h * gpu.present.texture_scale),
        gpu.tex_cache.tex_scale_dst_scratch);
}

struct ReplacementResult
{
    GPUTextureHandle albedo;
    GPUTextureHandle normal;
    GPUTextureHandle orm;
    std::vector<std::uint32_t> emission;
    bool generated = false;
};

// Palette rows wrap horizontally, just like indexed VRAM reads in the PSX shader.
auto SpritePalette(std::uint16_t clut, int count) noexcept
{
    const int x = (clut & kClutMaskX) * kClutUnitX;
    const int y = (clut >> kClutShiftY) & kClutMaskY;
    const auto* row =
        ActiveGPU().targets.rgb24_shadow.data() + static_cast<std::size_t>(y) * kVRAMWidth;
    std::array<std::uint32_t, kClut8Count> palette{};
    const int first = std::min(count, kVRAMWidth - x);
    auto* bytes = reinterpret_cast<std::uint8_t*>(palette.data());
    ConvertRgb5551ToRgba(row + x, bytes, static_cast<std::size_t>(first));
    if (first < count)
    {
        ConvertRgb5551ToRgba(row, bytes + static_cast<std::size_t>(first) * sizeof(std::uint32_t),
                             static_cast<std::size_t>(count - first));
    }
    return palette;
}

void ApplySpritePalette(std::span<std::uint32_t> pixels, const GPUVertex& vertex, int bpp,
                        const psx::SpriteFade& fade)
{
    const int count = bpp == 0 ? kClut4Count : kClut8Count;
    const auto live = SpritePalette(vertex.clut, count);
    if (!fade.count)
    {
        // Indexed art carries one CLUT slot in red.
        for (auto& pixel : pixels)
        {
            const auto slot = pixel & kByteMask;
            pixel = !pixel || vertex.hidden.Contains(slot) ? 0U : live[slot];
        }
        return;
    }

    // Retail ink follows the live slot, including changes to STP. Custom colours use
    // the same unclipped offset even when all retail colours have saturated.
    const auto original = SpritePalette(fade.source_clut, fade.source_clut ? count : 0);
    constexpr unsigned kLevels = 31U;
    constexpr unsigned kGreen = 5U;
    constexpr unsigned kBlue = 10U;
    const auto channel = [](std::uint32_t pixel, unsigned shift)
    { return (((pixel >> shift) & kByteMask) * kLevels + 127U) / kByteMask; };
    const auto ink = [&](std::uint32_t pixel)
    {
        return channel(pixel, 0) | (channel(pixel, kByteShift) << kGreen) |
               (channel(pixel, kHalfWordShift) << kBlue);
    };
    std::array<std::uint8_t, 1U << 15U> slots{};
    for (unsigned i = 1; i < std::min<unsigned>(fade.count, static_cast<unsigned>(count)); ++i)
    {
        if (original[i])
        {
            slots[ink(original[i])] = static_cast<std::uint8_t>(i);
        }
    }
    for (auto& pixel : pixels)
    {
        if (!pixel)
        {
            continue;
        }
        if (const auto slot = slots[ink(pixel)])
        {
            pixel = vertex.hidden.Contains(slot) ? 0U : live[slot];
            continue;
        }
        auto tinted = pixel & (kByteMask << kTopByteShift);
        for (unsigned c = 0; c < fade.offset.size(); ++c)
        {
            const auto shift = c * kByteShift;
            const int value = static_cast<int>((pixel >> shift) & kByteMask);
            const int offset =
                fade.offset[c] * static_cast<int>(kByteMask) / static_cast<int>(kLevels);
            tinted |= static_cast<std::uint32_t>(std::clamp(value + offset, 0, 255)) << shift;
        }
        pixel = tinted;
    }
}

ReplacementResult ReplacementTexture(GPUContext& gpu, const SDL_Rect& rect, std::size_t dst_pixels,
                                     const SampledPageSpec& spec, const GPUVertex& v,
                                     const TexScaleKey& key)
{
    ReplacementResult out{};
    if (!gpu.textures || gpu.present.texture_scale != kScale4x)
    {
        return out;
    }
    gpu.tex_cache.tex_scale_dst_scratch.resize(dst_pixels);
    gpu.tex_cache.tex_scale_normal_scratch.clear();
    gpu.tex_cache.tex_scale_orm_scratch.clear();
    bool has_normal = false;
    bool has_orm = false;
    bool companion_only = false;
    bool authored = false;
    const platform::gfx::TextureSourceInfo info{
        .page_x = spec.page_x,
        .page_y = spec.page_y,
        .bpp = spec.bpp,
        .clut = key.fade.count ? key.fade.source_clut : v.clut,
        .authored_brightmap = &authored,
        .item_key = key.item_key,
        .raw_vram_hash = key.tex_hash,
        .normal_rgba = &gpu.tex_cache.tex_scale_normal_scratch,
        .orm_rgba = &gpu.tex_cache.tex_scale_orm_scratch,
        .has_normal = &has_normal,
        .has_orm = &has_orm,
        .companion_only = &companion_only,
    };
    if (!gpu.textures->Resolve(rect.w, rect.h, info, gpu.tex_cache.tex_scale_src_scratch,
                               gpu.tex_cache.tex_scale_dst_scratch))
    {
        return out;
    }
    if (key.fade.count)
    {
        ApplySpritePalette(gpu.tex_cache.tex_scale_dst_scratch, v, spec.bpp, key.fade);
    }
    const auto up_w = static_cast<unsigned>(rect.w * kScale4x);
    const auto up_h = static_cast<unsigned>(rect.h * kScale4x);
    out.albedo = CreateAndUploadUpscaledTexture(up_w, up_h, gpu.tex_cache.tex_scale_dst_scratch);
    if (!out.albedo)
    {
        return {};
    }
    if (authored)
    {
        const auto& pixels = gpu.tex_cache.tex_scale_dst_scratch;
        out.emission.reserve(dst_pixels / (kScale4x * kScale4x));
        for (unsigned y = kScale4x / 2; y < up_h; y += kScale4x)
        {
            for (unsigned x = kScale4x / 2; x < up_w; x += kScale4x)
            {
                out.emission.push_back(pixels[y * up_w + x]);
            }
        }
    }
    if (has_normal && gpu.tex_cache.tex_scale_normal_scratch.size() == dst_pixels)
    {
        out.normal =
            CreateAndUploadUpscaledTexture(up_w, up_h, gpu.tex_cache.tex_scale_normal_scratch);
    }
    if (has_orm && gpu.tex_cache.tex_scale_orm_scratch.size() == dst_pixels)
    {
        out.orm = CreateAndUploadUpscaledTexture(up_w, up_h, gpu.tex_cache.tex_scale_orm_scratch);
    }
    return out;
}

const TexScaleEntry* InsertCacheEntry(GPUContext& gpu, const TexScaleKey& key,
                                      ReplacementResult textures, std::uint64_t entry_bytes)
{
    const std::uint32_t lru_slot = gpu.tex_cache.tex_scale_lru.EmplaceFront(key);
    const auto entry = gpu.tex_cache.tex_scale_cache.emplace(
        key, TexScaleEntry{std::move(textures.albedo), std::move(textures.normal),
                           std::move(textures.orm), entry_bytes, ++gpu.tex_cache.tex_scale_clock,
                           lru_slot, std::move(textures.emission), textures.generated});
    gpu.tex_cache.tex_scale_cache_bytes += entry_bytes;
    return &entry.first->second;
}

bool CanBuildUpscaledMiss(GPUContext& gpu) noexcept
{
    const auto max_misses = gpu.res.policy.texture_misses;
    if (!gpu.res.headless_mode && gpu.res.window_claim &&
        gpu.tex_cache.tex_scale_frame_misses >= max_misses)
    {
        return false;
    }
    ++gpu.tex_cache.tex_scale_frame_misses;
    return true;
}

// Clear the hidden entries before scaling, so their color cannot bleed into the enlarged edges.
void ClearHiddenTexels(const SampledPageSpec& spec, const SDL_Rect& rect, psx::HiddenSlots hidden,
                       std::span<const std::uint16_t> vram, std::span<std::uint32_t> pixels)
{
    if (hidden.Empty() || spec.texels_per_word <= 1 || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    if (vram.size() < static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight ||
        pixels.size() < static_cast<std::size_t>(rect.h) * static_cast<std::size_t>(rect.w))
    {
        return;
    }
    constexpr int kWordBits = 16;
    const auto texels_per_word = static_cast<unsigned>(spec.texels_per_word);
    const unsigned bits = static_cast<unsigned>(kWordBits / spec.texels_per_word);
    const unsigned mask = (1U << bits) - 1U;
    for (int row = 0; row < rect.h; ++row)
    {
        const int y = (spec.page_y + rect.y + row) & (kVRAMHeight - 1);
        const auto line = vram.subspan(static_cast<std::size_t>(y) * kVRAMWidth, kVRAMWidth);
        const auto out =
            pixels.subspan(static_cast<std::size_t>(row) * static_cast<std::size_t>(rect.w),
                           static_cast<std::size_t>(rect.w));
        for (int col = 0; col < rect.w; ++col)
        {
            const unsigned u = static_cast<unsigned>(rect.x + col) & 0xFFU;
            const unsigned x = (static_cast<unsigned>(spec.page_x) + (u / texels_per_word)) &
                               static_cast<unsigned>(kVRAMWidth - 1);
            const unsigned word = line[static_cast<std::size_t>(x)];
            const unsigned shift = (u % texels_per_word) * bits;
            if (hidden.Contains((word >> shift) & mask))
            {
                out[static_cast<std::size_t>(col)] = 0U;
            }
        }
    }
}

ReplacementResult BuildUpscaledTexture(GPUContext& gpu, const ITextureUpscaler& upscaler,
                                       const SampledPageSpec& spec, const GPUVertex& v,
                                       const SDL_Rect& texel_rect, const TexScaleKey& key,
                                       const TexWindowParams& twin_params, std::size_t dst_pixels)
{
    const auto decode = [&](std::uint16_t clut)
    {
        gpu.decode_psx_fn(gpu.targets.rgb24_shadow, spec.page_x, spec.page_y, spec.bpp, clut,
                          texel_rect.x, texel_rect.y, texel_rect.w, texel_rect.h,
                          gpu.tex_cache.tex_scale_src_scratch);
        ClearHiddenTexels(spec, texel_rect, key.hidden, gpu.targets.rgb24_shadow,
                          gpu.tex_cache.tex_scale_src_scratch);
    };
    ReplacementResult rep;
    if (!key.pose)
    {
        // A temporary fade must not change the replacement key.
        decode(key.fade.count ? key.fade.source_clut : v.clut);
        rep = ReplacementTexture(gpu, texel_rect, dst_pixels, spec, v, key);
        if (rep.albedo)
        {
            return rep;
        }
        if (key.fade.count)
        {
            decode(v.clut);
        }
    }
    rep.generated = true;
    rep.albedo = BuildGPUComputeUpscaledTexture(upscaler.ComputeKind(), twin_params, texel_rect.w,
                                                texel_rect.h, key.scale,
                                                gpu.tex_cache.tex_scale_src_scratch);
    if (!rep.albedo)
    {
        rep.albedo = BuildCPUUpscaledTexture(gpu, upscaler, twin_params, texel_rect, dst_pixels);
    }
    return rep;
}

const TexScaleEntry* BuildUpscaledEntry(const SampledPageSpec& spec, const GPUVertex& v,
                                        const SDL_Rect& texel_rect, const TexScaleKey& key,
                                        std::uint64_t pinned_clock)
{
    auto& gpu = ActiveGPU();
    const ITextureUpscaler* upscaler =
        gpu.resolve_upscaler_fn != nullptr
            ? gpu.resolve_upscaler_fn(static_cast<TextureScaleAlgo>(key.algo))
            : nullptr;
    if (upscaler == nullptr || !CanBuildUpscaledMiss(gpu))
    {
        return nullptr;
    }
    ++gpu.tex_cache.tex_scale_misses;
    const std::uint64_t t0 = SDL_GetPerformanceCounter();
    const auto src_pixels =
        static_cast<std::size_t>(texel_rect.w) * static_cast<std::size_t>(texel_rect.h);
    const auto scale_u = static_cast<std::size_t>(key.scale);
    const std::size_t dst_pixels = src_pixels * scale_u * scale_u;
    gpu.tex_cache.tex_scale_src_scratch.resize(src_pixels);
    const TexWindowParams twin_params = BuildTexWindowParams(spec, v, texel_rect);

    const auto base_bytes = static_cast<std::uint64_t>(dst_pixels) * sizeof(std::uint32_t);
    auto rep =
        BuildUpscaledTexture(gpu, *upscaler, spec, v, texel_rect, key, twin_params, dst_pixels);
    const std::uint64_t t1 = SDL_GetPerformanceCounter();
    if (gpu.present.perf_freq > 0U)
    {
        gpu.tex_cache.tex_scale_upload_us += static_cast<double>(t1 - t0) * kMicrosPerSecond /
                                             static_cast<double>(gpu.present.perf_freq);
    }
    if (!rep.albedo)
    {
        return nullptr;
    }
    const std::uint64_t entry_bytes =
        base_bytes * (1ULL + (rep.normal ? 1ULL : 0ULL) + (rep.orm ? 1ULL : 0ULL)) +
        rep.emission.capacity() * sizeof(std::uint32_t);
    auto& cache = gpu.tex_cache;
    if (entry_bytes <= cache.tex_scale_budget_bytes)
    {
        EvictForBudget(entry_bytes, pinned_clock);
    }
    if (cache.tex_scale_cache_bytes + entry_bytes > cache.tex_scale_budget_bytes)
    {
        // Pending uploads borrow these handles until the copy pass has been recorded.
        FlushTextureUploadBatch();
        return nullptr;
    }
    return InsertCacheEntry(gpu, key, std::move(rep), entry_bytes);
}

const TexScaleEntry* TouchScaledTexture(GPUContext& gpu, const TexScaleKey& key)
{
    auto& cache = gpu.tex_cache;
    const auto it = cache.tex_scale_cache.find(key);
    if (it == cache.tex_scale_cache.end())
    {
        return nullptr;
    }
    it->second.last_used = ++cache.tex_scale_clock;
    cache.tex_scale_lru.Touch(it->second.lru_slot);
    ++cache.tex_scale_hits;
    return &it->second;
}

const TexScaleEntry* ResolveUpscaledTexture(const GPUVertex& v, const SDL_Rect& isolated,
                                            std::uint64_t pinned_clock, SDL_Rect& out_texel_rect,
                                            std::uint16_t item_key, const psx::SpriteFade& fade)
{
    auto& gpu = ActiveGPU();
    if (gpu.decode_psx_fn == nullptr || gpu.resolve_upscaler_fn == nullptr ||
        !gpu.targets.rgb24_shadow_valid || gpu.targets.rgb24_shadow.size() != kVRAMPixels)
    {
        return nullptr;
    }
    SampledPageSpec spec{};
    if (!BuildSampledPageSpec(v, isolated, spec) || IsTexturePageStreaming(spec))
    {
        return nullptr;
    }
    SDL_Rect region_vram{};
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    const bool anim_clut = IsClutAnimating(spec.bpp, v.clut);
    if (!ResolveRegionAndHash(spec, isolated.w > 0, anim_clut, region_vram, tex_hash) ||
        !ComputeClutHash(spec.bpp, v.clut, clut_hash))
    {
        return nullptr;
    }
    out_texel_rect = {(region_vram.x - spec.page_x) * spec.texels_per_word,
                      region_vram.y - spec.page_y, region_vram.w * spec.texels_per_word,
                      region_vram.h};
    if (isolated.w > 0)
    {
        out_texel_rect = isolated;
        tex_hash =
            MixRectIntoHash(tex_hash, isolated.x % spec.texels_per_word, 0, isolated.w, isolated.h);
    }
    std::uint64_t source_palette = 0;
    const bool faded = fade.count && spec.bpp < 2 && gpu.present.texture_scale == kScale4x &&
                       gpu.textures && ComputeClutHash(spec.bpp, fade.source_clut, source_palette);
    const TexScaleKey key{
        .tex_hash = tex_hash,
        .clut_hash = clut_hash,
        .source_palette = source_palette,
        .fade = faded ? fade : psx::SpriteFade{},
        .twin = spec.has_window ? v.twin : kDefaultTwin,
        .tex_w = static_cast<std::uint16_t>(out_texel_rect.w),
        .tex_h = static_cast<std::uint16_t>(out_texel_rect.h),
        .bpp = static_cast<std::uint8_t>(spec.bpp),
        .scale = static_cast<std::uint8_t>(gpu.present.texture_scale),
        .algo = static_cast<std::uint8_t>(TextureScaleAlgo::Mmpx),
        .item_key = item_key,
        .hidden = v.hidden,
    };
    if (const auto* cached = TouchScaledTexture(gpu, key))
    {
        return cached;
    }
    return BuildUpscaledEntry(spec, v, out_texel_rect, key, pinned_clock);
}

} // namespace

GPUTextureHandle CreateAndUploadUpscaledTexture(unsigned up_w, unsigned up_h,
                                                std::span<const std::uint32_t> pixels)
{
    GPUTextureHandle tex = CreateRgbaTexture(up_w, up_h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!tex || !UploadPixelsToTexture(AcquireCmd(), tex.Get(), up_w, up_h, pixels))
    {
        return {};
    }
    return tex;
}

void WarmUpscaleComputePipes()
{
    // Compile the compute upscaler at startup so first use does not stall gameplay.
    (void)EnsureUpscaleComputePipe(UpscalerComputeKind::Mmpx);
}

int NormalizeTextureScale(int scale) noexcept
{
    if (scale <= 1)
    {
        return 0;
    }
    if (scale >= kScale16x)
    {
        return kScale16x;
    }
    if (scale >= kScale8x)
    {
        return kScale8x;
    }
    return scale >= kScale4x ? kScale4x : kScale2x;
}

void NoteClutRowUpload(const SDL_Rect& area) noexcept
{
    constexpr int kMaxClutUploadHeight = 4;
    constexpr std::uint64_t kChurnWindow = 8U;
    constexpr std::uint8_t kMaxChurn = 4U;
    if (area.h <= 0 || area.h > kMaxClutUploadHeight)
    {
        return;
    }
    GPUContext& gpu = ActiveGPU();
    const std::uint64_t tick = gpu.present.stats.total_frames + 1U;
    for (int row = area.y; row < area.y + area.h && row < kVRAMHeight; ++row)
    {
        const auto idx = static_cast<std::size_t>(row);
        if (tick > gpu.targets.clut_row_last_tick[idx] &&
            tick <= gpu.targets.clut_row_last_tick[idx] + kChurnWindow)
        {
            gpu.targets.clut_row_churn[idx] = static_cast<std::uint8_t>(
                std::min<unsigned>(gpu.targets.clut_row_churn[idx] + 1U, kMaxChurn));
        }
        else if (tick != gpu.targets.clut_row_last_tick[idx])
        {
            gpu.targets.clut_row_churn[idx] = 1U;
        }
        gpu.targets.clut_row_last_tick[idx] = tick;
    }
}

void NoteTexturePageUpload(const SDL_Rect& area) noexcept
{
    constexpr int kMaxClutUploadHeight = 4;
    constexpr int kPageCols = 16;
    constexpr int kPageWordWidth = 64;
    constexpr int kPageRowHeight = 256;
    constexpr std::uint64_t kChurnWindow = 12U;
    constexpr std::uint8_t kMaxChurn = 6U;
    if (area.w <= 0 || area.h <= kMaxClutUploadHeight)
    {
        return;
    }
    GPUContext& gpu = ActiveGPU();
    const std::uint64_t tick = gpu.present.stats.total_frames + 1U;
    const int x0 = std::clamp(area.x / kPageWordWidth, 0, kPageCols - 1);
    const int x1 = std::clamp((area.x + area.w - 1) / kPageWordWidth, 0, kPageCols - 1);
    const int y0 = area.y >= kPageRowHeight ? 1 : 0;
    const int y1 = (area.y + area.h - 1) >= kPageRowHeight ? 1 : 0;
    for (int py = y0; py <= y1; ++py)
    {
        for (int px = x0; px <= x1; ++px)
        {
            const std::size_t slot =
                (static_cast<std::size_t>(py) * static_cast<std::size_t>(kPageCols)) +
                static_cast<std::size_t>(px);
            if (tick > gpu.targets.page_upload_last_tick[slot] &&
                tick <= gpu.targets.page_upload_last_tick[slot] + kChurnWindow)
            {
                gpu.targets.page_upload_churn[slot] = static_cast<std::uint8_t>(
                    std::min<unsigned>(gpu.targets.page_upload_churn[slot] + 1U, kMaxChurn));
            }
            else if (tick != gpu.targets.page_upload_last_tick[slot])
            {
                gpu.targets.page_upload_churn[slot] = 1U;
            }
            gpu.targets.page_upload_last_tick[slot] = tick;
        }
    }
}

void InvalidateUploadCache(const SDL_Rect& dirty) noexcept
{
    if (dirty.w <= 0 || dirty.h <= 0)
    {
        return;
    }
    auto& targets = ActiveGPU().targets;
    if (targets.restored_tiles)
    {
        ClearTileBits(*targets.restored_tiles, dirty);
    }
    const int x0 = std::clamp(dirty.x / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int x1 =
        std::clamp((dirty.x + dirty.w - 1) / kRegionGridCellSize, 0, kRegionGridCols - 1);
    const int y0 = std::clamp(dirty.y / kRegionGridCellSize, 0, kRegionGridRows - 1);
    const int y1 =
        std::clamp((dirty.y + dirty.h - 1) / kRegionGridCellSize, 0, kRegionGridRows - 1);
    RegionIndex::CellMask combined{};
    for (int cy = y0; cy <= y1; ++cy)
    {
        const std::size_t row =
            static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols);
        for (int cx = x0; cx <= x1; ++cx)
        {
            const auto& cell = targets.region_index.cells[row + static_cast<std::size_t>(cx)];
            for (std::size_t w = 0U; w < kRegionGridWords; ++w)
            {
                combined[w] |= cell[w];
            }
        }
    }
    for (std::size_t w = 0U; w < kRegionGridWords; ++w)
    {
        std::uint64_t bits = combined[w];
        while (bits != 0U)
        {
            const std::size_t idx = (w << 6U) + static_cast<std::size_t>(std::countr_zero(bits));
            bits &= bits - 1U;
            VRAMUploadEntry& entry = targets.upload_cache[idx];
            if (entry.valid && RectsIntersect(entry.rect, dirty))
            {
                targets.region_index.Remove(idx, entry.rect);
                entry.valid = false;
            }
        }
    }
}

bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    auto& targets = ActiveGPU().targets;
    const RegionIndex::CellMask& mask = targets.region_index.CellAt(area.x, area.y);
    for (std::size_t w = 0U; w < kRegionGridWords; ++w)
    {
        std::uint64_t bits = mask[w];
        while (bits != 0U)
        {
            const std::size_t idx = (w << 6U) + static_cast<std::size_t>(std::countr_zero(bits));
            bits &= bits - 1U;
            VRAMUploadEntry& entry = targets.upload_cache[idx];
            if (entry.valid && entry.hash == hash && entry.rect.x == area.x &&
                entry.rect.y == area.y && entry.rect.w == area.w && entry.rect.h == area.h)
            {
                entry.last_used = ++targets.upload_cache_clock;
                return true;
            }
        }
    }
    return false;
}

void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    auto& targets = ActiveGPU().targets;
    const std::size_t n = targets.upload_cache.size();
    const std::size_t victim_idx = targets.upload_cache_hand;
    targets.upload_cache_hand = (victim_idx + 1U) % n;
    VRAMUploadEntry& victim = targets.upload_cache[victim_idx];
    if (victim.valid)
    {
        targets.region_index.Remove(victim_idx, victim.rect);
    }
    victim.rect = area;
    victim.hash = hash;
    victim.last_used = ++targets.upload_cache_clock;
    ++targets.upload_mutation_gen;
    victim.valid = true;
    targets.region_index.Insert(victim_idx, area);
}

void ClearUploadCache()
{
    auto& targets = ActiveGPU().targets;
    for (VRAMUploadEntry& entry : targets.upload_cache)
    {
        entry.valid = false;
    }
    targets.region_index.Clear();
    targets.upload_cache_clock = 0U;
    ++targets.upload_mutation_gen;
    targets.upload_cache_hand = 0U;
    targets.restored_tiles.reset();
    targets.clut_row_last_tick.fill(0U);
    targets.clut_row_churn.fill(0U);
    targets.page_upload_last_tick.fill(0U);
    targets.page_upload_churn.fill(0U);
}

void MarkShadowTilesValid(const SDL_Rect& rect) noexcept
{
    const SDL_Rect c = ClampToVRAM(rect);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    InvalidateShadowHashes(c);
    MarkTileBits(ActiveGPU().targets.shadow_valid_tiles, c);
}

void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept
{
    if (!ActiveGPU().targets.rgb24_shadow_valid)
    {
        return;
    }
    const SDL_Rect c = ClampToVRAM(rect);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    InvalidateShadowHashes(c);
    ClearTileBits(ActiveGPU().targets.shadow_valid_tiles, c);
}

bool AreShadowTilesValid(const SDL_Rect& rect) noexcept
{
    return AreTileBitsSet(ActiveGPU().targets.shadow_valid_tiles, rect);
}

void ResetTexScaleTransferCursor() noexcept
{
    ActiveGPU().tex_cache.tex_scale_transfer_used = 0U;
    ActiveGPU().tex_cache.tex_scale_transfer_cycle = true;
    ActiveGPU().tex_cache.tex_scale_frame_misses = 0U;
}

void FlushTextureUploadBatch(SDL_GPUCommandBuffer* cmd) noexcept
{
    auto& tex_cache = ActiveGPU().tex_cache;
    auto& batch = tex_cache.upload_batch;
    if (batch.uploads.empty())
    {
        batch.cmd = nullptr;
        return;
    }
    SDL_GPUCommandBuffer* target_cmd = batch.cmd != nullptr ? batch.cmd : cmd;
    SDL_GPUTransferBuffer* transfer = tex_cache.tex_scale_transfer.Get();
    if (target_cmd != nullptr && transfer != nullptr)
    {
        if (const ScopedCopyPass copy(target_cmd); copy)
        {
            for (const PendingTextureUpload& upload : batch.uploads)
            {
                const SDL_GPUTextureTransferInfo src{transfer, upload.offset, upload.width,
                                                     upload.height};
                const SDL_GPUTextureRegion dst{upload.texture, 0, 0, 0, 0, 0, upload.width,
                                               upload.height,  1};
                SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
            }
        }
    }
    batch.uploads.clear();
    batch.cmd = nullptr;
}

void ReleaseTexScaleCache(bool /*gpu_already_idle*/)
{
    auto& gpu = ActiveGPU();
    gpu.tex_cache.upload_batch.uploads.clear();
    gpu.tex_cache.upload_batch.cmd = nullptr;
    decltype(gpu.tex_cache.tex_scale_cache){}.swap(gpu.tex_cache.tex_scale_cache);
    gpu.tex_cache.tex_scale_lru.Clear();
    gpu.tex_cache.tex_scale_cache_bytes = 0U;
    gpu.tex_cache.tex_scale_clock = 0U;
    ++gpu.tex_cache.tex_scale_generation;
    gpu.tex_cache.compute_src = {};
    gpu.tex_cache.compute_mid = {};
    gpu.tex_cache.compute_out = {};
    gpu.tex_cache.tex_scale_transfer.Reset();
    gpu.tex_cache.tex_scale_transfer_bytes = 0U;
    gpu.tex_cache.tex_scale_transfer_used = 0U;
    gpu.tex_cache.tex_scale_transfer_cycle = true;
    auto& cache = gpu.tex_cache;
    for (auto* scratch :
         {&cache.tex_scale_src_scratch, &cache.tex_scale_mid_scratch, &cache.tex_scale_dst_scratch,
          &cache.tex_scale_normal_scratch, &cache.tex_scale_orm_scratch})
    {
        std::vector<std::uint32_t>{}.swap(*scratch);
    }
    gpu.ReleasePageTextures();
    gpu.tex_cache.sprite_ext_cache.clear();
    gpu.batch.batch_tex_runs.clear();
    gpu.batch.batch_tex_runs.shrink_to_fit();
}

namespace
{

constexpr std::uint16_t kInvalidPageKey = 0xFFFFU;

// Batch pinning keeps the textures alive, but the dense cache can move its entries on insert
// or eviction. A run retains only the resolved GPU bindings.
struct ResolvedTexScale
{
    SDL_GPUTexture* tex = nullptr;
    SDL_GPUTexture* normal_tex = nullptr;
    SDL_GPUTexture* orm_tex = nullptr;
    std::span<const std::uint32_t> emission{};
    bool generated = false;
};

struct PrevRunState
{
    std::uint16_t page = kInvalidPageKey;
    std::uint16_t clut = 0U;
    std::uint32_t twin = 0U;
    ResolvedTexScale textures{};
    SDL_Rect rect{0, 0, 0, 0};
    bool isolated = false;
    std::uint16_t item_key = 0U;
    psx::HiddenSlots hidden{};
    psx::SpriteFade fade{};
};

bool MatchesPrevRun(const GPUVertex& v, std::uint16_t page_key, const SDL_Rect& isolated,
                    const PrevRunState& prev) noexcept
{
    if (prev.textures.tex == nullptr || page_key != prev.page || v.clut != prev.clut ||
        v.twin != prev.twin || v.hidden != prev.hidden)
    {
        return false;
    }
    if (prev.isolated || isolated.w > 0)
    {
        return prev.isolated && SDL_RectsEqual(&isolated, &prev.rect);
    }
    return v.twin != kDefaultTwin ||
           (v.u_min >= prev.rect.x && v.v_min >= prev.rect.y &&
            v.u_max < (prev.rect.x + prev.rect.w) && v.v_max < (prev.rect.y + prev.rect.h));
}

void AppendBatchTexRun(std::size_t index_start, const ResolvedTexScale& textures,
                       const SDL_Rect& rect, int run_scale, PsxBlendMode blend)
{
    const auto& [tex, normal_tex, orm_tex, authored, generated] = textures;
    auto& runs = ActiveGPU().batch.batch_tex_runs;
    if (!runs.empty())
    {
        BatchTexRun& last = runs.back();
        if (last.blend == blend && last.tex == tex && last.normal_tex == normal_tex &&
            last.orm_tex == orm_tex && last.emission.data() == authored.data() &&
            last.generated == generated && last.scale == run_scale &&
            SDL_RectsEqual(&last.texel_rect, &rect))
        {
            last.index_count += static_cast<std::uint32_t>(kTriIndices);
            return;
        }
    }
    runs.push_back(BatchTexRun{
        static_cast<std::uint32_t>(index_start),
        static_cast<std::uint32_t>(kTriIndices),
        tex,
        normal_tex,
        orm_tex,
        rect,
        run_scale,
        blend,
        authored,
        generated,
    });
}

// Light tags share the vertex alpha lane. The fragment shader's 0.75
// threshold includes opaque actor heights and excludes additive FX tags.
constexpr bool SmartSurface(const GPUVertex& v) noexcept
{
    constexpr auto kOpaqueThreshold = 192U;
    return v.a >= kOpaqueThreshold || v.a == kLightGlassAlpha;
}

bool TexturePolicyApplies(TexturePolicy policy, const GPUVertex& v, bool overlay,
                          bool details) noexcept
{
    const bool is_poly = (v.tpage & kTpagePolygonBit) != 0U;
    const bool is_sprite_quad = (v.tpage & kTpageSpriteQuadBit) != 0U;
    if (policy == TexturePolicy::Smart)
    {
        constexpr std::uint16_t kPageIdxMask = 0x1FU;
        constexpr std::uint16_t kFontPageIdx = 0x0FU;
        const bool is_font_page = (v.tpage & kPageIdxMask) == kFontPageIdx;
        return is_poly && !is_sprite_quad && !is_font_page && !overlay &&
               (!details || SmartSurface(v));
    }
    const bool polygon = is_poly && !(details && is_sprite_quad);
    return policy == TexturePolicy::All || (policy == TexturePolicy::PolysOnly && polygon) ||
           (policy == TexturePolicy::SpritesOnly && !polygon);
}

} // namespace

void SetTextureUpscaler(DecodePsxFn decode_fn, ResolveUpscalerFn resolve_fn) noexcept
{
    auto& gpu = ActiveGPU();
    gpu.decode_psx_fn = decode_fn;
    gpu.resolve_upscaler_fn = resolve_fn;
}

constexpr std::size_t kRunLruSlots = 8U;

ResolvedTexScale ResolveRunWithLru(const GPUVertex& v, std::uint64_t pinned_clock,
                                   std::array<PrevRunState, kRunLruSlots>& lru,
                                   std::size_t& next_slot, SDL_Rect& out_rect,
                                   std::uint16_t item_key, const psx::SpriteFade& fade)
{
    const auto page_key = static_cast<std::uint16_t>(v.tpage & kTpagePageMask);
    const auto isolated = IsolatedSpriteRect(v);
    for (std::size_t idx = 0U; idx < lru.size(); ++idx)
    {
        if (item_key == lru[idx].item_key && fade == lru[idx].fade &&
            MatchesPrevRun(v, page_key, isolated, lru[idx]))
        {
            out_rect = lru[idx].rect;
            if (idx != 0U)
            {
                std::swap(lru[0], lru[idx]);
            }
            ++ActiveGPU().tex_cache.tex_scale_hits;
            return lru[0].textures;
        }
    }
    const auto* entry = ResolveUpscaledTexture(v, isolated, pinned_clock, out_rect, item_key, fade);
    if (entry == nullptr)
    {
        return {};
    }
    const ResolvedTexScale textures{entry->texture.Get(), entry->normal_tex.Get(),
                                    entry->orm_tex.Get(), entry->emission,
                                    entry->generated && isolated.w > 0};
    lru[next_slot] = {page_key,       v.clut,   v.twin,   textures, out_rect,
                      isolated.w > 0, item_key, v.hidden, fade};
    next_slot = (next_slot + 1U) % lru.size();
    return textures;
}

bool SameTriangleTexState(const GPUVertex& a, const GPUVertex& b) noexcept
{
    return a.tpage == b.tpage && a.clut == b.clut && a.twin == b.twin && a.hidden == b.hidden &&
           a.u_min == b.u_min && a.v_min == b.v_min && a.u_max == b.u_max && a.v_max == b.v_max &&
           SmartSurface(a) == SmartSurface(b);
}

namespace
{
// A sprite can cross a page boundary or use a mirrored donor rectangle.
// Reconstruct in pose space so the scaler sees the same neighbours as the player.
using SpriteQuadView = std::span<const GPUVertex, kQuadVertices>;

struct PoseLayout
{
    SDL_Rect bounds{};
    SDL_Rect source{};
    std::uint64_t layout = core::hash::kFnv1a64OffsetBasis;
};

bool SameBrush(const GPUVertex& v, const GPUVertex& first) noexcept
{
    return v.clut == first.clut && v.hidden == first.hidden &&
           ((v.tpage ^ first.tpage) & (kTwoBitMask << kBppShift)) == 0 && v.r == first.r &&
           v.g == first.g && v.b == first.b;
}

bool IsUnitCell(SpriteQuadView q, const SDL_Rect& cell) noexcept
{
    return cell.w && q[1].y == q[0].y && q[2].x == q[0].x && q[3].x == q[1].x && q[3].y == q[2].y &&
           std::abs(q[1].x - q[0].x) == cell.w && std::abs(q[2].y - q[0].y) == cell.h;
}

bool DescribePose(std::span<const GPUVertex> vertices, PoseLayout& out) noexcept
{
    const auto& first = vertices.front();
    for (std::size_t i = 0; i < vertices.size(); i += kQuadVertices)
    {
        const auto quad = vertices.subspan(i).first<kQuadVertices>();
        const auto& a = quad.front();
        const auto cell = IsolatedSpriteRect(a);
        if (!SameBrush(a, first) || !IsUnitCell(quad, cell))
        {
            return false;
        }
        const int dx = quad[1].x - a.x;
        const int dy = quad[2].y - a.y;
        SampledPageSpec spec{};
        if (!BuildSampledPageSpec(a, cell, spec) || !AreShadowTilesValid(spec.need_vram))
        {
            return false;
        }
        const int x = std::min(a.x, quad[1].x);
        const int y = std::min(a.y, quad[2].y);
        out.bounds = UnionRect(out.bounds, {x, y, cell.w, cell.h});
        out.source = UnionRect(out.source, spec.need_vram);
        const std::array<std::uint16_t, 4> mapping{
            static_cast<std::uint16_t>(x - first.x), static_cast<std::uint16_t>(y - first.y),
            static_cast<std::uint16_t>(spec.page_x * spec.texels_per_word + cell.x),
            static_cast<std::uint16_t>(spec.page_y + cell.y)};
        const auto w = (quad[1].u < a.u) ? -dx : dx;
        const auto h = (quad[2].v < a.v) ? -dy : dy;
        const std::array<std::int16_t, 2> size{static_cast<std::int16_t>(w),
                                               static_cast<std::int16_t>(h)};
        out.layout =
            (out.layout ^ std::bit_cast<std::uint64_t>(mapping)) * core::hash::kFnv1a64Prime;
        out.layout = (out.layout ^ std::bit_cast<std::uint32_t>(size)) * core::hash::kFnv1a64Prime;
    }
    return true;
}

struct PoseCanvas
{
    SDL_Rect bounds;
    std::span<std::uint32_t> pixels;
    std::span<const std::uint32_t> palette;
    std::span<const std::uint16_t> page;
};

template <unsigned Bits> unsigned PaletteIndex(const std::uint16_t* row, unsigned u) noexcept
{
    if constexpr (Bits == 8U && std::endian::native == std::endian::little)
    {
        return reinterpret_cast<const std::uint8_t*>(row)[u];
    }
    constexpr auto kPixels = 16U / Bits;
    constexpr auto kMask = (1U << Bits) - 1U;
    return (row[u / kPixels] >> ((u % kPixels) * Bits)) & kMask;
}

template <unsigned Bits>
void PaintCell(const PoseCanvas& canvas, SpriteQuadView quad, const SDL_Rect& cell)
{
    const auto& a = quad.front();
    const int left = std::min(a.x, quad[1].x) - canvas.bounds.x;
    const int top = std::min(a.y, quad[2].y) - canvas.bounds.y;
    const bool flip_x = (quad[1].u < a.u) != (quad[1].x < a.x);
    const bool flip_y = (quad[2].v < a.v) != (quad[2].y < a.y);
    for (int y = 0; y < cell.h; ++y)
    {
        const int v = cell.y + (flip_y ? cell.h - y - 1 : y);
        const auto* row = canvas.page.data() + v * kVRAMWidth;
        auto* dst = canvas.pixels.data() + (top + y) * canvas.bounds.w + left;
        for (int x = 0; x < cell.w; ++x)
        {
            const unsigned u = static_cast<unsigned>(cell.x + (flip_x ? cell.w - x - 1 : x));
            const auto ink = canvas.palette[PaletteIndex<Bits>(row, u)];
            if (ink)
            {
                dst[x] = ink;
            }
        }
    }
}

void PaintPose(GPUContext& gpu, const SDL_Rect& bounds, std::span<const GPUVertex> vertices,
               int bpp)
{
    const auto& first = vertices.front();
    auto palette = SpritePalette(first.clut, bpp == 0 ? kClut4Count : kClut8Count);
    if (!first.hidden.Empty())
    {
        for (unsigned index = 0; index < palette.size(); ++index)
        {
            if (first.hidden.Contains(index))
            {
                palette[index] = 0;
            }
        }
    }
    auto& pixels = gpu.tex_cache.tex_scale_src_scratch;
    pixels.assign(static_cast<std::size_t>(bounds.w) * static_cast<std::size_t>(bounds.h), 0U);
    for (std::size_t i = 0; i < vertices.size(); i += kQuadVertices)
    {
        const auto quad = vertices.subspan(i).first<kQuadVertices>();
        const auto cell = IsolatedSpriteRect(quad.front());
        SampledPageSpec page{};
        BuildSampledPageSpec(quad.front(), cell, page);
        const auto start = static_cast<std::size_t>(page.page_y * kVRAMWidth + page.page_x);
        const PoseCanvas canvas{bounds, pixels, palette,
                                std::span(gpu.targets.rgb24_shadow).subspan(start)};
        if (page.bpp == 0)
        {
            PaintCell<4>(canvas, quad, cell);
        }
        else
        {
            PaintCell<8>(canvas, quad, cell);
        }
    }
}

void MapPose(GPUContext& gpu, std::size_t first, std::span<GPUVertex> vertices,
             const SDL_Rect& canvas)
{
    auto& motion = gpu.motion_state.motion;
    const bool midpoint = motion.rendering && motion.vertices.size() >= first + vertices.size();
    for (auto& vertex : vertices)
    {
        vertex.pose_u = static_cast<std::int16_t>(vertex.x - canvas.x);
        vertex.pose_v = static_cast<std::int16_t>(vertex.y - canvas.y);
        if (midpoint)
        {
            auto& replay = motion.vertices[first++];
            replay.pose_u = vertex.pose_u;
            replay.pose_v = vertex.pose_v;
        }
    }
}

bool AppendPoseRun(const BatchDrawRun& run, std::uint64_t pinned_clock)
{
    auto& gpu = ActiveGPU();
    auto& batch = gpu.batch;
    if (!run.sprite.owner || run.index_count <= kQuadIndices || run.blend != PsxBlendMode::Opaque ||
        !gpu.targets.rgb24_shadow_valid || gpu.targets.rgb24_shadow.size() != kVRAMPixels ||
        (gpu.textures && gpu.present.texture_scale == kScale4x &&
         gpu.textures->NeedsCellTextures()))
    {
        return false;
    }
    const auto first = batch.indices[run.first_index];
    auto vertices =
        std::span(batch.vertices).subspan(first, run.index_count / kQuadIndices * kQuadVertices);
    PoseLayout pose;
    const auto& v = vertices.front();
    const int bpp = (v.tpage >> kBppShift) & kTwoBitMask;
    const int scale = gpu.present.texture_scale;
    const auto max_side = static_cast<int>(EffectiveMaxTextureDim()) / scale;
    const auto& bounds = pose.bounds;
    std::uint64_t clut{};
    if (bpp >= 2 || gpu.overrides.Covers(v.tpage) || !DescribePose(vertices, pose) ||
        bounds.w > max_side || bounds.h > max_side || !ComputeClutHash(bpp, v.clut, clut))
    {
        return false;
    }
    const TexScaleKey key{
        .tex_hash = CachedShadowHash(pose.source) ^ pose.layout,
        .clut_hash = clut,
        .tex_w = static_cast<std::uint16_t>(bounds.w),
        .tex_h = static_cast<std::uint16_t>(bounds.h),
        .bpp = static_cast<std::uint8_t>(bpp),
        .scale = static_cast<std::uint8_t>(scale),
        .algo = static_cast<std::uint8_t>(TextureScaleAlgo::Mmpx),
        .hidden = v.hidden,
        .pose = true,
    };
    const SDL_Rect canvas{0, 0, bounds.w, bounds.h};
    const auto* entry = TouchScaledTexture(gpu, key);
    if (!entry)
    {
        PaintPose(gpu, bounds, vertices, bpp);
        entry = BuildUpscaledEntry({}, vertices.front(), canvas, key, pinned_clock);
    }
    if (!entry)
    {
        return false;
    }
    MapPose(gpu, first, vertices, bounds);
    batch.batch_tex_runs.push_back({.first_index = run.first_index,
                                    .index_count = run.index_count,
                                    .tex = entry->texture.Get(),
                                    .texel_rect = canvas,
                                    .scale = scale,
                                    .blend = run.blend,
                                    .generated = true,
                                    .pose = true});
    return true;
}

} // namespace

void AppendDrawRunTexScales(const BatchDrawRun& draw_run, std::uint64_t pinned_clock,
                            std::array<PrevRunState, kRunLruSlots>& lru, std::size_t& next_slot)
{
    auto& gpu = ActiveGPU();
    if (draw_run.sprite.id != 0U && gpu.textures != nullptr)
    {
        const std::uint64_t rev = gpu.textures->SpriteExtensionRevision();
        if (rev != gpu.tex_cache.sprite_ext_revision)
        {
            gpu.tex_cache.sprite_ext_cache.clear();
            gpu.tex_cache.sprite_ext_revision = rev;
        }
        const bool use_4x = ActiveRenderScale() > 1U || gpu.present.texture_scale > 1;
        auto parent = gpu.batch.vertices[gpu.batch.indices[draw_run.first_index]];
        const int bpp = (parent.tpage >> kBppShift) & kTwoBitMask;
        SpriteExtCacheKey ext_key{.id = draw_run.sprite.id, .use_4x = use_4x};
        if (!draw_run.sprite.indexed && bpp < 2)
        {
            ext_key.fade = draw_run.sprite.fade;
        }
        const bool use_palette = draw_run.sprite.indexed || ext_key.fade.count != 0;
        if (use_palette)
        {
            const bool valid =
                bpp < 2 && ComputeClutHash(bpp, parent.clut, ext_key.palette) &&
                (!ext_key.fade.count ||
                 ComputeClutHash(bpp, ext_key.fade.source_clut, ext_key.source_palette));
            if (!valid)
            {
                if (draw_run.sprite.indexed)
                {
                    return;
                }
                // A missing VRAM copy must not make an RGBA layer disappear.
                ext_key.fade.source_clut = 0;
                ext_key.palette = 0;
            }
            ext_key.hidden = parent.hidden;
        }
        auto it = gpu.tex_cache.sprite_ext_cache.find(ext_key);
        if (it == gpu.tex_cache.sprite_ext_cache.end())
        {
            SpriteExtCacheEntry entry{};
            const auto fits = [](const SpriteExtensionImage& img)
            {
                return std::cmp_less_equal(std::max(img.width, img.height),
                                           EffectiveMaxTextureDim()) &&
                       img.rgba.size() <= UINT32_MAX / sizeof(std::uint32_t);
            };
            auto img = gpu.textures->DecodeSpriteExtension(draw_run.sprite.id, use_4x);
            if (img && !fits(*img) && img->scale == kScale4x)
            {
                img = gpu.textures->DecodeSpriteExtension(draw_run.sprite.id, false);
            }
            if (img && fits(*img))
            {
                if (use_palette)
                {
                    ApplySpritePalette(img->rgba, parent, bpp, ext_key.fade);
                }
                entry.texture =
                    CreateAndUploadUpscaledTexture(static_cast<unsigned>(img->width),
                                                   static_cast<unsigned>(img->height), img->rgba);
                entry.tex_scale = img->scale;
                entry.logical_w = img->width / img->scale;
                entry.logical_h = img->height / img->scale;
            }
            it = gpu.tex_cache.sprite_ext_cache.emplace(ext_key, std::move(entry)).first;
        }
        const auto& ext = it->second;
        if (ext.texture)
        {
            const auto& cell = draw_run.sprite.parent;
            parent.tpage &= kTpageMask;
            parent.u_min = cell.u;
            parent.v_min = cell.v;
            parent.u_max = static_cast<std::int16_t>(cell.u + cell.w - 1);
            parent.v_max = static_cast<std::int16_t>(cell.v + cell.h - 1);
            SDL_Rect rect{};
            ResolvedTexScale maps{};
            if (gpu.present.texture_scale > 1)
            {
                maps = ResolveRunWithLru(parent, pinned_clock, lru, next_slot, rect,
                                         draw_run.item_key, draw_run.sprite.fade);
            }
            gpu.batch.batch_tex_runs.push_back(
                {.first_index = draw_run.first_index,
                 .index_count = draw_run.index_count,
                 .tex = ext.texture.Get(),
                 .normal_tex = maps.normal_tex,
                 .orm_tex = maps.orm_tex,
                 .texel_rect = {0, 0, ext.logical_w, ext.logical_h},
                 .scale = ext.tex_scale,
                 .blend = draw_run.blend,
                 .sprite = true,
                 .parent_emission = maps.emission.empty() ? nullptr : maps.tex});
        }
        return;
    }
    const bool overlay = gpu.present.scene_layer == psx::SceneLayer::Overlay;
    const TexturePolicy policy = gpu.present.texture_policy;
    const bool details = gpu.present.light_controls.diorama_details ||
                         (policy != TexturePolicy::Smart && !overlay && psx::PrecisionEnabled());
    const int tex_scale = gpu.present.texture_scale;
    auto& runs = gpu.batch.batch_tex_runs;
    const std::size_t end = static_cast<std::size_t>(draw_run.first_index) + draw_run.index_count;
    const GPUVertex* prev_v = nullptr;
    for (std::size_t i = draw_run.first_index; i + kTriIndices <= end; i += kTriIndices)
    {
        const GPUVertex& v = gpu.batch.vertices[gpu.batch.indices[i]];
        if (prev_v != nullptr && !runs.empty() && SameTriangleTexState(v, *prev_v))
        {
            runs.back().index_count += static_cast<std::uint32_t>(kTriIndices);
            continue;
        }
        prev_v = &v;
        if (const auto* layer = gpu.overrides.Resolve(v))
        {
            const auto& r = layer->image.region;
            AppendBatchTexRun(i, {.tex = layer->texture.Get()}, {r.x, r.y, r.width, r.height},
                              std::max(2, layer->image.scale), draw_run.blend);
            continue;
        }
        ResolvedTexScale textures{};
        SDL_Rect rect{0, 0, 0, 0};
        if (tex_scale > 1 && (v.tpage & kTpageNoTextureBit) == 0U &&
            TexturePolicyApplies(policy, v, overlay, details))
        {
            textures = ResolveRunWithLru(v, pinned_clock, lru, next_slot, rect, draw_run.item_key,
                                         draw_run.sprite.fade);
        }
        AppendBatchTexRun(i, textures, rect, textures.tex ? tex_scale : 0, draw_run.blend);
    }
}

void PrepareBatchTexScaleRuns()
{
    auto& gpu = ActiveGPU();
    gpu.batch.batch_tex_runs.clear();
    // Palette cycles may create many distinct variants. Release only between batches,
    // when no pending texture run still borrows a handle.
    if (gpu.tex_cache.sprite_ext_cache.size() > kClut8Count &&
        gpu.motion_state.motion.fractional.tex_runs.empty())
    {
        gpu.tex_cache.sprite_ext_cache.clear();
    }
    const std::uint64_t pinned_clock = gpu.tex_cache.tex_scale_clock;
    std::array<PrevRunState, kRunLruSlots> lru{};
    std::size_t next_slot = 0U;
    for (const BatchDrawRun& draw_run : gpu.batch.batch_runs)
    {
        if (!AppendPoseRun(draw_run, pinned_clock))
        {
            AppendDrawRunTexScales(draw_run, pinned_clock, lru, next_slot);
        }
    }
    FlushTextureUploadBatch();
}

bool UploadMoviePixels(SDL_GPUTexture* texture, const MovieFrame& frame)
{
    const auto bytes = static_cast<Uint32>(frame.pixels.size_bytes());
    if (!EnsureTexScaleTransfer(bytes))
    {
        return false;
    }
    const auto cmd = AcquireCmd();
    if (cmd == nullptr ||
        !UploadPixelsToTexture(cmd, texture, frame.width, frame.height, frame.pixels))
    {
        return false;
    }
    FlushTextureUploadBatch(cmd);
    return true;
}
} // namespace platform::gfx::detail
