#include "console/gpu/video.h"
#include "console/psyq/libgpu.h"

#include "base/endian.h"
#include "base/hash.h"
#include "base/math.h"
#include "gpu_sdl3_internal.h"
#include "platform/classic/video/video.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace platform
{
namespace gfx::detail
{
namespace
{
GPUTextureHandle CreateVRAMTexture(unsigned width, unsigned height, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    return {dev, CreateTexture2D(dev, width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, usage)};
}

GPUSamplerHandle CreateClampedSampler(SDL_GPUFilter filter)
{
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.max_anisotropy = 1.0F;
    return {dev, SDL_CreateGPUSampler(dev, &info)};
}

bool CreateVRAMAndSampler()
{
    const SDL_GPUTextureUsageFlags rw_usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ActiveGPU().vram_1x = CreateVRAMTexture(kVRAMWidth, kVRAMHeight, rw_usage);
    ActiveGPU().vram_sample =
        CreateVRAMTexture(kVRAMWidth, kVRAMHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ActiveGPU().sampler = CreateClampedSampler(SDL_GPU_FILTER_NEAREST);
    ReleaseRgb24Shadow();
    ClearUploadCache();
    if (ActiveGPU().display_rgb24)
    {
        ActiveGPU().rgb24_shadow.assign(kVRAMPixels, 0U);
        ActiveGPU().rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
    }
    return ActiveGPU().vram_1x && ActiveGPU().vram_sample && ActiveGPU().sampler;
}

bool HasRgb24Shadow() noexcept
{
    return ActiveGPU().rgb24_shadow_valid && ActiveGPU().rgb24_shadow.size() == kVRAMPixels;
}

void UpdateRgb24ShadowFill(const SDL_Rect& area, std::uint16_t word)
{
    if (!HasRgb24Shadow())
    {
        return;
    }
    for (int y = area.y; y < area.y + area.h; ++y)
    {
        auto* row =
            ActiveGPU().rgb24_shadow.data() + (static_cast<std::size_t>(y) * kVRAMWidth) + area.x;
        std::fill_n(row, area.w, word);
    }
}

void UpdateRgb24ShadowLoad(const RECT& rect, const SDL_Rect& area, const std::uint16_t* src)
{
    if (!HasRgb24Shadow())
    {
        return;
    }
    for (int row = 0; row < area.h; ++row)
    {
        const std::size_t dst_y = static_cast<std::size_t>(area.y) + static_cast<std::size_t>(row);
        const std::size_t src_y =
            static_cast<std::size_t>(area.y - rect.y) + static_cast<std::size_t>(row);
        const auto src_x = static_cast<std::size_t>(area.x - rect.x);
        std::memcpy(ActiveGPU().rgb24_shadow.data() + (dst_y * kVRAMWidth) + area.x,
                    src + (src_y * static_cast<std::size_t>(rect.w)) + src_x,
                    static_cast<std::size_t>(area.w) * sizeof(std::uint16_t));
    }
}

void UpdateRgb24ShadowMove(const SDL_Rect& src_r, int dst_x, int dst_y)
{
    if (!HasRgb24Shadow())
    {
        return;
    }
    const bool reverse_y = dst_y > src_r.y && dst_y < src_r.y + src_r.h;
    const std::size_t row_bytes = static_cast<std::size_t>(src_r.w) * sizeof(std::uint16_t);
    for (int i = 0; i < src_r.h; ++i)
    {
        const int row = reverse_y ? (src_r.h - 1 - i) : i;
        const auto sy = static_cast<std::size_t>(src_r.y) + static_cast<std::size_t>(row);
        const auto dy = static_cast<std::size_t>(dst_y) + static_cast<std::size_t>(row);
        std::memmove(ActiveGPU().rgb24_shadow.data() + (dy * kVRAMWidth) + dst_x,
                     ActiveGPU().rgb24_shadow.data() + (sy * kVRAMWidth) + src_r.x, row_bytes);
    }
}

void UnpackRgb24ShadowToRgba(std::uint8_t* dst)
{
    const auto width_u = static_cast<std::size_t>(ActiveGPU().disp_w);
    const auto height_u = static_cast<std::size_t>(ActiveGPU().disp_h);
    std::memset(dst, 0, width_u * height_u * kRgbaBytesPerPixel);
    if (ActiveGPU().disp_x < 0 || ActiveGPU().disp_x >= kVRAMWidth ||
        ActiveGPU().disp_y >= kVRAMHeight || ActiveGPU().disp_y <= -ActiveGPU().disp_h)
    {
        return;
    }
    const int words = std::min(((ActiveGPU().disp_w * kRgb24BytesPerPixel) + 1) / 2,
                               kVRAMWidth - ActiveGPU().disp_x);
    const int first = ActiveGPU().disp_y < 0 ? -ActiveGPU().disp_y : 0;
    const int last = std::min(ActiveGPU().disp_h, kVRAMHeight - ActiveGPU().disp_y);
    const std::size_t row_bytes =
        std::min(static_cast<std::size_t>(words) * 2U, width_u * kRgb24BytesPerPixel);
    const auto le16_byte = [](const std::uint16_t* words_ptr, std::size_t byte_idx) noexcept
    {
        const std::uint16_t w = words_ptr[byte_idx >> 1U];
        return static_cast<std::uint8_t>((byte_idx & 1U) == 0U ? (w & kByteMask)
                                                               : (w >> kByteShift));
    };
    for (int row = first; row < last; ++row)
    {
        const auto* src_words = ActiveGPU().rgb24_shadow.data() +
                                (static_cast<std::size_t>(ActiveGPU().disp_y + row) * kVRAMWidth) +
                                ActiveGPU().disp_x;
        auto* out_row = dst + (static_cast<std::size_t>(row) * width_u * kRgbaBytesPerPixel);
        const std::size_t pixels = row_bytes / kRgb24BytesPerPixel;
        for (std::size_t p = 0; p < pixels; ++p)
        {
            const std::size_t base = p * kRgb24BytesPerPixel;
            out_row[(p * kRgbaBytesPerPixel) + 0U] = le16_byte(src_words, base + 0U);
            out_row[(p * kRgbaBytesPerPixel) + 1U] = le16_byte(src_words, base + 1U);
            out_row[(p * kRgbaBytesPerPixel) + 2U] = le16_byte(src_words, base + 2U);
            out_row[(p * kRgbaBytesPerPixel) + kAlphaChannel] = kOpaqueAlpha;
        }
    }
}

bool StageRgb24Pixels(Uint32& offset)
{
    const std::size_t count =
        static_cast<std::size_t>(ActiveGPU().disp_w) * static_cast<std::size_t>(ActiveGPU().disp_h);
    const auto bytes = static_cast<Uint32>(count * kRgbaBytesPerPixel);
    if (!EnsureRgb24Shadow())
    {
        return false;
    }
    auto* mapped = MapUploadTransfer(bytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    UnpackRgb24ShadowToRgba(mapped);
    SDL_UnmapGPUTransferBuffer(ActiveGPU().device.get(), ActiveGPU().upload_transfer.Get());
    return true;
}

bool EnsureSamplerTexture(GPUTextureHandle& tex, unsigned& tw, unsigned& th, unsigned w, unsigned h)
{
    if (w == 0U || h == 0U || (tex && tw == w && th == h))
    {
        return false;
    }
    if (tex)
    {
        tex.Reset();
    }
    tex = CreateVRAMTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    tw = tex ? w : 0U;
    th = tex ? h : 0U;
    return true;
}

void ConvertRgb5551QuadSwar(const void* src, std::uint8_t* dst) noexcept
{
    constexpr std::size_t kSwarHalfBytes = 8U;
    constexpr std::uint64_t kMask5 = 0x001F001F001F001FULL;
    constexpr std::uint64_t kMask3 = 0x0007000700070007ULL;
    constexpr std::uint64_t kMask1 = 0x0001000100010001ULL;
    constexpr std::uint64_t kMask16 = 0xFFFFULL;
    constexpr std::uint64_t kAlphaMul = 0xFFULL;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftA = 15U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    constexpr unsigned kWordShift = 32U;

    std::uint64_t w = 0U;
    std::memcpy(&w, src, sizeof(w));
    const std::uint64_t r5 = w & kMask5;
    const std::uint64_t g5 = (w >> kShiftG) & kMask5;
    const std::uint64_t b5 = (w >> kShiftB) & kMask5;
    const std::uint64_t a8 = ((w >> kShiftA) & kMask1) * kAlphaMul;
    const std::uint64_t r8 = (r5 << kExpandHi) | ((r5 >> kExpandLo) & kMask3);
    const std::uint64_t g8 = (g5 << kExpandHi) | ((g5 >> kExpandLo) & kMask3);
    const std::uint64_t b8 = (b5 << kExpandHi) | ((b5 >> kExpandLo) & kMask3);
    const std::uint64_t rg = r8 | (g8 << kByteShift);
    const std::uint64_t ba = b8 | (a8 << kByteShift);

    const std::uint64_t p0 = (rg & kMask16) | ((ba & kMask16) << kHalfWordShift);
    const std::uint64_t p1 =
        ((rg >> kHalfWordShift) & kMask16) | (((ba >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out01 = p0 | (p1 << kWordShift);

    const std::uint64_t rg_hi = rg >> kWordShift;
    const std::uint64_t ba_hi = ba >> kWordShift;
    const std::uint64_t p2 = (rg_hi & kMask16) | ((ba_hi & kMask16) << kHalfWordShift);
    const std::uint64_t p3 = ((rg_hi >> kHalfWordShift) & kMask16) |
                             (((ba_hi >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out23 = p2 | (p3 << kWordShift);

    std::memcpy(dst, &out01, sizeof(out01));
    std::memcpy(dst + kSwarHalfBytes, &out23, sizeof(out23));
}

}

void ConvertRgb5551PixelToRgba(std::uint16_t v, std::uint8_t* dst) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    const unsigned r5 = v & kChannel5Max;
    const unsigned g5 = (v >> kShiftG) & kChannel5Max;
    const unsigned b5 = (v >> kShiftB) & kChannel5Max;
    dst[0] = static_cast<std::uint8_t>((r5 << kExpandHi) | (r5 >> kExpandLo));
    dst[1] = static_cast<std::uint8_t>((g5 << kExpandHi) | (g5 >> kExpandLo));
    dst[2] = static_cast<std::uint8_t>((b5 << kExpandHi) | (b5 >> kExpandLo));
    dst[kAlphaChannel] = (v & kStpMask) != 0 ? kOpaqueAlpha : 0U;
}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels)
{
    constexpr std::size_t kSwarPixels = 4U;
    constexpr std::size_t kSwarOutBytes = 16U;

    std::size_t i = 0;
    if constexpr (std::endian::native == std::endian::little)
    {
        for (; i + kSwarPixels <= pixels; i += kSwarPixels)
        {
            ConvertRgb5551QuadSwar(src + i, dst);
            dst += kSwarOutBytes;
        }
    }
    for (; i < pixels; ++i)
    {
        ConvertRgb5551PixelToRgba(src[i], dst);
        dst += kRgbaBytesPerPixel;
    }
}

std::uint16_t PackRgbaPixelToRgb5551(const std::uint8_t* src) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    auto v = static_cast<std::uint16_t>(Color8To5(src[0]));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[1]) << kShiftG));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[2]) << kShiftB));
    if (src[kAlphaChannel] >= kAlphaThreshold)
    {
        v = static_cast<std::uint16_t>(v | kStpMask);
    }
    return v;
}

void ConvertRgbaToRgb5551Le16(const std::uint8_t* src, std::uint8_t* dst_le16, std::size_t pixels)
{
    for (std::size_t i = 0; i < pixels; ++i)
    {
        core::WriteLe16(dst_le16 + (i * sizeof(std::uint16_t)), PackRgbaPixelToRgb5551(src));
        src += kRgbaBytesPerPixel;
    }
}

void ConvertRgbaToRgb5551Words(const std::uint8_t* src, GPUPacketWord* dst, std::size_t pixels)
{
    const std::size_t pairs = pixels / 2U;
    for (std::size_t i = 0; i < pairs; ++i)
    {
        const std::uint16_t lo = PackRgbaPixelToRgb5551(src);
        const std::uint16_t hi = PackRgbaPixelToRgb5551(src + kRgbaBytesPerPixel);
        dst[i] =
            static_cast<GPUPacketWord>(lo) | (static_cast<GPUPacketWord>(hi) << kHalfWordShift);
        src += std::size_t{kRgbaBytesPerPixel} * 2U;
    }
    if ((pixels & 1U) != 0U)
    {
        std::array<std::uint8_t, sizeof(std::uint16_t)> tail{};
        core::WriteLe16(tail.data(), PackRgbaPixelToRgb5551(src));
        std::memcpy(&dst[pairs], tail.data(), tail.size());
    }
}

bool Rgb24Overlaps(const SDL_Rect& r)
{
    if (!ActiveGPU().display_rgb24 || r.w <= 0 || r.h <= 0)
    {
        return false;
    }
    const int words = ((ActiveGPU().disp_w * kRgb24BytesPerPixel) + 1) / 2;
    const SDL_Rect rgb_rect{ActiveGPU().disp_x, ActiveGPU().disp_y,
                            std::min(words, kVRAMWidth - ActiveGPU().disp_x), ActiveGPU().disp_h};
    return RectsIntersect(rgb_rect, r);
}

void InvalidateUploadCache(const SDL_Rect& dirty) noexcept
{
    if (ActiveGPU().upload_cache_valid_count == 0U)
    {
        return;
    }
    for (VRAMUploadEntry& entry : ActiveGPU().upload_cache)
    {
        if (entry.valid && RectsIntersect(entry.rect, dirty))
        {
            entry.valid = false;
            --ActiveGPU().upload_cache_valid_count;
            if (ActiveGPU().upload_cache_valid_count == 0U)
            {
                return;
            }
        }
    }
}

bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    for (VRAMUploadEntry& entry : ActiveGPU().upload_cache)
    {
        if (entry.valid && entry.hash == hash && entry.rect.x == area.x && entry.rect.y == area.y &&
            entry.rect.w == area.w && entry.rect.h == area.h)
        {
            entry.last_used = ++ActiveGPU().upload_cache_clock;
            return true;
        }
    }
    return false;
}

