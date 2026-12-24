#pragma once

#include "console/backend.h"
#include "console/gpu/video.h"
#include "console/psyq/libgpu.h"

#include "base/math.h"
#include "base/raii.h"
#include "platform/classic/video/video.h"
#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using GPUPacketWord = std::uint32_t;

    void Classic_Draw_Reset(void);
    void Classic_Draw_DisplayEnable(unsigned int on);
    void Classic_Draw_DisplayArea(unsigned int x, unsigned int y);
    void Classic_Draw_DisplayHorizontalRange(unsigned int start, unsigned int end);
    void Classic_Draw_DisplayVerticalRange(unsigned int start, unsigned int end);
    void Classic_Draw_SetDisplayMode(const psx::VideoDisplayMode* mode);
    void Classic_Draw_SetTexpageMode(const psx::VideoTexpageMode* p);
    void Classic_Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                       unsigned int off_y);
    void Classic_Draw_SetAreaStart(int x, int y);
    void Classic_Draw_SetAreaEnd(int x, int y);
    void Classic_Draw_SetOffset(int x, int y);
    void Classic_Draw_SetMask(int set_mask, int check_mask);
    void Classic_Draw_ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void Classic_Draw_LoadImage(RECT* rect, const GPUPacketWord* p);
    void Classic_Draw_StoreImage(RECT* rect, GPUPacketWord* p);
    void Classic_Draw_MoveImage(RECT* rect, unsigned int x, unsigned int y);
    int Classic_Draw_PushPrim(const GPUPacketWord* packets, int max_len);
    void Classic_Draw_FlushBuffer(void);
    void Classic_Draw_ResetBuffer(void);
    int Classic_Draw_ExequeSync(void);
    bool Classic_InitPlatform(void);
}
// NOLINTEND(readability-identifier-naming)

