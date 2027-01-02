#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/hash.h"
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
#include <tuple>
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
    return static_cast<std::size_t>(
        h ^ k.source_palette ^ (static_cast<std::uint64_t>(k.area) << kMixShift) ^ k.material_tag);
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
constexpr int kPageMask = kPageTexels - 1;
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
    out.page_y = static_cast<int>((v.tpage >> kPageYShift) & 1U) * kPageTexels;
    out.texels_per_word = TexelsPerWord(out.bpp);
    const int page_words_w = kPageTexels / out.texels_per_word;
    if (out.page_x + page_words_w > kVRAMWidth)
    {
        return false;
    }
    out.page_vram = {out.page_x, out.page_y, page_words_w, kPageTexels};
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

void EvictScaledTexture(GPUTexScaleCache& cache, decltype(cache.tex_scale_cache)::iterator victim)
{
    cache.tex_scale_cache_bytes -= victim->second.bytes;
    cache.tex_scale_lru.Erase(victim->second.lru_slot);
    cache.tex_scale_cache.erase(victim);
    ++cache.stats.evictions;
    ++cache.tex_scale_generation;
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
        EvictScaledTexture(cache, victim);
    }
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

struct ReplacementResult
{
    GPUTextureHandle albedo;
    GPUTextureHandle normal;
    GPUTextureHandle orm;
    std::vector<std::uint32_t> emission;
    bool generated = false;
    PendingTextureUpdate pending;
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

// A fade changes RGB and STP. The low seven alpha bits belong to the material.
constexpr std::uint32_t FadePaletteSample(std::uint32_t pixel, std::uint32_t live,
                                          bool authored) noexcept
{
    constexpr std::uint32_t kEmission = 0x7F000000U;
    return authored && live ? (pixel & kEmission) | (live & ~kEmission) : live;
}

static_assert(FadePaletteSample(0x3D0000FFU, 0xFF0000F7U, true) == 0xBD0000F7U);
static_assert(FadePaletteSample(0xBD0000FFU, 0x000000F7U, true) == 0x3D0000F7U);
static_assert(FadePaletteSample(0xBD0000FFU, 0U, true) == 0U);

constexpr unsigned PaletteRgb555(std::uint32_t pixel) noexcept
{
    constexpr unsigned kGreen = 5U;
    constexpr unsigned kBlue = 10U;
    // Exact round(c * 31 / 255). The numerator fits in 16 bits, so red and
    // blue can share one multiply without a carry crossing the lanes.
    constexpr unsigned kMultiplier = 249U;
    constexpr unsigned kBias = 1014U;
    constexpr unsigned kFractionBits = 11U;
    constexpr unsigned kPair = (1U << kHalfWordShift) | 1U;
    const auto rb = ((pixel & (kByteMask * kPair)) * kMultiplier + kBias * kPair) >> kFractionBits;
    const auto g = (((pixel >> kByteShift) & kByteMask) * kMultiplier + kBias) >> kFractionBits;
    return (rb & kChannel5Max) | (g << kGreen) | ((rb >> kHalfWordShift) << kBlue);
}

void ApplySpritePalette(std::span<std::uint32_t> pixels, const GPUVertex& vertex, int bpp,
                        const psx::SpriteFade& fade, bool authored = false)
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
    std::array<std::uint8_t, 1U << 15U> slots{};
    for (unsigned i = 1; i < std::min<unsigned>(fade.count, static_cast<unsigned>(count)); ++i)
    {
        if (original[i])
        {
            slots[PaletteRgb555(original[i])] = static_cast<std::uint8_t>(i);
        }
    }
    std::array<int, std::tuple_size_v<decltype(fade.offset)>> offsets;
    std::ranges::transform(fade.offset, offsets.begin(), [](int value)
                           { return value * static_cast<int>(kByteMask) / kChannel5Max; });
    for (auto& pixel : pixels)
    {
        if (!pixel)
        {
            continue;
        }
        if (const auto slot = slots[PaletteRgb555(pixel)])
        {
            pixel =
                vertex.hidden.Contains(slot) ? 0U : FadePaletteSample(pixel, live[slot], authored);
            continue;
        }
        auto tinted = pixel & (kByteMask << kTopByteShift);
        for (unsigned c = 0; c < offsets.size(); ++c)
        {
            const auto shift = c * kByteShift;
            const int value = static_cast<int>((pixel >> shift) & kByteMask);
            tinted |= static_cast<std::uint32_t>(std::clamp(value + offsets[c], 0, 255)) << shift;
        }
        pixel = tinted;
    }
}