void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    VRAMUploadEntry* victim = ActiveGPU().upload_cache.data();
    for (VRAMUploadEntry& entry : ActiveGPU().upload_cache)
    {
        if (!entry.valid)
        {
            victim = &entry;
            break;
        }
        if (entry.last_used < victim->last_used)
        {
            victim = &entry;
        }
    }
    if (!victim->valid)
    {
        ++ActiveGPU().upload_cache_valid_count;
    }
    victim->rect = area;
    victim->hash = hash;
    victim->last_used = ++ActiveGPU().upload_cache_clock;
    victim->valid = true;
}

void ClearUploadCache()
{
    for (VRAMUploadEntry& entry : ActiveGPU().upload_cache)
    {
        entry.valid = false;
    }
    ActiveGPU().upload_cache_clock = 0U;
    ActiveGPU().upload_cache_valid_count = 0U;
}

void MarkShadowTilesValid(const SDL_Rect& rect) noexcept
{
    MarkTileBits(ActiveGPU().shadow_valid_tiles, rect);
}

void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept
{
    ClearTileBits(ActiveGPU().shadow_valid_tiles, rect);
}

bool AreShadowTilesValid(const SDL_Rect& rect) noexcept
{
    return AreTileBitsSet(ActiveGPU().shadow_valid_tiles, rect);
}