namespace platform
{
namespace gfx::detail
{

struct GPUDeviceDeleter
{
    void operator()(SDL_GPUDevice* dev) const noexcept
    {
        if (dev != nullptr)
        {
            SDL_DestroyGPUDevice(dev);
        }
    }
};

using GPUDeviceHandle = core::UniqueHandle<SDL_GPUDevice, GPUDeviceDeleter>;
using GPUTextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GPUBufferHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GPUTransferBufferHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GPUPipelineHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GPUShaderHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;
using GPUSamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GPUFenceHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GPUWindowClaimHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

inline constexpr int kVRAMWidth = 1024;
inline constexpr int kVRAMHeight = 512;
inline constexpr std::uint32_t kVRAMBytes =
    static_cast<std::uint32_t>(kVRAMWidth) * kVRAMHeight * 4U;
inline constexpr int kDefaultWindowWidth = 1280;
inline constexpr int kDefaultWindowHeight = 960;
inline constexpr std::uint32_t kUploadAlign = 16U;
inline constexpr std::size_t kMaxVertices = 4096;
inline constexpr std::size_t kMaxIndices = (kMaxVertices / 4) * 6;
inline constexpr std::uint32_t kGPURingAlign = 16U;
inline constexpr std::uint32_t kGPURingSlots = 4U;
inline constexpr std::size_t kMaxPendingStores = 16;
inline constexpr std::uint32_t kReadbackAlign = 512U;
inline constexpr std::size_t kMaxFramesInFlight = 2;
inline constexpr double kNtscFps = 59.826;
inline constexpr double kPalFps = 50.0;
inline constexpr double kMicrosPerSecond = 1000000.0;
inline constexpr float kAspectFourThirds = 4.0F / 3.0F;
inline constexpr float kBaseHorizRange = 256.0F;
inline constexpr float kNtscActiveHorizRange = 280.0F;
inline constexpr float kPalActiveHorizRange = 276.66F;
inline constexpr float kNtscVisibleLines = 240.0F;
inline constexpr float kPalVisibleLines = 288.0F;
inline constexpr int kHorizRangeDivisor = 10;

inline constexpr std::uint16_t kTpageMask = 0x01FFU;
inline constexpr std::uint16_t kTpageDitherFlag = 0x0200U;
inline constexpr std::uint16_t kTpageCanDitherBit = 0x1000U;
inline constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
inline constexpr std::uint16_t kTpageDitherBit = 0x4000U;
inline constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
inline constexpr std::uint8_t kPrimSemiTrans = 0x02U;
inline constexpr std::uint8_t kPrimTextured = 0x04U;
inline constexpr std::uint8_t kPrimExtraVertex = 0x08U;
inline constexpr std::uint8_t kPrimGouraud = 0x10U;
inline constexpr std::uint8_t kPrimTriangle = 0x20U;
inline constexpr std::uint8_t kPrimTypeMask = 0x60U;
inline constexpr std::uint8_t kPrimLineFlag = 0x40U;
inline constexpr std::uint8_t kPrimTileFlag = 0x60U;
inline constexpr std::uint8_t kNeutralTint = 0x80U;
inline constexpr std::uint8_t kSemiAlpha = 0x80U;
inline constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
inline constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;
inline constexpr unsigned kCoordBits = 11U;
inline constexpr int kChannel5Max = 31;
inline constexpr int kChannel8Max = 255;
inline constexpr unsigned kColor8To5Shift = 3U;
inline constexpr std::size_t kAlphaChannel = 3U;
inline constexpr std::size_t kTriVertices = 3U;
inline constexpr std::size_t kQuadVertices = 4U;
inline constexpr std::size_t kTriIndices = 3U;
inline constexpr std::size_t kQuadIndices = 6U;
inline constexpr Uint32 kClearQuadVertices = 4U;
inline constexpr Uint32 kPresentTriangleVertices = 3U;
inline constexpr unsigned kHalfWordShift = 16U;
inline constexpr std::uint32_t kByteMask = 0xFFU;
inline constexpr unsigned kByteShift = 8U;
inline constexpr unsigned kTopByteShift = 24U;
inline constexpr unsigned kTwoBitMask = 3U;
inline constexpr std::uint32_t kTileWidthMask = 0x3FFU;
inline constexpr std::uint32_t kTileHeightMask = 0x1FFU;
inline constexpr std::size_t kVRAMPixels = static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight;
inline constexpr std::size_t kVRAMRgb5551Bytes = kVRAMPixels * sizeof(std::uint16_t);
inline constexpr std::uint16_t kStpMask = 0x8000U;
inline constexpr std::uint8_t kAlphaThreshold = 0x80U;
inline constexpr int kRgb24BytesPerPixel = 3;
inline constexpr int kRgbaBytesPerPixel = 4;
inline constexpr std::uint32_t kDefaultDisplayWidth = 256;
inline constexpr std::uint32_t kDefaultDisplayHeight = 240;
inline constexpr std::uint32_t kWidth320 = 320;
inline constexpr std::uint32_t kWidth384 = 384;
inline constexpr std::uint32_t kWidth512 = 512;
inline constexpr std::uint32_t kWidth640 = 640;
inline constexpr std::uint32_t kHeight480 = 480;
inline constexpr std::size_t kVRAMUploadCacheSlots = 256U;
inline constexpr std::size_t kShadowTileRows = 32U;
inline constexpr int kVRAMTileShift = 4;
inline constexpr int kVRAMTileCols = kVRAMWidth >> kVRAMTileShift;

using VRAMTileMask = std::array<std::uint64_t, kShadowTileRows>;

struct VRAMUploadEntry
{
    SDL_Rect rect{0, 0, 0, 0};
    std::uint64_t hash = 0U;
    std::uint64_t last_used = 0U;
    bool valid = false;
};

struct GPUVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::uint16_t clut = 0;
    std::uint16_t tpage = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
    std::uint32_t twin = kDefaultTwin;
    std::int16_t u_min = 0;
    std::int16_t v_min = 0;
    std::int16_t u_max = 0;
    std::int16_t v_max = 0;
};

static_assert(std::is_trivially_copyable_v<GPUVertex>);

struct ClearVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

struct VertexUbo
{
    float draw_offset_x = 0.0F;
    float draw_offset_y = 0.0F;
    float half_pixel_x = 0.0F;
    float half_pixel_y = 0.0F;
    float target_width = 0.0F;
    float target_height = 0.0F;
    float poly_shift_x = 0.0F;
    float poly_shift_y = 0.0F;
};

struct FragUbo
{
    std::uint32_t set_mask = 0;
    std::uint32_t check_mask = 0;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
};

struct ClearUbo
{
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct PresentUbo
{
    float src_x = 0.0F;
    float src_y = 0.0F;
    float src_w = 0.0F;
    float src_h = 0.0F;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct ReadbackEntry
{
    std::uint32_t offset = 0;
    int w = 0;
    int h = 0;
    GPUPacketWord* dst = nullptr;
};

}

struct GPUContext
{
    SDL_Window* window = nullptr;
    platform::gfx::detail::GPUDeviceHandle device;
    platform::gfx::detail::GPUWindowClaimHandle window_claim;
    bool swapchain_acquire_warned = false;
    bool headless_mode = false;
    bool initialized = false;
    bool init_ok = false;