std::uint64_t NormalMapBytes(unsigned w, unsigned h) noexcept
{
    std::uint64_t texels = 0;
    for (; w || h; w >>= 1, h >>= 1)
    {
        texels += static_cast<std::uint64_t>(std::max(w, 1U)) * std::max(h, 1U);
    }
    return texels * sizeof(std::uint32_t);
}

std::string_view SurfaceName(std::uint8_t tag) noexcept
{
    switch (tag)
    {
    case 0:
        return {};
    case kOpaqueAlpha:
        return "ground";
    case kLightLampAlpha:
        return "lamp";
    case kLightRaisedAlpha:
        return "raised";
    case kLightGlassAlpha:
        return "glass";
    case kLightOpaqueEffectAlpha:
        return "effect";
    default:
        return tag >= kLightUnanchoredActor ? "actor" : "effect";
    }
}

struct ReplacementChannels
{
    bool has_normal = false;
    bool has_orm = false;
    bool companion_only = false;
    bool authored = false;
    PendingTextureUpdate pending;
};

bool ResolvePixels(GPUContext& gpu, const SDL_Rect& rect, const SampledPageSpec& spec,
                   const GPUVertex& v, const TexScaleKey& key, ReplacementChannels& channels)
{
    gpu.tex_cache.tex_scale_normal_scratch.clear();
    gpu.tex_cache.tex_scale_orm_scratch.clear();
    const auto clut = key.fade.count ? key.fade.source_clut : v.clut;
    const auto palette_count = spec.bpp < 2 && gpu.textures->Features().indexed
                                   ? (spec.bpp == 0 ? kClut4Count : kClut8Count)
                                   : 0;
    std::array<std::uint32_t, kClut8Count> palette;
    if (palette_count)
    {
        palette = SpritePalette(clut, palette_count);
    }
    const platform::gfx::TextureSourceInfo info{
        .page_x = spec.page_x,
        .page_y = spec.page_y,
        .bpp = spec.bpp,
        .clut = clut,
        .authored_brightmap = &channels.authored,
        .item_key = key.item_key,
        .raw_vram_hash = key.tex_hash,
        .normal_rgba = &gpu.tex_cache.tex_scale_normal_scratch,
        .orm_rgba = &gpu.tex_cache.tex_scale_orm_scratch,
        .has_normal = &channels.has_normal,
        .has_orm = &channels.has_orm,
        .companion_only = &channels.companion_only,
        .pending = &channels.pending,
        .indices = gpu.tex_cache.tex_scale_slot_scratch,
        .palette = std::span(palette).first(static_cast<std::size_t>(palette_count)),
        .area = key.area,
        .surface = SurfaceName(key.material_tag),
        .width = rect.w,
        .height = rect.h,
    };
    return gpu.textures->Resolve(rect.w, rect.h, info, gpu.tex_cache.tex_scale_src_scratch,
                                 gpu.tex_cache.tex_scale_dst_scratch);
}

std::vector<std::uint32_t> NativeEmission(std::span<const std::uint32_t> pixels, unsigned width,
                                          unsigned height)
{
    std::vector<std::uint32_t> samples;
    samples.reserve(pixels.size() / (kScale4x * kScale4x));
    for (unsigned y = kScale4x / 2; y < height; y += kScale4x)
    {
        for (unsigned x = kScale4x / 2; x < width; x += kScale4x)
        {
            samples.push_back(pixels[y * width + x]);
        }
    }
    return samples;
}