void MarkVRAMDirty(const SDL_Rect& rect)
{
    const SDL_Rect clamped = ClampToVRAM(rect);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    InvalidateUploadCache(clamped);
    if (Rgb24Overlaps(clamped))
    {
        ActiveGPU().rgb24_dirty = true;
    }
    ActiveGPU().vram_dirty = UnionRect(ActiveGPU().vram_dirty, clamped);
    MarkTileBits(ActiveGPU().vram_dirty_tiles, clamped);
}

bool CreateBuffersAndTextures()
{
    if (!CreateVRAMAndSampler())
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    const auto make_buf = [dev](SDL_GPUBufferUsageFlags usage, std::size_t bytes) -> GPUBufferHandle
    {
        const SDL_GPUBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0};
        return {dev, SDL_CreateGPUBuffer(dev, &info)};
    };
    const auto make_xfer = [dev](SDL_GPUTransferBufferUsage usage,
                                 std::size_t bytes) -> GPUTransferBufferHandle
    {
        const SDL_GPUTransferBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0};
        return {dev, SDL_CreateGPUTransferBuffer(dev, &info)};
    };
    ActiveGPU().vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kVbufRingBytes);
    ActiveGPU().ibuf = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, kIbufRingBytes);
    ActiveGPU().clear_vbuf =
        make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kQuadVertices * sizeof(ClearVertex));
    ActiveGPU().vtx_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVtxTransferRingBytes);
    ActiveGPU().upload_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVRAMBytes);
    ActiveGPU().download_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVRAMBytes);
    return ActiveGPU().vbuf && ActiveGPU().ibuf && ActiveGPU().clear_vbuf &&
           ActiveGPU().vtx_transfer && ActiveGPU().upload_transfer && ActiveGPU().download_transfer;
}