    platform::gfx::detail::GPUTextureHandle vram_1x;
    platform::gfx::detail::GPUTextureHandle vram_sample;
    platform::gfx::detail::GPUTextureHandle rgb24_tex;
    unsigned rgb24_tex_w = 0;
    unsigned rgb24_tex_h = 0;
    bool rgb24_dirty = true;
    std::vector<std::uint16_t> rgb24_shadow;
    bool rgb24_shadow_valid = false;
    platform::gfx::detail::GPUSamplerHandle sampler;
    platform::gfx::detail::GPUBufferHandle vbuf;
    platform::gfx::detail::GPUBufferHandle ibuf;
    platform::gfx::detail::GPUBufferHandle clear_vbuf;
    platform::gfx::detail::GPUTransferBufferHandle vtx_transfer;
    platform::gfx::detail::GPUTransferBufferHandle upload_transfer;
    platform::gfx::detail::GPUTransferBufferHandle download_transfer;
    std::uint32_t upload_used = 0;
    bool upload_needs_cycle = true;
    std::uint32_t vtx_transfer_used = 0;
    bool vtx_transfer_cycle = true;
    std::uint32_t vbuf_used = 0;
    bool vbuf_cycle = true;
    std::uint32_t ibuf_used = 0;
    bool ibuf_cycle = true;
    std::uint32_t batch_vbuf_offset = 0;
    std::uint32_t batch_ibuf_offset = 0;
    platform::gfx::detail::GPUPipelineHandle psx_pipe;
    platform::gfx::detail::GPUPipelineHandle clear_pipe;
    platform::gfx::detail::GPUPipelineHandle present_pipe;
    SDL_GPUTextureFormat present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<platform::gfx::detail::GPUFenceHandle, platform::gfx::detail::kMaxFramesInFlight>
        frame_fences{};
    std::size_t frame_fence_idx = 0;

    std::array<platform::gfx::detail::ReadbackEntry, platform::gfx::detail::kMaxPendingStores>
        readbacks{};
    std::size_t readback_count = 0;
    std::uint32_t readback_used = 0;
    platform::gfx::detail::GPUFenceHandle readback_fence;

    std::array<platform::gfx::detail::GPUVertex, platform::gfx::detail::kMaxVertices> vertices{};
    std::array<std::uint16_t, platform::gfx::detail::kMaxIndices> indices{};
    std::size_t vertex_count = 0;
    std::size_t index_count = 0;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    SDL_Rect pending_box{0, 0, 0, 0};
    platform::gfx::detail::VRAMTileMask pending_tiles{};
    platform::gfx::detail::VRAMTileMask batch_sample_tiles{};
    SDL_Rect vram_dirty{0, 0, 0, 0};
    platform::gfx::detail::VRAMTileMask vram_dirty_tiles{};

    std::uint16_t cur_tpage = 0;
    std::uint32_t cur_twin = platform::gfx::detail::kDefaultTwin;
    bool tex_flip_x = false;
    bool tex_flip_y = false;
    bool dither_flag = false;
    bool set_mask = false;
    bool check_mask = false;

    bool disp_on = false;
    bool display_rgb24 = false;
    bool display_pal = false;
    int disp_x = 0;
    int disp_y = 0;
    int disp_w = static_cast<int>(platform::gfx::detail::kDefaultDisplayWidth);
    int disp_h = static_cast<int>(platform::gfx::detail::kDefaultDisplayHeight);
    int disp_horiz = static_cast<int>(platform::gfx::detail::kDefaultDisplayWidth);
    int disp_v_lines = static_cast<int>(platform::gfx::detail::kDefaultDisplayHeight);
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int area_start_x = 0;
    int area_start_y = 0;
    int area_end_x = platform::gfx::detail::kVRAMWidth - 1;
    int area_end_y = platform::gfx::detail::kVRAMHeight - 1;
    SDL_Rect scissor{0, 0, platform::gfx::detail::kVRAMWidth, platform::gfx::detail::kVRAMHeight};