ReplacementResult ReplacementTexture(GPUContext& gpu, const SDL_Rect& rect, std::size_t dst_pixels,
                                     const SampledPageSpec& spec, const GPUVertex& v,
                                     const TexScaleKey& key)
{
    ReplacementResult out{};
    if (key.scale != kScale4x || !gpu.textures || !gpu.textures->NeedsCellTextures())
    {
        return out;
    }

    gpu.tex_cache.tex_scale_dst_scratch.resize(dst_pixels);
    ReplacementChannels channels;
    const bool resolved = ResolvePixels(gpu, rect, spec, v, key, channels);
    out.pending = std::move(channels.pending);
    if (!resolved)
    {
        return out;
    }
    if (key.fade.count)
    {
        ApplySpritePalette(gpu.tex_cache.tex_scale_dst_scratch, v, spec.bpp, key.fade,
                           channels.authored);
    }
    const auto up_w = static_cast<unsigned>(rect.w * kScale4x);
    const auto up_h = static_cast<unsigned>(rect.h * kScale4x);
    if (!channels.companion_only || channels.authored)
    {
        out.albedo =
            CreateAndUploadUpscaledTexture(up_w, up_h, gpu.tex_cache.tex_scale_dst_scratch);
        if (!out.albedo)
        {
            return {};
        }
    }
    if (channels.authored)
    {
        out.emission = NativeEmission(gpu.tex_cache.tex_scale_dst_scratch, up_w, up_h);
    }
    if (channels.has_normal && gpu.tex_cache.tex_scale_normal_scratch.size() == dst_pixels)
    {
        out.normal = CreateAndUploadUpscaledTexture(
            up_w, up_h, gpu.tex_cache.tex_scale_normal_scratch, TextureLevels::Full);
    }
    if (channels.has_orm && gpu.tex_cache.tex_scale_orm_scratch.size() == dst_pixels)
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
                           lru_slot, std::move(textures.emission), textures.generated, key.scale,
                           std::move(textures.pending)});
    gpu.tex_cache.tex_scale_cache_bytes += entry_bytes;
    return &entry.first->second;
}

bool CanBuildUpscaledMiss(const GPUContext& gpu) noexcept
{
    // Paused replay consumes one notification for every completed material.
    // There may be no subsequent draw to finish the replacements.
    return gpu.res.headless_mode || !gpu.res.window_claim || gpu.motion_state.replaying ||
           gpu.tex_cache.tex_scale_frame_misses < gpu.res.policy.texture_misses;
}

// Clear the hidden entries before scaling, so their color cannot bleed into the enlarged edges.
void ResolveIndexedTexels(const SampledPageSpec& spec, const SDL_Rect& rect,
                          psx::HiddenSlots hidden, std::span<const std::uint16_t> vram,
                          std::span<std::uint32_t> pixels)
{
    auto& gpu = ActiveGPU();
    auto& slots = gpu.tex_cache.tex_scale_slot_scratch;
    slots.clear();
    const bool indexed = gpu.textures && gpu.textures->Features().indexed;
    if ((!indexed && hidden.Empty()) || spec.texels_per_word <= 1 || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    if (vram.size() < static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight ||
        pixels.size() < static_cast<std::size_t>(rect.h) * static_cast<std::size_t>(rect.w))
    {
        return;
    }
    constexpr int kWordBits = 16;
    if (indexed)
    {
        slots.resize(pixels.size());
    }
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
            const auto slot = (word >> shift) & mask;
            if (indexed)
            {
                slots[static_cast<std::size_t>(row) * static_cast<std::size_t>(rect.w) +
                      static_cast<std::size_t>(col)] = static_cast<std::uint8_t>(slot);
            }
            if (hidden.Contains(slot))
            {
                out[static_cast<std::size_t>(col)] = 0U;
            }
        }
    }
}

void DecodeSource(GPUContext& gpu, const SampledPageSpec& spec, const SDL_Rect& rect,
                  std::uint16_t clut, psx::HiddenSlots hidden)
{
    auto& pixels = gpu.tex_cache.tex_scale_src_scratch;
    pixels.resize(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h));
    gpu.decode_psx_fn(gpu.targets.rgb24_shadow, spec.page_x, spec.page_y, spec.bpp, clut, rect.x,
                      rect.y, rect.w, rect.h, pixels);
    ResolveIndexedTexels(spec, rect, hidden, gpu.targets.rgb24_shadow, pixels);
}