bool EnsureRgb24Shadow()
{
    if (HasRgb24Shadow())
    {
        return true;
    }
    ActiveGPU().rgb24_shadow.assign(kVRAMPixels, 0U);
    ActiveGPU().rgb24_shadow_valid = true;
    ActiveGPU().shadow_valid_tiles.fill(0ULL);
    if (ActiveGPU().init_ok && ActiveGPU().vram_1x && ActiveGPU().device)
    {
        std::vector<std::uint8_t> raw(kVRAMRgb5551Bytes);
        if (ReadCanonicalVRAM16(raw))
        {
            core::CopyLe16ToNative(raw, ActiveGPU().rgb24_shadow);
        }
    }
    MarkShadowTilesValid({0, 0, kVRAMWidth, kVRAMHeight});
    return true;
}

void ReleaseRgb24Shadow() noexcept
{
    std::vector<std::uint16_t>{}.swap(ActiveGPU().rgb24_shadow);
    ActiveGPU().rgb24_shadow_valid = false;
    ActiveGPU().shadow_valid_tiles.fill(0ULL);
}

void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0)
    {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source = {src,
                   0,
                   0,
                   static_cast<Uint32>(s.x),
                   static_cast<Uint32>(s.y),
                   static_cast<Uint32>(s.w),
                   static_cast<Uint32>(s.h)};
    blit.destination = {dst,
                        0,
                        0,
                        static_cast<Uint32>(d.x),
                        static_cast<Uint32>(d.y),
                        static_cast<Uint32>(d.w),
                        static_cast<Uint32>(d.h)};
    blit.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    blit.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
}