    int win_w = platform::gfx::detail::kDefaultWindowWidth;
    int win_h = platform::gfx::detail::kDefaultWindowHeight;
    int applied_present_mode = -1;
    double target_fps = platform::gfx::detail::kNtscFps;
    std::vector<std::uint8_t> vram_rgba_scratch;
    std::array<platform::gfx::detail::VRAMUploadEntry, platform::gfx::detail::kVRAMUploadCacheSlots>
        upload_cache{};
    std::uint64_t upload_cache_clock = 0U;
    std::size_t upload_cache_valid_count = 0U;
    platform::gfx::detail::VRAMTileMask shadow_valid_tiles{};
};

namespace gfx::detail
{
inline constexpr std::uint32_t kVbufBatchBytes =
    static_cast<std::uint32_t>(kMaxVertices * sizeof(GPUVertex));
inline constexpr std::uint32_t kIbufBatchBytes =
    static_cast<std::uint32_t>(kMaxIndices * sizeof(std::uint16_t));
inline constexpr std::uint32_t kVbufRingBytes = kVbufBatchBytes * kGPURingSlots;
inline constexpr std::uint32_t kIbufRingBytes = kIbufBatchBytes * kGPURingSlots;
inline constexpr std::uint32_t kVtxTransferRingBytes =
    (((kVbufBatchBytes + kGPURingAlign - 1U) & ~(kGPURingAlign - 1U)) +
     ((kIbufBatchBytes + kGPURingAlign - 1U) & ~(kGPURingAlign - 1U))) *
    kGPURingSlots;

inline Uint32 AlignRingBytes(Uint32 bytes) noexcept
{
    return (bytes + kGPURingAlign - 1U) & ~(kGPURingAlign - 1U);
}

inline void AllocGPURingSlot(Uint32 bytes, Uint32 capacity, Uint32& used, bool& needs_cycle,
                             Uint32& out_offset, bool& out_cycle) noexcept
{
    const Uint32 aligned_off = AlignRingBytes(used);
    bool cycle = needs_cycle;
    Uint32 offset = aligned_off;
    if (cycle || offset + bytes > capacity)
    {
        offset = 0U;
        cycle = true;
    }
    used = offset + bytes;
    needs_cycle = false;
    out_offset = offset;
    out_cycle = cycle;
}

GPUContext& ActiveGPU();

inline std::uint8_t Color5To8(unsigned c5)
{
    return static_cast<std::uint8_t>(core::DivRoundNearest(c5 * kChannel8Max, kChannel5Max));
}

inline unsigned Color8To5(unsigned c8)
{
    return core::DivRoundNearest(c8 * kChannel5Max, kChannel8Max);
}

inline std::uint8_t To15BitChannel(std::uint8_t c)
{
    return Color5To8(static_cast<unsigned>(c) >> kColor8To5Shift);
}

inline bool RectsIntersect(const SDL_Rect& a, const SDL_Rect& b)
{
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

inline SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b)
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = a.x < b.x ? a.x : b.x;
    const int y0 = a.y < b.y ? a.y : b.y;
    const int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    const int y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline SDL_Rect ClampToVRAM(const SDL_Rect& r)
{
    const int x0 = core::Clamp(r.x, 0, kVRAMWidth);
    const int y0 = core::Clamp(r.y, 0, kVRAMHeight);
    const int x1 = core::Clamp(r.x + r.w, x0, kVRAMWidth);
    const int y1 = core::Clamp(r.y + r.h, y0, kVRAMHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline std::uint64_t VRAMTileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::Clamp(x0 >> kVRAMTileShift, 0, kVRAMTileCols - 1);
    const int t1 = core::Clamp((x1 - 1) >> kVRAMTileShift, t0, kVRAMTileCols - 1);
    const int count = t1 - t0 + 1;
    if (count >= kVRAMTileCols)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

inline void MarkTileBits(VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = VRAMTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

inline void ClearTileBits(VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = VRAMTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        tiles[static_cast<std::size_t>(row)] &= ~mask;
    }
}

inline bool AreTileBitsSet(const VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = VRAMTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        if ((tiles[static_cast<std::size_t>(row)] & mask) != mask)
        {
            return false;
        }
    }
    return true;
}

inline bool OverlapsTileBits(const VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = VRAMTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        if ((tiles[static_cast<std::size_t>(row)] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

inline bool TilesOverlap(const VRAMTileMask& a, const VRAMTileMask& b) noexcept
{
    for (std::size_t row = 0U; row < kShadowTileRows; ++row)
    {
        if ((a[row] & b[row]) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

SDL_GPUCommandBuffer* AcquireCmd();
void SubmitCmd();
void SubmitCmdAndWait();
void SubmitFrame();
SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format);
void ConfigureVSync();
bool InitGPUDevice(SDL_Window* window, bool headless);
void ShutdownGPUDevice();
void ResetGPUState();
void GPUNotifyWindowResized(int width, int height);
void GPUNotifyDisplayChanged();
void GPUPrepareForSurfaceChange();
void SetHostInitError(std::string_view message);

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels);
void ConvertRgbaToRgb5551(const std::uint8_t* src, std::uint16_t* dst, std::size_t pixels);
bool Rgb24Overlaps(const SDL_Rect& r);
void MarkVRAMDirty(const SDL_Rect& rect);
void InvalidateUploadCache(const SDL_Rect& dirty) noexcept;
[[nodiscard]] bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void ClearUploadCache();
void MarkShadowTilesValid(const SDL_Rect& rect) noexcept;
void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept;
[[nodiscard]] bool AreShadowTilesValid(const SDL_Rect& rect) noexcept;
bool EnsureRgb24Shadow();
void ReleaseRgb24Shadow() noexcept;
bool CreateBuffersAndTextures();
void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b);
void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear);
void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area);
void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src, int dst_x, int dst_y);
std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset);
bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
SDL_GPUTexture* PrepareRgb24();
void HandleRgb24ModeTransition(bool prev_rgb24);
bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out);

void PresentFrame(bool flush_pending = true);

}
}