ReplacementResult BuildUpscaledTexture(GPUContext& gpu, const ITextureUpscaler& upscaler,
                                       const SampledPageSpec& spec, const GPUVertex& v,
                                       const SDL_Rect& texel_rect, const TexScaleKey& key,
                                       const TexWindowParams& twin_params, std::size_t dst_pixels)
{
    ReplacementResult rep;
    if (!key.pose)
    {
        // A temporary fade must not change the replacement key.
        DecodeSource(gpu, spec, texel_rect, key.fade.count ? key.fade.source_clut : v.clut,
                     key.hidden);
        rep = ReplacementTexture(gpu, texel_rect, dst_pixels, spec, v, key);
        if (rep.albedo)
        {
            return rep;
        }
        if (key.fade.count)
        {
            DecodeSource(gpu, spec, texel_rect, v.clut, key.hidden);
        }
    }
    rep.generated = true;
    rep.albedo = GenerateUpscaledTexture(upscaler, twin_params, texel_rect, key.scale);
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
    ++gpu.tex_cache.tex_scale_frame_misses;
    ++gpu.tex_cache.stats.misses;
    const std::uint64_t t0 = SDL_GetPerformanceCounter();
    const auto src_pixels =
        static_cast<std::size_t>(texel_rect.w) * static_cast<std::size_t>(texel_rect.h);
    const auto scale_u = static_cast<std::size_t>(key.scale);
    const std::size_t dst_pixels = src_pixels * scale_u * scale_u;
    const TexWindowParams twin_params = BuildTexWindowParams(spec, v, texel_rect);

    const auto base_bytes = static_cast<std::uint64_t>(dst_pixels) * sizeof(std::uint32_t);
    auto rep =
        BuildUpscaledTexture(gpu, *upscaler, spec, v, texel_rect, key, twin_params, dst_pixels);
    const std::uint64_t t1 = SDL_GetPerformanceCounter();
    if (gpu.present.perf_freq > 0U)
    {
        gpu.tex_cache.stats.upload_us += static_cast<double>(t1 - t0) * kMicrosPerSecond /
                                         static_cast<double>(gpu.present.perf_freq);
    }
    const std::uint64_t entry_bytes =
        base_bytes * (rep.orm ? 2ULL : 1ULL) +
        (rep.normal ? NormalMapBytes(static_cast<unsigned>(texel_rect.w) * key.scale,
                                     static_cast<unsigned>(texel_rect.h) * key.scale)
                    : 0ULL) +
        rep.emission.capacity() * sizeof(std::uint32_t);
    auto& cache = gpu.tex_cache;
    if (rep.albedo && entry_bytes <= cache.tex_scale_budget_bytes)
    {
        EvictForBudget(entry_bytes, pinned_clock);
    }
    if (!rep.albedo || cache.tex_scale_cache_bytes + entry_bytes > cache.tex_scale_budget_bytes)
    {
        // Pending uploads borrow these handles until the copy pass has been recorded.
        FlushTextureUploadBatch();
        return nullptr;
    }
    return InsertCacheEntry(gpu, key, std::move(rep), entry_bytes);
}

const TexScaleEntry* TouchScaledTexture(GPUContext& gpu, const TexScaleKey& key,
                                        std::uint64_t pinned_clock)
{
    auto& cache = gpu.tex_cache;
    const auto it = cache.tex_scale_cache.find(key);
    if (it == cache.tex_scale_cache.end())
    {
        return nullptr;
    }
    // Runs already recorded in this batch still borrow the old handles.
    auto& update = it->second.pending;
    if (update && it->second.last_used <= pinned_clock &&
        update->pending.load(std::memory_order_acquire) == 0U)
    {
        if (!update->published.load(std::memory_order_relaxed))
        {
            update.reset();
        }
        else if (CanBuildUpscaledMiss(gpu))
        {
            EvictScaledTexture(cache, it);
            return nullptr;
        }
    }
    it->second.last_used = ++cache.tex_scale_clock;
    cache.tex_scale_lru.Touch(it->second.lru_slot);
    ++cache.stats.hits;
    return &it->second;
}