void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const std::array<ClearVertex, 4> quad = {{
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y + area.h), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y + area.h), r,
         g, b, 0},
    }};
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGPURingSlot(static_cast<Uint32>(sizeof(quad)), kVtxTransferRingBytes,
                     ActiveGPU().vtx_transfer_used, ActiveGPU().vtx_transfer_cycle, xfer_off,
                     xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, ActiveGPU().vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return;
    }
    std::memcpy(mapped + xfer_off, quad.data(), sizeof(quad));
    SDL_UnmapGPUTransferBuffer(dev, ActiveGPU().vtx_transfer.Get());

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{ActiveGPU().vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{ActiveGPU().clear_vbuf.Get(), 0,
                                  static_cast<Uint32>(sizeof(quad))};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, ActiveGPU().clear_pipe.Get());
    const ClearUbo ubo{static_cast<float>(target_w), static_cast<float>(target_h), 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vb{ActiveGPU().clear_vbuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_DrawGPUPrimitives(pass, kClearQuadVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src_r, int dst_x, int dst_y)
{
    const SDL_GPUTextureLocation src{
        target, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation bounce{
        staging, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation dst{
        target, 0, 0, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &bounce, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
    SDL_CopyGPUTextureToTexture(copy, &bounce, &dst, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
}

void CopyMoveImageTarget(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                         const SDL_Rect& src_r, int dst_x, int dst_y, bool overlaps, int scale)
{
    if (!overlaps)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, src_r.y * scale, src_r.w * scale, src_r.h * scale},
                           dst_x * scale, dst_y * scale);
        return;
    }
    for (int row = 0; row < src_r.h; ++row)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, (src_r.y + row) * scale, src_r.w * scale, scale},
                           dst_x * scale, (dst_y + row) * scale);
    }
}

bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{ActiveGPU().upload_transfer.Get(), offset, pixels_per_row,
                                         static_cast<Uint32>(dst_rect.h)};
    const SDL_GPUTextureRegion dst{dst_tex,
                                   0,
                                   0,
                                   static_cast<Uint32>(dst_rect.x),
                                   static_cast<Uint32>(dst_rect.y),
                                   0,
                                   static_cast<Uint32>(dst_rect.w),
                                   static_cast<Uint32>(dst_rect.h),
                                   1};
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    return true;
}

std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset)
{
    if (bytes > kVRAMBytes)
    {
        return nullptr;
    }
    Uint32 aligned = (ActiveGPU().upload_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = ActiveGPU().upload_needs_cycle;
    if (cycle || aligned + bytes > kVRAMBytes)
    {
        aligned = 0;
        cycle = true;
    }
    auto* base = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(
        ActiveGPU().device.get(), ActiveGPU().upload_transfer.Get(), cycle));
    if (base == nullptr)
    {
        return nullptr;
    }
    ActiveGPU().upload_used = aligned + bytes;
    ActiveGPU().upload_needs_cycle = false;
    out_offset = aligned;
    return base + aligned;
}