bool ResolveTextureKey(const GPUVertex& v, const SampledPageSpec& spec, const SDL_Rect& isolated,
                       SDL_Rect& out_texel_rect, TexScaleKey& key)
{
    auto& gpu = ActiveGPU();
    SDL_Rect region_vram{};
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    const bool anim_clut = isolated.w == 0 && IsClutAnimating(spec.bpp, v.clut);
    if (!ResolveRegionAndHash(spec, isolated.w > 0, anim_clut, region_vram, tex_hash) ||
        !ComputeClutHash(spec.bpp, v.clut, clut_hash))
    {
        return false;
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
    const auto fade = key.fade;
    const bool faded = fade.count && spec.bpp < 2 && gpu.textures &&
                       gpu.textures->NeedsCellTextures() &&
                       ComputeClutHash(spec.bpp, fade.source_clut, source_palette);
    const bool scoped = gpu.textures && gpu.textures->Features().scoped &&
                        gpu.present.scene_layer == psx::SceneLayer::World;
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    key = {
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
        .item_key = key.item_key,
        .hidden = v.hidden,
        .area = scoped ? gpu.present.pages[page].environment.area_id : std::uint16_t{},
        .material_tag = scoped ? v.a : std::uint8_t{},
    };
    return true;
}

bool MatchesMaterialKey(const GPUVertex& v, const SampledPageSpec& spec, const SDL_Rect& rect,
                        const TexScaleKey& key)
{
    auto& gpu = ActiveGPU();
    const auto clut = key.fade.count ? key.fade.source_clut : v.clut;
    std::uint64_t rgba_hash = 0;
    if (gpu.textures->Features().painted && gpu.decode_psx_fn)
    {
        DecodeSource(gpu, spec, rect, clut, key.hidden);
        const std::span<const std::uint32_t> pixels = gpu.tex_cache.tex_scale_src_scratch;
        rgba_hash = core::hash::Fnv1a64(core::hash::AsBytes(pixels));
    }
    return gpu.textures->MatchesMaterial({.page_x = spec.page_x,
                                          .page_y = spec.page_y,
                                          .bpp = spec.bpp,
                                          .clut = clut,
                                          .item_key = key.item_key,
                                          .raw_vram_hash = key.tex_hash,
                                          .area = key.area,
                                          .surface = SurfaceName(key.material_tag),
                                          .width = rect.w,
                                          .height = rect.h,
                                          .rgba_hash = rgba_hash});
}

const TexScaleEntry* ResolveUpscaledTexture(const GPUVertex& v, const SDL_Rect& isolated,
                                            std::uint64_t pinned_clock, SDL_Rect& out_texel_rect,
                                            const BatchDrawRun& run, bool material_only)
{
    auto& gpu = ActiveGPU();
    if (gpu.decode_psx_fn == nullptr || gpu.resolve_upscaler_fn == nullptr ||
        !gpu.targets.rgb24_shadow_valid || gpu.targets.rgb24_shadow.size() != kVRAMPixels)
    {
        return nullptr;
    }
    SampledPageSpec spec{};
    TexScaleKey key{.fade = run.sprite.fade, .item_key = run.item_key};
    if (!BuildSampledPageSpec(v, isolated, spec))
    {
        return nullptr;
    }
    material_only |= IsTexturePageStreaming(spec);
    if (material_only && (!gpu.textures || !gpu.textures->NeedsCellTextures() ||
                          (isolated.w > 0 && !run.item_key &&
                           !gpu.textures->MayOverrideSize(isolated.w, isolated.h))))
    {
        return nullptr;
    }
    if (!ResolveTextureKey(v, spec, isolated, out_texel_rect, key))
    {
        return nullptr;
    }
    // Pack texels have their own density. Generated surfaces retain the player's scale.
    if (material_only ||
        (key.scale != kScale4x && gpu.textures && gpu.textures->NeedsCellTextures()))
    {
        if (MatchesMaterialKey(v, spec, out_texel_rect, key))
        {
            key.scale = kScale4x;
        }
        else if (material_only)
        {
            return nullptr;
        }
    }
    if (const auto* cached = TouchScaledTexture(gpu, key, pinned_clock))
    {
        return cached;
    }
    return BuildUpscaledEntry(spec, v, out_texel_rect, key, pinned_clock);
}

} // namespace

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
    std::vector<std::uint8_t>{}.swap(cache.tex_scale_slot_scratch);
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
    int scale = 0;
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
    std::uint8_t tag = 0;
};

bool MatchesPrevRun(const GPUVertex& v, std::uint16_t page_key, const SDL_Rect& isolated,
                    const PrevRunState& prev) noexcept
{
    if (prev.textures.tex == nullptr || page_key != prev.page || v.clut != prev.clut ||
        v.a != prev.tag || v.twin != prev.twin || v.hidden != prev.hidden)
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
                       const SDL_Rect& rect, PsxBlendMode blend)
{
    const auto& [tex, normal_tex, orm_tex, authored, generated, run_scale] = textures;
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
                                   const BatchDrawRun& run, bool material_only = false)
{
    const auto item_key = run.item_key;
    const auto& fade = run.sprite.fade;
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
            ++ActiveGPU().tex_cache.stats.hits;
            return lru[0].textures;
        }
    }
    const auto* entry =
        ResolveUpscaledTexture(v, isolated, pinned_clock, out_rect, run, material_only);
    if (entry == nullptr)
    {
        return {};
    }
    const ResolvedTexScale textures{entry->texture.Get(),
                                    entry->normal_tex.Get(),
                                    entry->orm_tex.Get(),
                                    entry->emission,
                                    entry->generated && isolated.w > 0,
                                    entry->scale};
    lru[next_slot] = {page_key,       v.clut,   v.twin,   textures, out_rect,
                      isolated.w > 0, item_key, v.hidden, fade,     v.a};
    next_slot = (next_slot + 1U) % lru.size();
    return textures;
}

bool SameTriangleTexState(const GPUVertex& a, const GPUVertex& b) noexcept
{
    const auto sample = [](const GPUVertex& v)
    {
        return std::tie(v.tpage, v.clut, v.twin, v.hidden, v.u_min, v.v_min, v.u_max, v.v_max, v.a);
    };
    return sample(a) == sample(b);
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

// Query original cells before mapping any UVs onto the pose canvas. Only a
// matching material or a texture dump needs separate draws for this actor.
bool CellHasMaterial(const GPUVertex& v, const SampledPageSpec& spec, const SDL_Rect& cell,
                     const BatchDrawRun& run)
{
    auto& gpu = ActiveGPU();
    if (!gpu.textures->MayOverrideSize(cell.w, cell.h))
    {
        return false;
    }
    TexScaleKey key{.fade = run.sprite.fade, .item_key = run.item_key};
    SDL_Rect rect{};
    if (!ResolveTextureKey(v, spec, cell, rect, key))
    {
        return false;
    }
    return MatchesMaterialKey(v, spec, rect, key);
}

bool DescribePose(std::span<const GPUVertex> vertices, PoseLayout& out,
                  const BatchDrawRun* materials) noexcept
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
        if (!BuildSampledPageSpec(a, cell, spec) || !AreShadowTilesValid(spec.need_vram) ||
            (materials && CellHasMaterial(a, spec, cell, *materials)))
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
        !gpu.targets.rgb24_shadow_valid || gpu.targets.rgb24_shadow.size() != kVRAMPixels)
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
    const bool check_cells = gpu.textures && gpu.textures->NeedsCellTextures();
    if (bpp >= 2 || gpu.overrides.Covers(v.tpage) ||
        !DescribePose(vertices, pose, check_cells ? &run : nullptr) || bounds.w > max_side ||
        bounds.h > max_side || !ComputeClutHash(bpp, v.clut, clut))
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
    const auto* entry = TouchScaledTexture(gpu, key, pinned_clock);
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
                maps = ResolveRunWithLru(parent, pinned_clock, lru, next_slot, rect, draw_run);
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
    const bool bindings =
        policy == TexturePolicy::Smart && gpu.textures && gpu.textures->NeedsCellTextures();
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
            AppendBatchTexRun(
                i, {.tex = layer->texture.Get(), .scale = std::max(2, layer->image.scale)},
                {r.x, r.y, r.width, r.height}, draw_run.blend);
            continue;
        }
        ResolvedTexScale textures{};
        SDL_Rect rect{0, 0, 0, 0};
        const bool scale = TexturePolicyApplies(policy, v, overlay, details);
        if (tex_scale > 1 && (v.tpage & kTpageNoTextureBit) == 0U && (scale || bindings))
        {
            textures = ResolveRunWithLru(v, pinned_clock, lru, next_slot, rect, draw_run, !scale);
        }
        AppendBatchTexRun(i, textures, rect, draw_run.blend);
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

} // namespace platform::gfx::detail