SDL_GPUTexture* PrepareRgb24()
{
    const auto w = static_cast<unsigned>(std::max(1, ActiveGPU().disp_w));
    const auto h = static_cast<unsigned>(std::max(1, ActiveGPU().disp_h));
    if (EnsureSamplerTexture(ActiveGPU().rgb24_tex, ActiveGPU().rgb24_tex_w,
                             ActiveGPU().rgb24_tex_h, w, h))
    {
        ActiveGPU().rgb24_dirty = true;
    }
    if (ActiveGPU().rgb24_tex && !ActiveGPU().rgb24_dirty)
    {
        return ActiveGPU().rgb24_tex.Get();
    }
    Uint32 offset = 0;
    if (!ActiveGPU().rgb24_tex || !StageRgb24Pixels(offset))
    {
        return nullptr;
    }
    const SDL_Rect dst{0, 0, ActiveGPU().disp_w, ActiveGPU().disp_h};
    if (!UploadTransferToTexture(ActiveGPU().rgb24_tex.Get(), offset,
                                 static_cast<Uint32>(ActiveGPU().disp_w), dst))
    {
        return nullptr;
    }
    ActiveGPU().rgb24_dirty = false;
    return ActiveGPU().rgb24_tex.Get();
}

bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out)
{
    const auto bytes = static_cast<Uint32>(w) * static_cast<Uint32>(h) * kRgbaBytesPerPixel;
    Classic_Draw_ExequeSync();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGPU().device.get();
    GPUTransferBufferHandle temp_buf;
    SDL_GPUTransferBuffer* buf = ActiveGPU().download_transfer.Get();
    if (bytes > kVRAMBytes)
    {
        const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
        temp_buf.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
        if (!temp_buf)
        {
            return false;
        }
        buf = temp_buf.Get();
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureRegion region{tex,
                                      0,
                                      0,
                                      static_cast<Uint32>(x),
                                      static_cast<Uint32>(y),
                                      0,
                                      static_cast<Uint32>(w),
                                      static_cast<Uint32>(h),
                                      1};
    const SDL_GPUTextureTransferInfo transfer{buf, 0, 0, 0};
    SDL_DownloadFromGPUTexture(copy, &region, &transfer);
    SDL_EndGPUCopyPass(copy);
    SubmitCmdAndWait();

    const void* mapped = SDL_MapGPUTransferBuffer(dev, buf, false);
    if (mapped != nullptr)
    {
        std::memcpy(out, mapped, bytes);
        SDL_UnmapGPUTransferBuffer(dev, buf);
    }
    return mapped != nullptr;
}

void HandleRgb24ModeTransition(bool prev_rgb24)
{
    if (!prev_rgb24 && ActiveGPU().display_rgb24)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (prev_rgb24 && !ActiveGPU().display_rgb24)
    {
        ReleaseRgb24Shadow();
    }
}

void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const SDL_GPUTextureLocation src{
        src_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    const SDL_GPUTextureLocation dst{
        dst_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(area.w),
                                static_cast<Uint32>(area.h), 1, false);
}

bool IsValidLoadImageRect(const RECT* rect) noexcept
{
    return rect != nullptr && rect->w > 0 && rect->h > 0 &&
           rect->w * rect->h <= kVRAMWidth * kVRAMHeight;
}

bool CanCacheLoadImage(const RECT& rect, const SDL_Rect& area) noexcept
{
    return !ActiveGPU().display_rgb24 && area.x == rect.x && area.y == rect.y && area.w == rect.w &&
           area.h == rect.h;
}

std::uint64_t HashLoadImageWords(const std::uint16_t* src_words, std::size_t pixels) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        return core::FastHash64(
            {reinterpret_cast<const std::uint8_t*>(src_words), pixels * sizeof(std::uint16_t)});
    }
    return core::Fnv1a64Le16(std::span<const std::uint16_t>(src_words, pixels));
}

}

using namespace platform::gfx::detail;

bool ReadCanonicalVRAM16(std::span<std::uint8_t> vram_out)
{
    if (!ActiveGPU().init_ok || !ActiveGPU().vram_1x || vram_out.size() != kVRAMRgb5551Bytes)
    {
        return false;
    }
    Classic_Draw_FlushBuffer();
    ActiveGPU().vram_rgba_scratch.resize(kVRAMBytes);
    if (!DownloadTextureRegion(ActiveGPU().vram_1x.Get(), 0, 0, kVRAMWidth, kVRAMHeight,
                               ActiveGPU().vram_rgba_scratch.data()))
    {
        return false;
    }
    ConvertRgbaToRgb5551Le16(ActiveGPU().vram_rgba_scratch.data(), vram_out.data(), kVRAMPixels);
    return true;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace platform::gfx::detail;

    void Classic_Draw_ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return;
        }
        if (!ActiveGPU().device && !Classic_InitPlatform())
        {
            return;
        }
        Classic_Draw_FlushBuffer();
        const std::uint8_t r5 = To15BitChannel(r);
        const std::uint8_t g5 = To15BitChannel(g);
        const std::uint8_t b5 = To15BitChannel(b);
        const SDL_Rect area = ClampToVRAM({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        FillTargetRect(ActiveGPU().vram_1x.Get(), kVRAMWidth, kVRAMHeight, area, r5, g5, b5);
        if (ActiveGPU().rgb24_shadow_valid)
        {
            constexpr unsigned kShiftG = 5U;
            constexpr unsigned kShiftB = 10U;
            const auto word = static_cast<std::uint16_t>(
                (static_cast<unsigned>(r) >> kColor8To5Shift) |
                ((static_cast<unsigned>(g) >> kColor8To5Shift) << kShiftG) |
                ((static_cast<unsigned>(b) >> kColor8To5Shift) << kShiftB));
            UpdateRgb24ShadowFill(area, word);
            MarkShadowTilesValid(area);
        }
        MarkVRAMDirty(area);
    }

    const std::uint16_t* ResolveLoadImageSource(const GPUPacketWord* p)
    {
        return psx::ResolveLoadImagePointer(p);
    }

    bool UploadLoadImageRegion(const RECT& rect, const SDL_Rect& area,
                               const std::uint16_t* src_words, std::size_t pixels)
    {
        const auto bytes = static_cast<Uint32>(pixels * kRgbaBytesPerPixel);
        Uint32 base_offset = 0;
        auto* mapped = MapUploadTransfer(bytes, base_offset);
        if (mapped == nullptr)
        {
            return false;
        }
        ConvertRgb5551ToRgba(src_words, mapped, pixels);
        SDL_UnmapGPUTransferBuffer(ActiveGPU().device.get(), ActiveGPU().upload_transfer.Get());

        const auto offset =
            base_offset + static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) *
                                              kRgbaBytesPerPixel);
        if (!UploadTransferToTexture(ActiveGPU().vram_1x.Get(), offset, static_cast<Uint32>(rect.w),
                                     area))
        {
            return false;
        }
        if (ActiveGPU().rgb24_shadow_valid)
        {
            UpdateRgb24ShadowLoad(rect, area, src_words);
            MarkShadowTilesValid(area);
        }
        MarkVRAMDirty(area);
        return true;
    }

    void Classic_Draw_LoadImage(RECT* rect, const GPUPacketWord* p)
    {
        if (!IsValidLoadImageRect(rect) || p == nullptr)
        {
            return;
        }
        if (!ActiveGPU().device && !Classic_InitPlatform())
        {
            return;
        }
        Classic_Draw_FlushBuffer();
        const SDL_Rect area = ClampToVRAM({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        const std::uint16_t* src_words = ResolveLoadImageSource(p);
        const std::size_t pixels =
            static_cast<std::size_t>(rect->w) * static_cast<std::size_t>(rect->h);
        const bool can_cache = CanCacheLoadImage(*rect, area);
        const std::uint64_t content_hash = can_cache ? HashLoadImageWords(src_words, pixels) : 0U;
        if (can_cache && LookupUploadCache(area, content_hash))
        {
            return;
        }
        if (UploadLoadImageRegion(*rect, area, src_words, pixels) && can_cache)
        {
            RecordUploadCache(area, content_hash);
        }
    }

    void Classic_Draw_StoreImage(RECT* rect, GPUPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 || rect->x < 0 ||
            rect->y < 0 || rect->x + rect->w > kVRAMWidth || rect->y + rect->h > kVRAMHeight ||
            !ActiveGPU().device || !ActiveGPU().vram_1x)
        {
            return;
        }
        const Uint32 bytes =
            static_cast<Uint32>(rect->w) * static_cast<Uint32>(rect->h) * kRgbaBytesPerPixel;
        if (ActiveGPU().readback_count == kMaxPendingStores ||
            ActiveGPU().readback_used + bytes > kVRAMBytes)
        {
            Classic_Draw_ExequeSync();
        }
        Classic_Draw_FlushBuffer();
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureRegion region{ActiveGPU().vram_1x.Get(),
                                          0,
                                          0,
                                          static_cast<Uint32>(rect->x),
                                          static_cast<Uint32>(rect->y),
                                          0,
                                          static_cast<Uint32>(rect->w),
                                          static_cast<Uint32>(rect->h),
                                          1};
        const SDL_GPUTextureTransferInfo transfer{
            ActiveGPU().download_transfer.Get(), ActiveGPU().readback_used,
            static_cast<Uint32>(rect->w), static_cast<Uint32>(rect->h)};
        SDL_DownloadFromGPUTexture(copy, &region, &transfer);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUDevice* dev = ActiveGPU().device.get();
        ActiveGPU().readback_fence.Reset(
            dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGPU().cmd));
        ActiveGPU().cmd = nullptr;
        ActiveGPU().upload_used = 0;
        ActiveGPU().upload_needs_cycle = true;
        ActiveGPU().readbacks[ActiveGPU().readback_count++] = {ActiveGPU().readback_used, rect->w,
                                                               rect->h, p};
        ActiveGPU().readback_used =
            (ActiveGPU().readback_used + bytes + kReadbackAlign - 1U) & ~(kReadbackAlign - 1U);
    }

    int Classic_Draw_ExequeSync(void)
    {
        if (ActiveGPU().readback_count == 0)
        {
            return 0;
        }
        SDL_GPUDevice* dev = ActiveGPU().device.get();
        if (ActiveGPU().readback_fence)
        {
            SDL_GPUFence* raw = ActiveGPU().readback_fence.Get();
            SDL_WaitForGPUFences(dev, true, &raw, 1);
            ActiveGPU().readback_fence.Reset();
        }
        const auto* mapped = static_cast<const std::uint8_t*>(
            SDL_MapGPUTransferBuffer(dev, ActiveGPU().download_transfer.Get(), false));
        if (mapped != nullptr)
        {
            for (std::size_t i = 0; i < ActiveGPU().readback_count; ++i)
            {
                const ReadbackEntry& entry = ActiveGPU().readbacks[i];
                ConvertRgbaToRgb5551Words(mapped + entry.offset, entry.dst,
                                          static_cast<std::size_t>(entry.w) *
                                              static_cast<std::size_t>(entry.h));
            }
            SDL_UnmapGPUTransferBuffer(dev, ActiveGPU().download_transfer.Get());
        }
        ActiveGPU().readback_count = 0;
        ActiveGPU().readback_used = 0;
        return 0;
    }

    void Classic_Draw_MoveImage(RECT* rect, unsigned int x, unsigned int y)
    {
        if (rect == nullptr || (std::cmp_equal(rect->x, x) && std::cmp_equal(rect->y, y)))
        {
            return;
        }
        Classic_Draw_FlushBuffer();
        const int sx = core::Clamp(static_cast<int>(rect->x), 0, kVRAMWidth - 1);
        const int sy = core::Clamp(static_cast<int>(rect->y), 0, kVRAMHeight - 1);
        const int dx = core::Clamp(static_cast<int>(x), 0, kVRAMWidth - 1);
        const int dy = core::Clamp(static_cast<int>(y), 0, kVRAMHeight - 1);
        const int cw =
            core::Clamp(static_cast<int>(rect->w), 0, std::min(kVRAMWidth - sx, kVRAMWidth - dx));
        const int ch =
            core::Clamp(static_cast<int>(rect->h), 0, std::min(kVRAMHeight - sy, kVRAMHeight - dy));
        if (cw <= 0 || ch <= 0)
        {
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_Rect src_r{sx, sy, cw, ch};
        const SDL_Rect dst_r{dx, dy, cw, ch};
        const bool overlaps = RectsIntersect(src_r, dst_r);
        CopyMoveImageTarget(copy, ActiveGPU().vram_1x.Get(), ActiveGPU().vram_sample.Get(), src_r,
                            dx, dy, overlaps, 1);
        SDL_EndGPUCopyPass(copy);
        UpdateRgb24ShadowMove(src_r, dx, dy);
        if (AreShadowTilesValid(src_r))
        {
            MarkShadowTilesValid(dst_r);
        }
        else
        {
            MarkShadowTilesInvalid(dst_r);
        }
        MarkVRAMDirty(dst_r);
    }
}
// NOLINTEND(readability-identifier-naming)
