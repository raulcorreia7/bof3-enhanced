#pragma once

#include "console/backend.h"
#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "base/math/math.h"
#include "base/memory/cache_pool.h"
#include "base/memory/raii.h"
#include "platform/video/gpu_frame_replay.h"
#include "platform/video/texture_source.h"
#include "platform/video/video.h"
#include "platform/video/weather_particles.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using GPUPacketWord = std::uint32_t;

    void Draw_Reset(void);
    void Draw_DisplayEnable(unsigned int on);
    void Draw_DisplayArea(unsigned int x, unsigned int y);
    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end);
    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end);
    void Draw_SetDisplayMode(const psx::VideoDisplayMode* mode);
    void Draw_SetTexpageMode(const psx::VideoTexpageMode* p);
    void Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                               unsigned int off_y);
    void Draw_SetAreaStart(int x, int y);
    void Draw_SetAreaEnd(int x, int y);
    void Draw_SetOffset(int x, int y);
    int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width);
    void Draw_SetMask(int set_mask, int check_mask);
    void Draw_ClearImage(const psx::VideoRect* rect, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b);
    void Draw_LoadImage(const psx::VideoRect* rect, const GPUPacketWord* p);
    const std::uint16_t* ResolveLoadImageSource(const GPUPacketWord* p);
    void Draw_StoreImage(const psx::VideoRect* rect, GPUPacketWord* p);
    void Draw_MoveImage(const psx::VideoRect* rect, unsigned int x, unsigned int y);
    int Draw_PushPrim(const GPUPacketWord* packets, int max_len, std::uint16_t item_key);
    void Draw_FlushBuffer(void);
    void Draw_ResetBuffer(void);
    int Draw_ExequeSync(void);
    bool InitPlatform(void);
}

// NOLINTEND(readability-identifier-naming)

namespace platform::gfx
{
namespace detail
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

using GPUDeviceHandle = core::memory::UniqueHandle<SDL_GPUDevice, GPUDeviceDeleter>;
using GPUTextureHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GPUBufferHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GPUTransferBufferHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GPUPipelineHandle = core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline,
                                                    SDL_ReleaseGPUGraphicsPipeline>;
using GPUComputePipelineHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUComputePipeline, SDL_ReleaseGPUComputePipeline>;
using GPUShaderHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;
using GPUSamplerHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GPUFenceHandle = core::memory::BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GPUWindowClaimHandle =
    core::memory::BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

class ScopedCopyPass
{
public:
    explicit ScopedCopyPass(SDL_GPUCommandBuffer* cmd) noexcept
        : m_pass(cmd != nullptr ? SDL_BeginGPUCopyPass(cmd) : nullptr)
    {
    }

    ~ScopedCopyPass() noexcept
    {
        if (m_pass != nullptr)
        {
            SDL_EndGPUCopyPass(m_pass);
        }
    }

    ScopedCopyPass(const ScopedCopyPass&) = delete;
    ScopedCopyPass& operator=(const ScopedCopyPass&) = delete;
    ScopedCopyPass(ScopedCopyPass&&) = delete;
    ScopedCopyPass& operator=(ScopedCopyPass&&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return m_pass != nullptr; }

    [[nodiscard]] SDL_GPUCopyPass* Get() const noexcept { return m_pass; }

private:
    SDL_GPUCopyPass* m_pass = nullptr;
};

class ScopedRenderPass
{
public:
    ScopedRenderPass(SDL_GPUCommandBuffer* cmd, const SDL_GPUColorTargetInfo* color_targets,
                     Uint32 num_color_targets,
                     const SDL_GPUDepthStencilTargetInfo* depth_stencil = nullptr) noexcept
        : m_pass(cmd != nullptr
                     ? SDL_BeginGPURenderPass(cmd, color_targets, num_color_targets, depth_stencil)
                     : nullptr)
    {
    }

    ~ScopedRenderPass() noexcept
    {
        if (m_pass != nullptr)
        {
            SDL_EndGPURenderPass(m_pass);
        }
    }

    ScopedRenderPass(const ScopedRenderPass&) = delete;
    ScopedRenderPass& operator=(const ScopedRenderPass&) = delete;
    ScopedRenderPass(ScopedRenderPass&&) = delete;
    ScopedRenderPass& operator=(ScopedRenderPass&&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return m_pass != nullptr; }

    [[nodiscard]] SDL_GPURenderPass* Get() const noexcept { return m_pass; }

private:
    SDL_GPURenderPass* m_pass = nullptr;
};

class ScopedComputePass
{
public:
    ScopedComputePass(SDL_GPUCommandBuffer* cmd,
                      const SDL_GPUStorageTextureReadWriteBinding* storage_texture_bindings,
                      Uint32 num_storage_texture_bindings,
                      const SDL_GPUStorageBufferReadWriteBinding* storage_buffer_bindings = nullptr,
                      Uint32 num_storage_buffer_bindings = 0U) noexcept
        : m_pass(cmd != nullptr ? SDL_BeginGPUComputePass(
                                      cmd, storage_texture_bindings, num_storage_texture_bindings,
                                      storage_buffer_bindings, num_storage_buffer_bindings)
                                : nullptr)
    {
    }

    ~ScopedComputePass() noexcept
    {
        if (m_pass != nullptr)
        {
            SDL_EndGPUComputePass(m_pass);
        }
    }

    ScopedComputePass(const ScopedComputePass&) = delete;
    ScopedComputePass& operator=(const ScopedComputePass&) = delete;
    ScopedComputePass(ScopedComputePass&&) = delete;
    ScopedComputePass& operator=(ScopedComputePass&&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return m_pass != nullptr; }

    [[nodiscard]] SDL_GPUComputePass* Get() const noexcept { return m_pass; }

private:
    SDL_GPUComputePass* m_pass = nullptr;
};

inline constexpr int kVRAMWidth = 1024;
inline constexpr int kVRAMHeight = 512;
inline constexpr std::uint32_t kVRAMBytes =
    static_cast<std::uint32_t>(kVRAMWidth) * kVRAMHeight * 4U;
inline constexpr int kDefaultWindowWidth = 1280;
inline constexpr int kDefaultWindowHeight = 960;
inline constexpr unsigned kMaxInternalRes = 8U;
inline constexpr unsigned kAutoInternalResMax = kMaxInternalRes;
inline constexpr int kVeryLowMemoryMiB = 1536;
inline constexpr unsigned kVeryLowMemoryAutoResMax = 1U;
inline constexpr int kLowMemoryMiB = 4096;
inline constexpr unsigned kLowMemoryAutoResMax = 2U;

[[nodiscard]] constexpr unsigned AutoInternalResCap(int system_ram_mib) noexcept
{
    if (system_ram_mib > 0 && system_ram_mib <= kVeryLowMemoryMiB)
    {
        return kVeryLowMemoryAutoResMax;
    }
    return system_ram_mib <= kLowMemoryMiB ? kLowMemoryAutoResMax : kAutoInternalResMax;
}

inline constexpr unsigned kMaxTextureDim = 16384U;
inline constexpr unsigned kAndroidMaxTextureDim = 4096U;

[[nodiscard]] constexpr unsigned MaxRenderTargetDim(bool is_android) noexcept
{
    return is_android ? kAndroidMaxTextureDim : kMaxTextureDim;
}

[[nodiscard]] constexpr unsigned EffectiveMaxTextureDim() noexcept
{
#ifdef __ANDROID__
    return MaxRenderTargetDim(true);
#else
    return MaxRenderTargetDim(false);
#endif
}

[[nodiscard]] constexpr unsigned ClampWideTargetScale(unsigned requested_scale, int logical_w,
                                                      int logical_h, unsigned tex_limit) noexcept
{
    if (logical_w <= 0 || logical_h <= 0)
    {
        return 1U;
    }
    const unsigned max_fit_w = tex_limit / static_cast<unsigned>(logical_w);
    const unsigned max_fit_h = tex_limit / static_cast<unsigned>(logical_h);
    const unsigned max_fit_scale = std::max(1U, std::min(max_fit_w, max_fit_h));
    return std::min(std::max(1U, requested_scale), max_fit_scale);
}

inline constexpr std::uint32_t kUploadAlign = 16U;
inline constexpr std::uint32_t kGeomAlign = 16U;
inline constexpr std::size_t kMaxVertices = 16384;
inline constexpr std::size_t kMaxIndices = (kMaxVertices / 4) * 6;
inline constexpr std::uint32_t kVbufRingBytes = 2U * 1024U * 1024U;
inline constexpr std::uint32_t kIbufRingBytes = 512U * 1024U;
inline constexpr std::uint32_t kVtxTransferRingBytes = kVbufRingBytes + kIbufRingBytes;
inline constexpr int kVRAMTileShift = 4;
inline constexpr int kVRAMTileCols = kVRAMWidth >> kVRAMTileShift;
inline constexpr int kHwDepthTileShift = 3;
inline constexpr int kHwDepthTileCols = kVRAMWidth >> kHwDepthTileShift;
inline constexpr int kHwDepthTileRows = kVRAMHeight >> kHwDepthTileShift;
inline constexpr std::size_t kHwDepthTileCount =
    static_cast<std::size_t>(kHwDepthTileCols) * static_cast<std::size_t>(kHwDepthTileRows);
inline constexpr std::uint8_t kMaxHwBlendDepth = 8U;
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
inline constexpr double kRefreshTolerance = 0.05;
inline constexpr double kDefaultMonitorHz = 60.0;

inline constexpr std::uint16_t kTpageMask = 0x01FFU;
// The renderer masks out the GP0 dither flag before packing vertex flags.
inline constexpr std::uint16_t kTpageTileSeamBit = 0x0200U;
inline constexpr std::uint16_t kTpageSpriteQuadBit = 0x0400U;
inline constexpr std::uint16_t kTpageSpriteQuadFlipUBit = 0x0800U;
// Reuses kTpageTileSeamBit only when kTpageSpriteQuadBit is set (mutually exclusive with wall
// seams packed by PackTileSeamUv).
inline constexpr std::uint16_t kTpageSpriteQuadClippedBit = kTpageTileSeamBit;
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
inline constexpr std::uint32_t kDefaultTwin = psx::GPURegisters::kDefaultWindow;
inline constexpr unsigned kCoordBits = 11U;
inline constexpr int kChannel5Max = 31;
inline constexpr int kChannel8Max = 255;
inline constexpr int kChannel5Round = 15;
inline constexpr int kChannel8Round = 127;
inline constexpr unsigned kColor8To5Shift = 3U;
inline constexpr std::size_t kAlphaChannel = 3U;
inline constexpr std::size_t kTriVertices = 3U;
inline constexpr std::size_t kQuadVertices = 4U;
inline constexpr std::size_t kTriIndices = 3U;
inline constexpr std::size_t kQuadIndices = 6U;
inline constexpr Uint32 kClearQuadVertices = 4U;
inline constexpr Uint32 kPresentTriangleVertices = 3U;
inline constexpr std::uint32_t kHalfWordMask = 0xFFFFU;
inline constexpr unsigned kHalfWordShift = 16U;
inline constexpr std::uint32_t kByteMask = 0xFFU;
inline constexpr unsigned kByteShift = 8U;
inline constexpr unsigned kTopByteShift = 24U;
inline constexpr unsigned kTwoBitMask = 3U;
inline constexpr std::uint32_t kTileWidthMask = 0x3FFU;
inline constexpr std::uint32_t kTileHeightMask = 0x1FFU;
inline constexpr std::size_t kVRAMPixels = static_cast<std::size_t>(kVRAMWidth) * kVRAMHeight;
inline constexpr std::size_t kVRAMRgb5551Bytes = kVRAMPixels * sizeof(std::uint16_t);
inline constexpr double kMsPerSecond = 1000.0;
inline constexpr double kMicrosPerMs = 1000.0;
inline constexpr std::uint16_t kStpMask = 0x8000U;
inline constexpr std::uint8_t kAlphaThreshold = 0x80U;
inline constexpr std::size_t kTitleCapacity = 256;
inline constexpr int kRgb24BytesPerPixel = 3;
inline constexpr int kRgbaBytesPerPixel = 4;
inline constexpr std::uint32_t kDefaultDisplayWidth = psx::GPURegisters::kDefaultWidth;
inline constexpr std::uint32_t kDefaultDisplayHeight = psx::GPURegisters::kDefaultHeight;
inline constexpr int kWideBaseWidth = 320;
inline constexpr int kWideBaseHeight = 480;
inline constexpr int kOutputFilterMax = static_cast<int>(OutputFilter::PixelArtSmooth);
inline constexpr int kTextureFilterMax = static_cast<int>(TextureFilter::PixelArtSmooth);
inline constexpr int kPostFilterMax = static_cast<int>(PostFilter::SmaaCrtHeavy);
inline constexpr int kPostAaModeMax = static_cast<int>(PostAaMode::Cmaa2);
inline constexpr int kDisplayEffectMax = static_cast<int>(DisplayEffect::CoolShadows);
inline constexpr int kTexturePolicyMax = static_cast<int>(TexturePolicy::Smart);
inline constexpr int kMotionInterpolationModeMax = static_cast<int>(MotionInterpolationMode::Fluid);
inline constexpr int kTextureScaleAlgoMax = static_cast<int>(TextureScaleAlgo::Mmpx);
inline constexpr std::size_t kUpscaleComputePipeCount = 1U;
inline constexpr int kAntiAliasModeMax = static_cast<int>(AntiAliasMode::Ssaa2x);
inline constexpr int kDitherModeMax = static_cast<int>(DitherMode::Deband);
inline constexpr std::size_t kVRAMUploadCacheSlots = 256U;
inline constexpr int kRegionGridCellSize = 64;
inline constexpr int kRegionGridCols = kVRAMWidth / kRegionGridCellSize;
inline constexpr int kRegionGridRows = kVRAMHeight / kRegionGridCellSize;
inline constexpr std::size_t kRegionGridCells =
    static_cast<std::size_t>(kRegionGridCols) * static_cast<std::size_t>(kRegionGridRows);
inline constexpr std::size_t kRegionGridWords = kVRAMUploadCacheSlots / 64U;

struct RegionIndex
{
    using CellMask = std::array<std::uint64_t, kRegionGridWords>;
    std::array<CellMask, kRegionGridCells> cells{};

    [[nodiscard]] static std::size_t CellIndex(int x, int y) noexcept
    {
        const int cx = std::clamp(x / kRegionGridCellSize, 0, kRegionGridCols - 1);
        const int cy = std::clamp(y / kRegionGridCellSize, 0, kRegionGridRows - 1);
        return (static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols)) +
               static_cast<std::size_t>(cx);
    }

    void Insert(std::size_t index, const SDL_Rect& rect) noexcept
    {
        if (rect.w <= 0 || rect.h <= 0)
        {
            return;
        }
        const int x0 = std::clamp(rect.x / kRegionGridCellSize, 0, kRegionGridCols - 1);
        const int x1 =
            std::clamp((rect.x + rect.w - 1) / kRegionGridCellSize, 0, kRegionGridCols - 1);
        const int y0 = std::clamp(rect.y / kRegionGridCellSize, 0, kRegionGridRows - 1);
        const int y1 =
            std::clamp((rect.y + rect.h - 1) / kRegionGridCellSize, 0, kRegionGridRows - 1);
        const std::size_t word = index >> 6U;
        const std::uint64_t bit = 1ULL << (index & 63U);
        for (int cy = y0; cy <= y1; ++cy)
        {
            const std::size_t row =
                static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols);
            for (int cx = x0; cx <= x1; ++cx)
            {
                cells[row + static_cast<std::size_t>(cx)][word] |= bit;
            }
        }
    }

    void Remove(std::size_t index, const SDL_Rect& rect) noexcept
    {
        if (rect.w <= 0 || rect.h <= 0)
        {
            return;
        }
        const int x0 = std::clamp(rect.x / kRegionGridCellSize, 0, kRegionGridCols - 1);
        const int x1 =
            std::clamp((rect.x + rect.w - 1) / kRegionGridCellSize, 0, kRegionGridCols - 1);
        const int y0 = std::clamp(rect.y / kRegionGridCellSize, 0, kRegionGridRows - 1);
        const int y1 =
            std::clamp((rect.y + rect.h - 1) / kRegionGridCellSize, 0, kRegionGridRows - 1);
        const std::size_t word = index >> 6U;
        const std::uint64_t clear_mask = ~(1ULL << (index & 63U));
        for (int cy = y0; cy <= y1; ++cy)
        {
            const std::size_t row =
                static_cast<std::size_t>(cy) * static_cast<std::size_t>(kRegionGridCols);
            for (int cx = x0; cx <= x1; ++cx)
            {
                cells[row + static_cast<std::size_t>(cx)][word] &= clear_mask;
            }
        }
    }

    [[nodiscard]] const CellMask& CellAt(int x, int y) const noexcept
    {
        return cells[CellIndex(x, y)];
    }

    void Clear() noexcept { cells.fill(CellMask{}); }
};

struct PendingTextureUpload
{
    SDL_GPUTexture* texture = nullptr;
    Uint32 offset = 0U;
    Uint32 width = 0U;
    Uint32 height = 0U;
};

struct TextureUploadBatch
{
    SDL_GPUCommandBuffer* cmd = nullptr;
    std::vector<PendingTextureUpload> uploads;
};

inline constexpr std::uint64_t kDefaultTexScaleCacheBudgetBytes = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kShadowTileRows = 32U;
using VRAMTileMask = std::array<std::uint64_t, kShadowTileRows>;
inline constexpr std::size_t kVRAMTileCount =
    static_cast<std::size_t>(kVRAMTileCols) * kShadowTileRows;

enum class PsxBlendMode : std::uint8_t
{
    Opaque = 0U,
    HwAdd = 1U,
    HwAddTex = 2U,
    HwSub = 3U,
    HwMix50 = 4U,
    Software = 5U,
};

inline constexpr std::size_t kPsxBlendPipeCount = 5U;

struct BatchDrawRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    PsxBlendMode blend = PsxBlendMode::Opaque;
    std::uint16_t item_key = 0U;
};

struct TexScaleKey
{
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    std::uint32_t twin = kDefaultTwin;
    std::uint16_t tex_w = 0U;
    std::uint16_t tex_h = 0U;
    std::uint8_t bpp = 0U;
    std::uint8_t scale = 0U;
    std::uint8_t algo = 0U;
    std::uint16_t item_key = 0U;

    [[nodiscard]] bool operator==(const TexScaleKey&) const noexcept = default;
};

struct TexScaleKeyHash
{
    [[nodiscard]] std::size_t operator()(const TexScaleKey& k) const noexcept;
};

struct TexScaleEntry
{
    GPUTextureHandle texture;
    GPUTextureHandle normal_tex;
    GPUTextureHandle orm_tex;
    std::uint64_t bytes = 0U;
    std::uint64_t last_used = 0U;
    std::uint32_t lru_slot = core::cache::CachePool<TexScaleKey>::kInvalid;
    bool authored_brightmap = false;
};

struct BatchTexRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    SDL_GPUTexture* tex = nullptr;
    SDL_GPUTexture* normal_tex = nullptr;
    SDL_GPUTexture* orm_tex = nullptr;
    SDL_Rect texel_rect{0, 0, 0, 0};
    int scale = 0;
    PsxBlendMode blend = PsxBlendMode::Opaque;
    bool authored_brightmap = false;
};

struct BattleActorRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    std::uint8_t role = 0U;
};

enum class PostSlot : std::size_t
{
    Downsample = 0U,
    Chroma,
    Deband,
    Fxaa,
    SmaaEdge,
    SmaaWeight,
    SmaaBlend,
    Cmaa2Edge,
    Cmaa2Blend,
    BloomDown0,
    BloomDown1,
    BloomDown2,
    BloomDown3,
    BloomUp2,
    BloomUp1,
    BloomUp0,
    BloomUp,
    Dof,
    FsrEasu,
    FsrRcas,
    DisplayPre,
    DisplayMid,
    DisplayCrt,
    FsrRcasScreen,
    DisplayCrtHeavy,
    DisplayNtsc,
    DisplayLcd,
    DisplaySelectiveGlow,
    DisplayCoolShadows,
    DisplayHdrOut,
    LightMask,
    LightMidpoint,
    SceneDepth,
    SceneDepthMidpoint,
    MaterialNormal,
    MaterialNormalMidpoint,
    BattleActor,
    BattleActorMidpoint,
    BattleReveal,
    LightScene,
    LightEven,
    LightOdd,
    LightAo,
    LightComposite,
    FieldEffects,
    GameUIPage0,
    GameUIPage1,
    TopFadePage0,
    TopFadePage1,
    LayerComposite,
    LayerCompositeWide,
    WeatherParticle,
    Count,
};

inline constexpr std::size_t kPostSlotCount = static_cast<std::size_t>(PostSlot::Count);
inline constexpr std::size_t kPresentPipelineCacheCount = 2U;

struct PostPassResource
{
    GPUPipelineHandle pipe;
    SDL_GPUTextureFormat pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    const std::uint8_t* pipe_spv = nullptr;
    GPUTextureHandle target;
    SDL_GPUTextureFormat target_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    unsigned target_w = 0;
    unsigned target_h = 0;

    void ResetTarget() noexcept
    {
        target.Reset();
        target_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        target_w = 0;
        target_h = 0;
    }

    void Reset() noexcept
    {
        pipe.Reset();
        pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        pipe_spv = nullptr;
        ResetTarget();
    }
};

// Prime slot count keeps aligned VRAM coordinates spread across the table.
inline constexpr std::size_t kShadowHashSlots = 257U;

struct ShadowHashEntry
{
    SDL_Rect rect{};
    std::uint64_t hash = 0U;
};

struct VRAMUploadEntry
{
    SDL_Rect rect{0, 0, 0, 0};
    std::uint64_t hash = 0U;
    std::uint64_t last_used = 0U;
    bool valid = false;
};

struct ProjectedPoint
{
    float x = 0;
    float y = 0;
    float depth = 0;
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
    ProjectedPoint projected{};
};

static_assert(std::is_trivially_copyable_v<GPUVertex>);

struct FieldMotion
{
    struct PreProjVertex
    {
        float view_x = 0.0F;
        float view_y = 0.0F;
        float view_z = 0.0F;
        float focal = 0.0F;
        float cx = 0.0F;
        float cy = 0.0F;
        bool valid = false;
    };

    // Indices survive vector growth. Zero ends a bucket chain. A page is
    // written once, then consumed by the following page's motion search.
    struct Surface
    {
        std::array<GPUVertex, kQuadVertices> vertices;
        std::array<PreProjVertex, kQuadVertices> preproj{};
        std::uint32_t key;
        std::size_t next;
        std::size_t count;
        std::uint64_t name = 0;
        std::uint32_t part = 0;
        bool matched = false;

        std::span<const GPUVertex> Points() const { return {vertices.data(), count}; }
    };

    struct Anchor
    {
        std::uint64_t name = 0;
        float x = 0.0F;
        float y = 0.0F;
        float world_x = 0.0F;
        float world_y = 0.0F;
        float world_z = 0.0F;
        bool has_world_pos = false;
    };

    struct Page
    {
        struct Corner
        {
            std::uint64_t key;
            std::size_t next;
            std::size_t surface;
            std::size_t index;
        };

        std::vector<Corner> corners;
        std::vector<std::size_t> corner_heads;
        std::vector<Surface> surfaces;
        std::vector<std::size_t> heads;
        std::vector<Anchor> anchors;
        std::size_t remaining = 0;

        void Begin()
        {
            constexpr std::size_t kTypicalSurfaces = 2048U;
            constexpr std::size_t kBucketCount = 2053U;
            corners.clear();
            corners.reserve(kTypicalSurfaces * kQuadVertices);
            corner_heads.assign(kBucketCount, 0U);
            surfaces.clear();
            surfaces.reserve(kTypicalSurfaces);
            heads.assign(kBucketCount, 0U);
            anchors.clear();
            remaining = 0;
        }
    };

    struct MotionDelta
    {
        float from_x = 0.0F;
        float from_y = 0.0F;
        float from_depth = 0.0F;
        float to_x = 0.0F;
        float to_y = 0.0F;
        float to_depth = 0.0F;
        PreProjVertex from_preproj{};
        PreProjVertex to_preproj{};
        float anchor_from_wx = 0.0F;
        float anchor_from_wy = 0.0F;
        float anchor_from_wz = 0.0F;
        float anchor_to_wx = 0.0F;
        float anchor_to_wy = 0.0F;
        float anchor_to_wz = 0.0F;
        bool has_world_anchor = false;
        bool is_overlay = false;
        bool matched = false;
    };

    struct MotionBatch
    {
        std::size_t first_vertex = 0;
        std::size_t vertex_count = 0;
        std::size_t first_index = 0;
        std::size_t index_count = 0;
        std::size_t first_run = 0;
        std::size_t run_count = 0;
        std::size_t first_tex_run = 0;
        std::size_t tex_run_count = 0;
        std::size_t first_actor_run = 0;
        std::size_t actor_run_count = 0;
        SDL_Rect scissor{0, 0, kVRAMWidth, kVRAMHeight};
        int draw_offset_x = 0;
        int draw_offset_y = 0;
        psx::SceneLayer scene_layer = psx::SceneLayer::Inactive;
        bool needs_dst = false;
        bool use_upscaled = false;
        bool clip_to_viewport = false;
        bool set_mask = false;
        bool check_mask = false;
    };

    struct FractionalCameraXform
    {
        std::array<std::array<double, 3U>, 3U> r{};
        double tx = 0.0;
        double ty = 0.0;
        double tz = 0.0;
        float focal = 0.0F;
        float cx = 0.0F;
        float cy = 0.0F;
        bool valid = false;
    };

    struct FractionalFrame
    {
        bool valid = false;
        bool has_light_mask = false;
        bool has_camera_pair = false;
        bool cam_pair_cached = false;
        std::uint8_t clear_r = 0;
        std::uint8_t clear_g = 0;
        std::uint8_t clear_b = 0;
        int extra_cols = 0;
        std::uint64_t tex_cache_gen = 0;
        psx::FieldCameraSnapshot prev_camera{};
        psx::FieldCameraSnapshot cur_camera{};
        FractionalCameraXform prev_cam_xform{};
        FractionalCameraXform cur_cam_xform{};
        std::array<double, 4U> prev_cam_quat{1.0, 0.0, 0.0, 0.0};
        std::array<double, 4U> cur_cam_quat{1.0, 0.0, 0.0, 0.0};
        std::vector<GPUVertex> vertices;
        std::vector<MotionDelta> deltas;
        std::vector<std::uint16_t> indices;
        std::vector<BatchDrawRun> runs;
        std::vector<BatchTexRun> tex_runs;
        std::vector<BattleActorRun> battle_actor_runs;
        std::vector<MotionBatch> batches;
        std::vector<GPUVertex> scratch_vertices;
    };

    // Each camera update prepares packets for the next page flip.
    std::uint64_t draw_tick = 0;
    std::uint64_t queued_tick = 0;
    std::uint64_t last_draw_stride = 2U;
    std::uint64_t last_stride_draw_tick = 0U;
    psx::FieldCameraSnapshot queued_camera{};
    psx::FieldCameraSnapshot prev_camera{};
    psx::FieldCameraSnapshot cur_camera{};
    std::uint64_t prev_epoch = 0U;
    std::uint64_t cur_epoch = 0U;
    bool queued_continuous = false;
    bool tracking = false;
    bool rendering = false;
    bool in_overlay_layer = false;
    int page = -1;
    unsigned width = 0;
    unsigned scale = 0;
    std::array<std::uint64_t, kQuadVertices> sources{};
    std::array<PreProjVertex, kQuadVertices> pending_preproj{};
    psx::PrimitiveOwner owner;
    std::uint32_t owner_part = 0;
    Page previous;
    Page current;
    std::size_t tracked = 0;
    std::size_t matched = 0;
    std::size_t moved = 0;
    std::vector<GPUVertex> vertices;
    std::vector<MotionDelta> batch_deltas;
    FractionalFrame fractional;
    float pending_alpha = 0.0F;
    float rendered_alpha = -1.0F;
    bool fractional_present = true;
    bool target_is_midpoint = false;
    GPUTextureHandle target;
    GPUTextureHandle dst;
    GPUTextureHandle msaa_target;
    GPUTextureHandle msaa_dst;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    SDL_Rect msaa_dirty_rect{0, 0, 0, 0};
    bool msaa_needs_resolve = false;
};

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
    std::uint32_t flags = 0;
    std::uint32_t dither_scale = 1;
    std::int32_t tex_origin_u = 0;
    std::int32_t tex_origin_v = 0;
    std::int32_t tex_width = 0;
    std::int32_t tex_height = 0;
    GlowColors brightmap_keys = {-1, -1, -1, -1};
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
    float dst_w = 0.0F;
    float dst_h = 0.0F;
    float preset = 0.0F;
    float disp_h = 0.0F;
    float disp_w = 0.0F;
    float pad = 0.0F;
};

struct PresentHdrUbo
{
    float swapchain_mode = 0.0F;
    float tonemap_mode = 0.0F;
    float paper_white_nits = 200.0F;
    float peak_nits = 1000.0F;
};

struct FieldUbo
{
    PresentUbo base{};
    float extra_x = 0.0F;
    float extra_y = 0.0F;
    float extra_z = 0.0F;
    float extra_w = 0.0F;
};

struct ReadbackEntry
{
    std::uint32_t offset = 0;
    int w = 0;
    int h = 0;
    GPUPacketWord* dst = nullptr;
};

}

struct TexWindowParams;
class ITextureUpscaler;

namespace detail
{
struct PassSource
{
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect rect{0, 0, 0, 0};
    unsigned tex_w = 0;
    unsigned tex_h = 0;
};

using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using ResolveUpscalerFn = const ITextureUpscaler* (*)(TextureScaleAlgo algo) noexcept;
using PostFilterFn = bool (*)(SDL_GPUCommandBuffer* cmd, PassSource& cur,
                              SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                              const SDL_Rect& dst_rect, PostAaMode post_aa,
                              DisplayEffect disp_effect, int& output_filter,
                              const SDL_Rect& orig_src_rect, int page_y);
}

enum class SurfaceLifecycleState : std::uint8_t
{
    Active = 0,
    Backgrounded = 1,
    ResumePending = 2,
};

enum class DeviceInitState : std::uint8_t
{
    Uninitialized = 0,
    Failed = 1,
    Ready = 2,
};

struct GPUDeviceResources
{
    SDL_Window* window = nullptr;
    platform::gfx::detail::GPUDeviceHandle device;
    platform::gfx::detail::GPUWindowClaimHandle window_claim;
    std::atomic<SurfaceLifecycleState> surface_lifecycle{SurfaceLifecycleState::Active};
    bool swapchain_acquire_warned = false;
    bool headless_mode = false;
    DeviceInitState init_state = DeviceInitState::Uninitialized;

    [[nodiscard]] bool IsReady() const noexcept { return init_state == DeviceInitState::Ready; }

    [[nodiscard]] bool IsDeviceReady() const noexcept { return device && IsReady(); }

    platform::gfx::detail::GPUSamplerHandle sampler;
    platform::gfx::detail::GPUSamplerHandle linear_sampler;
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

    std::array<platform::gfx::detail::GPUPipelineHandle, platform::gfx::detail::kPsxBlendPipeCount>
        psx_pipes{};
    std::array<platform::gfx::detail::GPUPipelineHandle, platform::gfx::detail::kPsxBlendPipeCount>
        psx_msaa_pipes{};
    // 5 exact PS1 affine-transmittance pipelines (RGBA16F) for isolated GameUI / TopFade layers:
    // 0=Opaque, 1=Mix50 (ABR 0), 2=Add (ABR 1), 3=Sub (ABR 2), 4=Add25 (ABR 3).
    std::array<platform::gfx::detail::GPUPipelineHandle, 5U> psx_layer_pipes{};
    platform::gfx::detail::GPUBufferHandle weather_vbuf;
    platform::gfx::detail::GPUBufferHandle weather_ibuf;
    platform::gfx::detail::GPUTransferBufferHandle weather_vtx_transfer;
    platform::gfx::detail::GPUPipelineHandle weather_pipe;
    SDL_GPUTextureFormat weather_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    platform::gfx::detail::GPUPipelineHandle psx_msaa_blend_pipe;
    platform::gfx::detail::GPUPipelineHandle msaa_seed_pipe;
    SDL_GPUSampleCount msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
    platform::gfx::detail::GPUPipelineHandle clear_pipe;
    platform::gfx::detail::GPUPipelineHandle clear_depth_pipe;
    std::array<platform::gfx::detail::GPUPipelineHandle,
               platform::gfx::detail::kPresentPipelineCacheCount>
        present_pipes{};
    std::array<SDL_GPUTextureFormat, platform::gfx::detail::kPresentPipelineCacheCount>
        present_pipe_formats{};
    std::array<platform::gfx::detail::PostPassResource, platform::gfx::detail::kPostSlotCount>
        post_passes{};

    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<platform::gfx::detail::GPUFenceHandle, platform::gfx::detail::kMaxFramesInFlight>
        frame_fences{};
    std::size_t frame_fence_idx = 0;

    std::array<platform::gfx::detail::ReadbackEntry, platform::gfx::detail::kMaxPendingStores>
        readbacks{};
    std::size_t readback_count = 0;
    std::uint32_t readback_used = 0;
    platform::gfx::detail::GPUFenceHandle readback_fence;
};

struct GPUVramTargets
{
    platform::gfx::detail::GPUTextureHandle vram_1x;
    platform::gfx::detail::GPUTextureHandle vram_sample;
    platform::gfx::detail::GPUTextureHandle display_nx;
    platform::gfx::detail::GPUTextureHandle dst_nx;
    unsigned display_nx_scale = 0;
    platform::gfx::detail::GPUTextureHandle msaa_target;
    platform::gfx::detail::GPUTextureHandle msaa_dst;
    SDL_GPUSampleCount msaa_samples = SDL_GPU_SAMPLECOUNT_1;
    unsigned requested_nx_scale = 0;
    SDL_GPUSampleCount requested_samples = SDL_GPU_SAMPLECOUNT_1;
    SDL_Rect msaa_dirty_rect{0, 0, 0, 0};
    bool msaa_needs_resolve = false;

    platform::gfx::detail::GPUTextureHandle wide_target;
    platform::gfx::detail::GPUTextureHandle wide_dst;
    platform::gfx::detail::GPUTextureHandle light_mask_dst;
    unsigned light_mask_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle material_normal_dst;
    unsigned material_normal_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle battle_actor_dst;
    unsigned battle_actor_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle scene_depth_dst;
    unsigned scene_depth_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle depth_fallback_tex;
    SDL_GPUTextureFormat scene_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool scene_depth_mrt_supported = false;
    platform::gfx::detail::GPUTextureHandle normal_fallback_tex;
    platform::gfx::detail::GPUTextureHandle wide_msaa_target;
    platform::gfx::detail::GPUTextureHandle wide_msaa_dst;
    SDL_Rect wide_msaa_dirty_rect{0, 0, 0, 0};
    bool wide_msaa_needs_resolve = false;
    unsigned wide_target_w = 0;
    unsigned wide_target_h = 0;
    unsigned wide_target_scale = 0;
    unsigned wide_requested_w = 0;
    unsigned wide_requested_h = 0;
    SDL_GPUSampleCount wide_requested_samples = SDL_GPU_SAMPLECOUNT_1;

    platform::gfx::detail::GPUTextureHandle present_tex;
    unsigned present_tex_w = 0;
    unsigned present_tex_h = 0;
    platform::gfx::detail::GPUTextureHandle rgb24_tex;
    unsigned rgb24_tex_w = 0;
    unsigned rgb24_tex_h = 0;
    platform::gfx::detail::GPUTextureHandle composite_tex;
    unsigned composite_tex_w = 0;
    unsigned composite_tex_h = 0;
    SDL_GPUTextureFormat composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    platform::gfx::detail::GPUTextureHandle paused_scene_tex;
    unsigned paused_scene_w = 0;
    unsigned paused_scene_h = 0;
    SDL_GPUTextureFormat paused_scene_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint64_t paused_scene_gen = 1U;
    std::uint64_t paused_scene_cached_gen = 0U;
    bool rgb24_dirty = true;
    std::vector<std::uint16_t> rgb24_shadow;
    bool rgb24_shadow_valid = false;

    std::vector<std::uint8_t> vram_rgba_scratch;
    std::array<platform::gfx::detail::VRAMUploadEntry, platform::gfx::detail::kVRAMUploadCacheSlots>
        upload_cache{};
    platform::gfx::detail::RegionIndex region_index{};
    std::array<platform::gfx::detail::ShadowHashEntry, platform::gfx::detail::kShadowHashSlots>
        shadow_hashes{};
    static constexpr std::size_t kVRAMPageSlots = 32U;
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut_row_last_tick{};
    std::array<std::uint8_t, platform::gfx::detail::kVRAMHeight> clut_row_churn{};
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut16_all_stp_mask{};
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut16_all_non_stp_mask{};
    std::array<std::uint64_t, kVRAMPageSlots> page_upload_last_tick{};
    std::array<std::uint8_t, kVRAMPageSlots> page_upload_churn{};
    std::uint64_t upload_cache_clock = 0U;
    std::uint64_t upload_total = 0U;
    std::uint64_t upload_skips = 0U;
    platform::gfx::detail::VRAMTileMask shadow_valid_tiles{};
};

struct GPUBatchState
{
    std::array<platform::gfx::detail::GPUVertex, platform::gfx::detail::kMaxVertices> vertices{};
    std::array<std::uint16_t, platform::gfx::detail::kMaxIndices> indices{};
    std::size_t vertex_count = 0;
    std::size_t index_count = 0;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    bool batch_has_textured_sub = false;
    bool batch_needs_dst = false;
    SDL_Rect pending_box{0, 0, 0, 0};
    SDL_Rect wide_pending_box{0, 0, 0, 0};
    SDL_Rect vram_dirty{0, 0, 0, 0};
    platform::gfx::detail::VRAMTileMask vram_dirty_tiles{};
    platform::gfx::detail::VRAMTileMask batch_sample_tiles{};
    platform::gfx::detail::VRAMTileMask pending_tiles{};
    platform::gfx::detail::VRAMTileMask wide_pending_tiles{};
    std::array<std::uint8_t, platform::gfx::detail::kHwDepthTileCount> hw_blend_depth{};
    SDL_Rect hw_blend_dirty_box{0, 0, 0, 0};
    SDL_Rect wide_hw_blend_dirty_box{0, 0, 0, 0};
    std::vector<platform::gfx::detail::BatchDrawRun> batch_runs;
    std::vector<platform::gfx::detail::BatchTexRun> batch_tex_runs;
    std::vector<platform::gfx::detail::BattleActorRun> battle_actor_runs;
    std::vector<platform::gfx::detail::BatchDrawRun> saved_runs;
    std::vector<platform::gfx::detail::BatchTexRun> saved_tex_runs;
    std::vector<platform::gfx::detail::BattleActorRun> saved_battle_actor_runs;
    bool clip_to_viewport = false;
    SDL_Rect scissor{0, 0, platform::gfx::detail::kVRAMWidth, platform::gfx::detail::kVRAMHeight};
};

struct GPUTexScaleCache
{
    ankerl::unordered_dense::map<platform::gfx::detail::TexScaleKey,
                                 platform::gfx::detail::TexScaleEntry,
                                 platform::gfx::detail::TexScaleKeyHash>
        tex_scale_cache;
    core::cache::CachePool<platform::gfx::detail::TexScaleKey> tex_scale_lru;
    std::uint64_t tex_scale_cache_bytes = 0U;
    std::uint64_t tex_scale_budget_bytes = platform::gfx::detail::kDefaultTexScaleCacheBudgetBytes;
    std::uint64_t tex_scale_clock = 0U;
    std::uint64_t tex_scale_hits = 0U;
    std::uint64_t tex_scale_misses = 0U;
    std::uint64_t tex_scale_evictions = 0U;
    std::uint64_t tex_scale_generation = 0U;
    double tex_scale_upload_us = 0.0;
    std::array<platform::gfx::detail::GPUComputePipelineHandle,
               platform::gfx::detail::kUpscaleComputePipeCount>
        upscale_compute_pipes{};
    std::array<bool, platform::gfx::detail::kUpscaleComputePipeCount> upscale_compute_pipe_failed{};
    platform::gfx::detail::GPUTextureHandle tex_scale_compute_src;
    unsigned tex_scale_compute_src_w = 0U;
    unsigned tex_scale_compute_src_h = 0U;
    std::array<platform::gfx::detail::GPUTextureHandle, 2> tex_scale_compute_mid{};
    std::array<unsigned, 2> tex_scale_compute_mid_w{};
    std::array<unsigned, 2> tex_scale_compute_mid_h{};
    platform::gfx::detail::GPUTransferBufferHandle tex_scale_transfer;
    platform::gfx::detail::TextureUploadBatch upload_batch;
    Uint32 tex_scale_transfer_bytes = 0U;
    Uint32 tex_scale_transfer_used = 0U;
    bool tex_scale_transfer_cycle = true;
    unsigned tex_scale_frame_misses = 0U;
    std::vector<std::uint32_t> tex_scale_src_scratch;
    std::vector<std::uint32_t> tex_scale_mid_scratch;
    std::vector<std::uint32_t> tex_scale_dst_scratch;
    std::vector<std::uint32_t> tex_scale_normal_scratch;
    std::vector<std::uint32_t> tex_scale_orm_scratch;
};

enum class RadianceLightMode : std::uint8_t
{
    Off = 0,
    Curated = 1,
    AllLighting = 2,
};

struct PendingBattleReveal
{
    bool active = false;
    bool midpoint = false;
    std::size_t page = 0U;
    BattleOcclusionMode mode = BattleOcclusionMode::Off;
    gfx::detail::PresentUbo ubo{};
    SDL_GPUTexture* mask = nullptr;
};

struct RenderPassPlanInputs
{
    bool can_light_scene = false;
    bool has_light_sources = false;
    bool has_dynamic_lights = false;
    bool has_material_overrides = false;
    bool has_eye_candy = false;
    bool is_battle_region = false;
    bool has_battle_actor_page = false;
    bool has_weather_particles = false;
    bool rgb24_video = false;
    bool debug_show_vram = false;
    bool can_ssaa_downsample = false;
    bool chroma_smooth = false;
    bool deband = false;
    EffectiveRenderFeatures features{};
    RadianceLightMode radiance_mode = RadianceLightMode::Off;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Off;
    DisplayEffect display_effect = DisplayEffect::None;
    OutputFilter output_filter = OutputFilter::Nearest;
    bool has_layer_overlays = false;
};

struct RenderPassPlan
{
    bool run_composite_lighting = false;
    bool run_field_effects = false;
    bool run_weather_particles = false;
    bool run_ssaa_downsample = false;
    bool run_chroma_smooth = false;
    bool run_deband = false;
    int bloom_level = 0;
    int dof_level = 0;
    DisplayEffect world_stylistic_effect = DisplayEffect::None;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Off;
    PostAaMode post_aa_mode = PostAaMode::None;
    bool run_layer_composite = false;
    DisplayEffect screen_display_effect = DisplayEffect::None;
    bool run_fsr1 = false;
};

[[nodiscard]] constexpr bool IsWorldStylisticDisplayEffect(DisplayEffect effect) noexcept
{
    return effect == DisplayEffect::CoolShadows || effect == DisplayEffect::SelectiveGlow;
}

[[nodiscard]] constexpr RadianceLightMode ResolveRadianceLightMode(int radiance_cascades,
                                                                   bool all_lighting) noexcept
{
    if (radiance_cascades == 0)
    {
        return RadianceLightMode::Off;
    }
    return all_lighting ? RadianceLightMode::AllLighting : RadianceLightMode::Curated;
}

[[nodiscard]] constexpr RenderPassPlan
ResolveSimplePassPlan(const RenderPassPlanInputs& in) noexcept
{
    RenderPassPlan plan{};
    plan.run_chroma_smooth = in.rgb24_video && in.chroma_smooth;
    plan.run_layer_composite = in.has_layer_overlays;
    if (!IsWorldStylisticDisplayEffect(in.display_effect))
    {
        plan.screen_display_effect = in.display_effect;
    }
    plan.run_fsr1 =
        plan.screen_display_effect == DisplayEffect::None && in.output_filter == OutputFilter::Fsr1;
    return plan;
}

[[nodiscard]] constexpr bool ShouldRunCompositeLighting(const RenderPassPlanInputs& in) noexcept
{
    if (!in.can_light_scene)
    {
        return false;
    }
    const bool radiance_active =
        (in.radiance_mode != RadianceLightMode::Off || in.has_dynamic_lights) &&
        (in.has_light_sources || in.radiance_mode == RadianceLightMode::AllLighting);
    const auto& fx = in.features;
    return radiance_active || fx.soft_shadows != 0 || fx.ambient_occlusion != 0 ||
           fx.rim_lighting != 0 || fx.surface_sheen != 0 || in.has_dynamic_lights ||
           in.has_material_overrides || in.has_eye_candy;
}

[[nodiscard]] constexpr RenderPassPlan
ResolveRenderPassPlan(const RenderPassPlanInputs& in) noexcept
{
    if (in.rgb24_video || in.debug_show_vram)
    {
        return ResolveSimplePassPlan(in);
    }
    RenderPassPlan plan{};
    plan.run_composite_lighting = ShouldRunCompositeLighting(in);
    plan.run_field_effects = in.can_light_scene;
    plan.run_weather_particles = in.has_weather_particles;
    plan.run_ssaa_downsample = in.can_ssaa_downsample;
    plan.run_deband = in.deband;
    plan.bloom_level = in.features.bloom;
    plan.dof_level = in.features.depth_of_field;
    plan.world_stylistic_effect =
        IsWorldStylisticDisplayEffect(in.display_effect) ? in.display_effect : DisplayEffect::None;
    plan.screen_display_effect =
        IsWorldStylisticDisplayEffect(in.display_effect) ? DisplayEffect::None : in.display_effect;
    plan.battle_occlusion_mode =
        (in.can_light_scene && in.is_battle_region && in.has_battle_actor_page)
            ? in.battle_occlusion_mode
            : BattleOcclusionMode::Off;
    plan.post_aa_mode = in.features.post_aa_mode;
    plan.run_layer_composite = in.has_layer_overlays;
    plan.run_fsr1 =
        plan.screen_display_effect == DisplayEffect::None && in.output_filter == OutputFilter::Fsr1;
    return plan;
}

enum class OverlayLayerState : std::uint8_t
{
    Empty = 0,
    Cleared = 1,
    Drawn = 2,
};

struct DisplayPageState
{
    FieldEnvironment environment{};
    bool light = false;
    bool light_sources = false;
    bool material_normal = false;
    bool battle_reveal = false;
    bool battle_reveal_midpoint = false;
    bool scene_depth = false;
    bool scene_depth_midpoint = false;
    OverlayLayerState game_ui = OverlayLayerState::Empty;
    OverlayLayerState top_fade = OverlayLayerState::Empty;
    std::optional<std::uint64_t> light_tick;

    [[nodiscard]] bool HasGameUI() const noexcept { return game_ui == OverlayLayerState::Drawn; }

    [[nodiscard]] bool HasTopFade() const noexcept { return top_fade == OverlayLayerState::Drawn; }

    [[nodiscard]] bool HasOverlayLayers() const noexcept { return HasGameUI() || HasTopFade(); }

    [[nodiscard]] bool HasSceneDepth(bool midpoint) const noexcept
    {
        return midpoint ? scene_depth_midpoint : scene_depth;
    }

    [[nodiscard]] bool HasBattleReveal(bool midpoint) const noexcept
    {
        return midpoint ? battle_reveal_midpoint : battle_reveal;
    }

    void ClearOverlayLayers() noexcept
    {
        game_ui = OverlayLayerState::Empty;
        top_fade = OverlayLayerState::Empty;
    }

    void ClearLightAndReveal() noexcept
    {
        light = false;
        battle_reveal = false;
        battle_reveal_midpoint = false;
        light_tick.reset();
    }

    void ClearAuxAttachments() noexcept
    {
        material_normal = false;
        battle_reveal = false;
        battle_reveal_midpoint = false;
        scene_depth = false;
        scene_depth_midpoint = false;
        ClearOverlayLayers();
    }

    void BeginLight(const FieldEnvironment& env, bool has_sources, std::uint64_t tick) noexcept
    {
        environment = env;
        light = true;
        light_sources = has_sources;
        light_tick = tick;
        ClearAuxAttachments();
    }

    void MirrorFrom(const DisplayPageState& src, std::uint64_t tick) noexcept
    {
        environment = src.environment;
        light = true;
        light_sources = src.light_sources;
        material_normal = src.material_normal;
        battle_reveal = src.battle_reveal;
        battle_reveal_midpoint = false;
        scene_depth = src.scene_depth;
        scene_depth_midpoint = false;
        light_tick = tick;
        ClearOverlayLayers();
    }

    void Reset() noexcept { *this = {}; }
};

struct SceneFadeState
{
    static constexpr std::uint64_t kMaxFadeGap = 60U;
    static constexpr float kFadePerTick = 0.125F;
    static constexpr float kTransitionFadeFloor = 0.25F;
    static constexpr float kSuppressBackdropThreshold = 0.05F;

    float value = 1.0F;
    std::uint64_t last_tick = 0U;
    bool active = false;
    SceneEnvironment region = SceneDefault;

    void Reset() noexcept
    {
        value = 1.0F;
        active = false;
    }

    [[nodiscard]] bool IsSuppressingBackdrop() const noexcept
    {
        return active && value <= kSuppressBackdropThreshold;
    }

    float Step(SceneEnvironment next_region, std::uint64_t tick, bool prev_outside,
               bool cur_outside) noexcept
    {
        if (!active)
        {
            value = 1.0F;
            region = next_region;
            last_tick = tick;
            active = true;
            return 1.0F;
        }
        if (tick > last_tick)
        {
            const std::uint64_t dt = tick - last_tick;
            const bool crossed = prev_outside != cur_outside && dt <= kMaxFadeGap;
            value = crossed ? std::min(value, kTransitionFadeFloor)
                            : std::min(1.0F, value + (static_cast<float>(dt) * kFadePerTick));
            last_tick = tick;
            region = next_region;
        }
        else if (tick < last_tick)
        {
            value = 1.0F;
            last_tick = tick;
            region = next_region;
        }
        return value;
    }
};

struct GPUPresentConfig
{
    bool debug_show_vram = false;
    bool present_linear = false;
    int present_shader = static_cast<int>(OutputFilter::Nearest);
    PostFilter post_filter = PostFilter::None;
    PostAaMode post_aa_mode = PostAaMode::None;
    DisplayEffect display_effect = DisplayEffect::None;
    int radiance_cascades = 0;
    int soft_shadows = 0;
    LightControls light_controls;
    FieldEffects field_effects;
    PostEffects post_effects;
    GpuFeatureCapabilities feature_caps{};
    std::array<DisplayPageState, 2> pages{};
    psx::SceneLayer scene_layer = psx::SceneLayer::Inactive;
    psx::DrawBucket draw_bucket = psx::DrawBucket::Unknown;
    LayerIsolationDebugMode layer_isolation_debug = LayerIsolationDebugMode::Composite;
    std::optional<FieldEnvironment> pending_world_env;
    SceneFadeState scene_fade{};

    bool render_overrides_scene = false;
    bool render_overrides_any = false;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Silhouette;
    PendingBattleReveal pending_battle_reveal{};
    SustainedAuraCallback sustained_aura_cb = nullptr;
    float last_weather_cam_x = 0.0F;
    float last_weather_cam_y = 0.0F;
    std::uint16_t last_weather_area_id = 0xFFFFU;
    bool cam_delta_valid = false;

    [[nodiscard]] RadianceLightMode LightMode() const noexcept
    {
        return ResolveRadianceLightMode(radiance_cascades, light_controls.radiance_all_lighting);
    }

    [[nodiscard]] bool BattleRevealEnabled() const noexcept
    {
        return battle_occlusion_mode != BattleOcclusionMode::Off;
    }

    [[nodiscard]] bool BattleRevealActiveFor(SceneEnvironment region) const noexcept
    {
        return BattleRevealEnabled() && (region == SceneBattle || region == SceneOutdoorBattle);
    }

    [[nodiscard]] bool SceneEffectsEnabled() const noexcept
    {
        return radiance_cascades != 0 || soft_shadows != 0 || light_controls.Enabled() ||
               field_effects.surface_sheen != 0 || render_overrides_scene;
    }

    [[nodiscard]] bool LightingEnabled() const noexcept
    {
        return SceneEffectsEnabled() || field_effects.Enabled() || render_overrides_any;
    }

    [[nodiscard]] bool LayerIsolationEligible(bool display_rgb24,
                                              bool has_wide_target) const noexcept
    {
        if (display_rgb24 || debug_show_vram || !has_wide_target ||
            layer_isolation_debug == LayerIsolationDebugMode::Disabled)
        {
            return false;
        }
        return LightingEnabled() || post_aa_mode != PostAaMode::None || post_effects.Enabled() ||
               dither_setting == static_cast<int>(DitherMode::Deband) ||
               layer_isolation_debug != LayerIsolationDebugMode::Composite ||
               HasActiveWeatherParticles(pages[0].environment.area_id) ||
               HasActiveWeatherParticles(pages[1].environment.area_id);
    }

    std::array<int, 4> glow_colors = {-1, -1, -1, -1};
    TexturePolicy texture_policy = TexturePolicy::All;
    AspectMode present_aspect_mode = AspectMode::Fit;
    bool widescreen_auto = false;
    enum class SceneAspectMode : std::uint8_t
    {
        Unscoped = 0,
        ExplicitWide = 1,
        Explicit4x3 = 2,
    };

    struct SceneAspectState
    {
        static constexpr std::uint64_t kWorldFrameLifetime = 4U;

        bool keep_overscan = false;
        SceneAspectMode mode = SceneAspectMode::Unscoped;
        std::optional<std::uint64_t> world_tick_lease;

        [[nodiscard]] bool IsWidescreen(std::uint64_t draw_tick) const noexcept
        {
            if (!keep_overscan || mode == SceneAspectMode::ExplicitWide)
            {
                return true;
            }
            if (mode == SceneAspectMode::Explicit4x3)
            {
                return false;
            }
            return world_tick_lease.has_value() &&
                   draw_tick <= *world_tick_lease + kWorldFrameLifetime;
        }

        // Returns true when transitioning Wide -> 4:3 so the display target rebuilds.
        bool OnSceneLayer(std::uint8_t env_flags, psx::SceneLayer layer, bool display_rgb24,
                          std::uint64_t vblank_tick) noexcept
        {
            if ((env_flags & SceneEnvFlagWidescreenScene) != 0U)
            {
                mode = SceneAspectMode::ExplicitWide;
                return false;
            }
            if ((env_flags & SceneEnvFlagStandard4x3Scene) != 0U)
            {
                const bool was_wide = mode == SceneAspectMode::ExplicitWide;
                mode = SceneAspectMode::Explicit4x3;
                return was_wide;
            }
            if (layer == psx::SceneLayer::World && !display_rgb24)
            {
                OnWorldLease(vblank_tick);
            }
            return false;
        }

        void OnWorldLease(std::uint64_t vblank_tick) noexcept
        {
            if (keep_overscan)
            {
                world_tick_lease = vblank_tick;
            }
        }

        void SetKeepOverscan(bool enabled) noexcept
        {
            keep_overscan = enabled;
            if (!enabled)
            {
                mode = SceneAspectMode::Unscoped;
            }
        }

        void Reset() noexcept
        {
            mode = SceneAspectMode::Unscoped;
            world_tick_lease.reset();
        }
    };

    SceneAspectState scene_aspect{};
    std::optional<int> pending_widescreen_extra_cols;
    std::optional<int> widescreen_preset_mode;
    int present_widescreen_extra_cols = 0;
    std::uint64_t guest_draw_tick = 0;
    int dither_setting = 0;
    bool dither_force_on = false;
    bool color_24bit = false;
    bool chroma_smooth = false;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    int tex_3d_filter = 0;
    int pixel_art_smoothing = 0;
    int texture_scale = 0;
    int texture_scale_algo = static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx);
    bool display_target_dirty = false;
    bool flash_reduction = false;
    float shake_dx = 0.0F;
    float shake_dy = 0.0F;
    float frame_flash_peak = 0.0F;
    float flash_damp_alpha = 0.0F;
    SDL_Rect last_dst_rect{0, 0, 0, 0};

    unsigned grid_src_w = 1;
    unsigned grid_dst_w = 1;
    bool display_pal = false;
    int cur_disp_w = -1;
    int cur_disp_h = -1;
    int disp_v_lines = static_cast<int>(platform::gfx::detail::kDefaultDisplayHeight);

    unsigned internal_res = 1;
    unsigned pending_internal_res = 1;
    int win_w = platform::gfx::detail::kDefaultWindowWidth;
    int win_h = platform::gfx::detail::kDefaultWindowHeight;
    PsyzVsyncMode vsync_mode = PSYZ_VSYNC_AUTO;
    std::optional<PsyzVsyncMode> pending_vsync_mode;

    [[nodiscard]] PsyzVsyncMode EffectiveVsyncMode() const noexcept
    {
        return pending_vsync_mode.value_or(vsync_mode);
    }

    int applied_present_mode = -1;
    int applied_swapchain_composition = -1;
    HdrConfig hdr{};
    HdrSwapchainMode active_hdr_mode = HdrSwapchainMode::Sdr;
    bool use_driver_vsync = false;

    [[nodiscard]] bool HdrActive() const noexcept
    {
        return active_hdr_mode != HdrSwapchainMode::Sdr;
    }

    double target_fps = platform::gfx::detail::kNtscFps;
    double target_frame_us =
        platform::gfx::detail::kMicrosPerSecond / platform::gfx::detail::kNtscFps;
    std::uint64_t perf_freq = 0;
    std::uint64_t last_frame_time = 0;
    std::uint64_t finish_time = 0;
    // Swapchain acquire blocks on vsync; kept out of the frame's draw time.
    std::uint64_t acquire_wait_ticks = 0;
    PsyzVideoStats stats{};
    std::uint32_t frame_batches = 0;
    std::uint32_t frame_triangles = 0;
    std::uint32_t frame_hazard_flushes = 0;
    std::uint32_t last_batches = 0;
    std::uint32_t last_triangles = 0;
    std::uint32_t last_hazard_flushes = 0;
};

struct GPUMotionState
{
    int motion_interpolation_mode = 0;
    bool replay_world_layer = false;
    bool replay_dirty = false;
    platform::gfx::detail::FieldMotion motion;
    platform::gfx::detail::FrameReplayLog frame_replay;
};

struct GPUContext : psx::GPURegisters
{
    std::unique_ptr<ITextureSource> textures;
    std::unique_ptr<IMovieSource> movie;
    std::optional<std::uint64_t> movie_start;
    std::optional<std::uint64_t> movie_tick;

    GPUDeviceResources res;
    GPUVramTargets targets;
    GPUBatchState batch;
    GPUTexScaleCache tex_cache;
    GPUPresentConfig present;
    GPUMotionState motion_state;

    [[nodiscard]] bool SceneEffectsEnabled() const noexcept
    {
        return present.SceneEffectsEnabled();
    }

    [[nodiscard]] bool LightingEnabled() const noexcept { return present.LightingEnabled(); }

    platform::gfx::IOverlayHooks* overlay_hooks = nullptr;
    platform::gfx::detail::DecodePsxFn decode_psx_fn = nullptr;
    platform::gfx::detail::ResolveUpscalerFn resolve_upscaler_fn = nullptr;
    void (*scene_filter_fn)(SDL_GPUCommandBuffer*, platform::gfx::detail::PassSource&) = nullptr;
    void (*layer_composite_fn)(SDL_GPUCommandBuffer*, platform::gfx::detail::PassSource&,
                               const SDL_Rect&, const SDL_Rect&, int) = nullptr;
    void (*flatten_layer_pages_fn)(SDL_GPUCommandBuffer*, std::size_t) = nullptr;
    platform::gfx::detail::PostFilterFn post_filter_fn = nullptr;
    void (*post_warm_fn)() = nullptr;
    void (*gpu_rebuild_fn)(void*) noexcept = nullptr;
    void* gpu_rebuild_user = nullptr;
};

namespace detail
{
GPUContext& ActiveGPU();

struct DrmClientBusy
{
    std::string device;
    std::uint64_t client = 0;
    std::uint64_t busy_ns = 0;
};

using DrmBusyTotals = ankerl::unordered_dense::map<std::string, std::uint64_t>;
[[nodiscard]] std::optional<DrmClientBusy> ParseDrmFdinfo(std::string_view text,
                                                          std::string_view driver);
[[nodiscard]] std::string_view DrmDriverFor(std::string_view sdl_driver) noexcept;
[[nodiscard]] std::optional<float> DrmBusyPercent(const DrmBusyTotals& before,
                                                  const DrmBusyTotals& after,
                                                  std::uint64_t wall_ns) noexcept;
void ResetGPUBusy();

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
    const int rx1 = r.x + r.w;
    const int ry1 = r.y + r.h;
    const int x1 = core::Clamp(rx1, x0, kVRAMWidth);
    const int y1 = core::Clamp(ry1, y0, kVRAMHeight);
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

inline constexpr int kWideTileShift = 5;
inline constexpr int kWideTileMaxWidth = 64 << kWideTileShift;

inline std::uint64_t WideTileRowMask(int x0, int x1) noexcept
{
    const int t0 = x0 >> kWideTileShift;
    const int t1 = (x1 - 1) >> kWideTileShift;
    const int count = t1 - t0 + 1;
    if (count >= 64)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

inline SDL_Rect ClampToWideCanvas(const SDL_Rect& area) noexcept
{
    const int x0 = std::clamp(area.x, 0, kWideTileMaxWidth);
    const int y0 = std::clamp(area.y, 0, kVRAMHeight);
    const int x1 = std::clamp(area.x + area.w, 0, kWideTileMaxWidth);
    const int y1 = std::clamp(area.y + area.h, 0, kVRAMHeight);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

inline void MarkWideTileBits(VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToWideCanvas(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = WideTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

inline bool OverlapsWideTileBits(const VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToWideCanvas(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = WideTileRowMask(c.x, c.x + c.w);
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

inline void MarkTileBitsWrappedX(VRAMTileMask& tiles, const SDL_Rect& rect) noexcept
{
    MarkTileBits(tiles, rect);
    if (rect.x + rect.w > kVRAMWidth)
    {
        MarkTileBits(tiles, {0, rect.y, rect.x + rect.w - kVRAMWidth, rect.h});
    }
}

inline bool OverlapsTileBitsWrappedX(const VRAMTileMask& tiles, const SDL_Rect& rect) noexcept
{
    if (OverlapsTileBits(tiles, rect))
    {
        return true;
    }
    if (rect.x + rect.w > kVRAMWidth)
    {
        return OverlapsTileBits(tiles, {0, rect.y, rect.x + rect.w - kVRAMWidth, rect.h});
    }
    return false;
}

inline SDL_Rect ScaleRect(const SDL_Rect& r, unsigned scale)
{
    const int n = static_cast<int>(scale);
    return {r.x * n, r.y * n, r.w * n, r.h * n};
}

inline void MarkMsaaDirtyRect(SDL_Rect& dirty_rect, const SDL_Rect& area) noexcept
{
    if (area.w > 0 && area.h > 0)
    {
        dirty_rect = UnionRect(dirty_rect, area);
    }
}

void ResetGeometryRingCursors() noexcept;
void AllocGPURingSlot(Uint32 bytes, Uint32 capacity, Uint32& used, bool& needs_cycle,
                      Uint32& out_offset, bool& out_cycle) noexcept;
void ResetHwBlendDepth(const SDL_Rect& area) noexcept;
void ClearAllHwBlendDepth() noexcept;
void SeedMsaaTargetRect(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* resolved_tex,
                        SDL_GPUTexture* msaa_tex, unsigned target_w, unsigned target_h,
                        SDL_Rect& dirty_rect);
void ResolveMsaaTargetIfNeeded(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* msaa_tex,
                               SDL_GPUTexture* resolved_tex, unsigned target_w, unsigned target_h,
                               SDL_Rect& dirty_rect, bool& needs_resolve);

inline void InvalidatePausedSceneCache() noexcept
{
    ++ActiveGPU().targets.paused_scene_gen;
}

void ResolveAllActiveMsaaTargets(SDL_GPUCommandBuffer* cmd);
void ResolvePresentedMsaaTarget(SDL_GPUCommandBuffer* cmd, bool midpoint, bool wide);

SDL_GPUCommandBuffer* AcquireCmd();
void SubmitCmd();
void SubmitCmdAndWait();
void WaitGPUIdle();
void SubmitFrame();
SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format);
SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers = 1U, std::uint32_t ubos = 1U);
SDL_GPUTexture*
EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h,
                 SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
[[nodiscard]] SDL_GPUTextureFormat SelectLinearLightFormat(bool supports_hdr_float) noexcept;
[[nodiscard]] SDL_GPUTextureFormat LinearLightFormat() noexcept;
[[nodiscard]] GpuFeatureTier ClassifyGpuTier(const GpuFeatureCapabilities& caps) noexcept;
[[nodiscard]] bool HasApplicableSceneLightSources(const FieldEnvironment& env) noexcept;

[[nodiscard]] constexpr bool ShouldWarmDeferredPipelines(bool is_android,
                                                         GpuFeatureTier tier) noexcept
{
    return !is_android && tier != GpuFeatureTier::Basic;
}

PostPassResource& PostPass(PostSlot slot) noexcept;
void ReleaseUnusedPostPasses();
bool EnsureMsaaPipelines(SDL_GPUSampleCount samples);
void ReleaseMsaaPipelines();
[[nodiscard]] SDL_GPUSampleCount ResolveMsaaSampleCount() noexcept;
[[nodiscard]] bool HasDisplayTarget() noexcept;
[[nodiscard]] unsigned ActiveRenderScale() noexcept;
[[nodiscard]] bool NeedsDisplayTarget(unsigned logical_res) noexcept;
[[nodiscard]] unsigned TargetRenderScaleFor(unsigned logical_res) noexcept;
[[nodiscard]] unsigned SampleCountMultiplier(SDL_GPUSampleCount samples) noexcept;
SDL_GPUTexture*
CreateMsaaTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h, SDL_GPUTextureFormat format,
                    SDL_GPUSampleCount samples,
                    SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
void ConfigureVSync(double target_fps);
[[nodiscard]] double DetectDisplayRefreshHz();
void NotifyGPURebuild() noexcept;
[[nodiscard]] bool IsOutside(SceneEnvironment region);
void UpdateTargetFramerate(double fps);
void ApplyPendingDisplaySettings();
void ApplyDisplayPendingChanges();
void ApplyPendingWidescreen();
void SyncLiveWidescreenForSwapchain(int sc_w, int sc_h);
[[nodiscard]] bool CanDropDisplayTargetsForWide() noexcept;
[[nodiscard]] float DayPhaseNorm(const FieldEnvironment& field, const FieldEffects& effects);
[[nodiscard]] unsigned DayPhase(const FieldEnvironment& field, const FieldEffects& effects);
[[nodiscard]] unsigned EnvironmentFlags(const FieldEnvironment& field, const FieldEffects& effects);
[[nodiscard]] psx::PrimitiveOwner ResolvePrimitiveOwner(const GPUPacketWord* packets);

inline bool IsBattleRegion(SceneEnvironment region) noexcept
{
    return region == SceneBattle || region == SceneOutdoorBattle;
}

inline std::size_t DisplayPageIndex(int y) noexcept
{
    return static_cast<std::size_t>(std::clamp(y / (kWideBaseHeight / 2), 0, 1));
}

inline int ComputeRenderExtraCols(int present_extra, bool keep_overscan, bool software) noexcept
{
    if (software)
    {
        return 0;
    }
    if (keep_overscan)
    {
        return psx::kMaxWidescreenRenderExtraCols;
    }
    if (present_extra > 0)
    {
        return std::min(present_extra + psx::kWidescreenRenderGuardCols,
                        psx::kMaxWidescreenRenderExtraCols);
    }
    return 0;
}

void ClearLightPages() noexcept;
void PrepareLightPipeline(PostPassResource& slot);
void ClearPostPage(PostSlot slot, unsigned width, const SDL_Rect& clear);
void ActivateWorldLightPage(FieldEnvironment environment);
void SetSceneLayerNow(psx::SceneLayer layer, FieldEnvironment environment);
void SetDrawBucketNow(psx::DrawBucket bucket);
bool EnsureLayerPipelines();
bool EnsureWeatherPipeline(SDL_GPUTextureFormat target_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
bool ClearLayerTargetPage(PostSlot slot, unsigned width, unsigned height,
                          SDL_GPUCommandBuffer* cmd);
void SetViewportClipNow(bool enabled);
[[nodiscard]] bool IsWidescreenScene() noexcept;
[[nodiscard]] PresentRect DrawableSafeArea(int width, int height) noexcept;
bool InitGPUDevice(SDL_Window* window, bool headless);
void ShutdownGPUDevice();
void ResetGPUState();
void GPUNotifyWindowResized(int width, int height);
void GPUNotifyDisplayChanged();
void GPUNotifyLifecycleEvent(bool entering_background);
void ConsumePendingSurfaceResume();
void GPUPrepareForSurfaceChange();
void SetHostInitError(std::string_view message);

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels);
void ConvertRgb5551ToRgbaScalar(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels);
void ConvertRgbaToRgb5551Le16(const std::uint8_t* src, std::uint8_t* dst_le16, std::size_t pixels);
void ConvertRgbaToRgb5551Le16Scalar(const std::uint8_t* src, std::uint8_t* dst_le16,
                                    std::size_t pixels);
[[nodiscard]] const char* ActiveVRAMSimdName() noexcept;
void UpdateRgb24ShadowFill(const SDL_Rect& area, std::uint16_t word);
void ConvertRgbaToRgb5551(const std::uint8_t* src, std::uint16_t* dst, std::size_t pixels);
bool Rgb24Overlaps(const SDL_Rect& r);
void MarkVRAMDirty(const SDL_Rect& rect);
void NoteClutRowUpload(const SDL_Rect& area) noexcept;
void NoteTexturePageUpload(const SDL_Rect& area) noexcept;
void InvalidateUploadCache(const SDL_Rect& dirty) noexcept;
[[nodiscard]] bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void ClearUploadCache();
void MarkShadowTilesValid(const SDL_Rect& rect) noexcept;
void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept;
[[nodiscard]] bool AreShadowTilesValid(const SDL_Rect& rect) noexcept;
void ReleaseTexScaleCache(bool gpu_already_idle = false);
void ResetTexScaleTransferCursor() noexcept;
void FlushTextureUploadBatch(SDL_GPUCommandBuffer* cmd = nullptr) noexcept;
void WarmUpscaleComputePipes();
void PrepareBatchTexScaleRuns(SDL_GPUCommandBuffer* cmd);
[[nodiscard]] int NormalizeTextureScale(int scale) noexcept;
bool EnsureRgb24Shadow();
void ReleaseRgb24Shadow() noexcept;
bool CreateBuffersAndTextures();
bool EnsureDstNx();
void ReleaseDisplayTargets();
void ReleaseScaledTargets();
[[nodiscard]] int WideLogicalWidth() noexcept;
[[nodiscard]] bool IsMainDisplayScissor(const SDL_Rect& sc) noexcept;
[[nodiscard]] bool IsFullWidthMainDisplayScissor(const SDL_Rect& sc) noexcept;

[[nodiscard]] SDL_Rect WideScissorRect(const SDL_Rect& sc, int extra_cols) noexcept;
[[nodiscard]] SDL_Rect ClampToWide(const SDL_Rect& r) noexcept;
bool EnsureWideTarget(bool seed_from_vram = true);
bool EnsureWideDst();
void ReleaseWideTargets();
void SyncVRAMDisplayBuffersToWide();
[[nodiscard]] bool WidePresentActive() noexcept;
[[nodiscard]] int EffectiveDisplayWidth() noexcept;
[[nodiscard]] bool IsInternalResUpToDate(unsigned next_logical, unsigned next_render,
                                         SDL_GPUSampleCount next_samples, bool wide_only) noexcept;
void ApplyPendingInternalRes();

struct RasterSettings
{
    unsigned internal_res = 1;
    unsigned display_scale = 0;
    SDL_GPUSampleCount msaa_samples = SDL_GPU_SAMPLECOUNT_1;
    unsigned wide_scale = 0;
    int extra_cols = 0;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    int tex_3d_filter = 0;
    TexturePolicy texture_policy = TexturePolicy::All;
    int texture_scale = 0;
    int texture_scale_algo = static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx);
    int dither_setting = 0;
    bool color_24bit = false;
    bool lighting_enabled = false;
    bool scene_effects_enabled = false;
    FieldEffects field_effects{};

    [[nodiscard]] bool operator==(const RasterSettings&) const noexcept = default;
};

[[nodiscard]] RasterSettings CurrentRasterSettings() noexcept;
void ReplayRecordedFrames();
void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b);
void FillTargetRectWithPipe(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                            const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                            SDL_GPUGraphicsPipeline* pipe_override);
void ClearSceneDepthPage(PostSlot slot, unsigned width, const SDL_Rect& clear);
SDL_GPUTexture* EnsureSceneDepthDst(unsigned width);
void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear = false);
void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area);
void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src, int dst_x, int dst_y);
std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset);
bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect);
void EnsurePresentTexture(unsigned w, unsigned h);
SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
SDL_GPUTexture* PrepareRgb24();
bool UploadMoviePixels(SDL_GPUTexture* texture, const MovieFrame& frame);
void HandleRgb24ModeTransition(bool prev_rgb24);
bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out);

unsigned char* AllocRgb24Region(int x, int y, int w, int h);
void DrawFullscreenPassUbo(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                           SDL_GPUTexture* target_tex, bool clear_target,
                           const SDL_Rect& viewport_rect,
                           std::span<const SDL_GPUTextureSamplerBinding> bindings, const void* ubo,
                           Uint32 ubo_size, bool cycle_target = false);
void DrawFullscreenPassUbos(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                            SDL_GPUTexture* target_tex, bool clear_target,
                            const SDL_Rect& viewport_rect,
                            std::span<const SDL_GPUTextureSamplerBinding> bindings,
                            const void* ubo0, Uint32 ubo0_size, const void* ubo1, Uint32 ubo1_size,
                            bool cycle_target = false);
void DrawFullscreenPassBindings(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                                SDL_GPUTexture* target_tex, bool clear_target,
                                const SDL_Rect& viewport_rect,
                                std::span<const SDL_GPUTextureSamplerBinding> bindings,
                                const PresentUbo& ubo, bool cycle_target = false);
void DrawFullscreenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                        SDL_GPUTexture* target_tex, bool clear_target,
                        const SDL_Rect& viewport_rect, SDL_GPUTexture* src_tex,
                        const PresentUbo& ubo, bool cycle_target = false);
PresentUbo MakePresentUbo(const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                          const SDL_Rect& dst_rect, float param0) noexcept;

struct BatchTargetSpec
{
    SDL_GPUTexture* target = nullptr;
    SDL_GPUTexture* dst_tex = nullptr;
    SDL_GPUTexture* msaa_target = nullptr;
    SDL_GPUTexture* msaa_dst_tex = nullptr;
    SDL_Rect* msaa_dirty_rect = nullptr;
    bool* msaa_needs_resolve = nullptr;
    Uint32 vbuf_offset = 0U;
    Uint32 ibuf_offset = 0U;
    unsigned scale = 1U;
    int offset_x_extra = 0;
    int offset_y_extra = 0;
    int target_w = kVRAMWidth;
    int target_h = kVRAMHeight;
    SDL_Rect scissor_1x{0, 0, 0, 0};
    bool use_upscaled = false;
    bool canonical = false;
    bool needs_dst = false;
    bool layer_pass = false;
    SDL_GPUGraphicsPipeline* light_mask = nullptr;
    SDL_GPUTexture* depth_target = nullptr;
    SDL_GPUGraphicsPipeline* material_normal = nullptr;
    SDL_GPUGraphicsPipeline* battle_actor = nullptr;
    float units_per_pixel = 1.0F;
};

void DispatchBattleActor(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units);

void UpdateClutStpMaskFromLoad(const psx::VideoRect& rect, const SDL_Rect& area,
                               const std::uint16_t* src_words) noexcept;
void InvalidateClutStpMask(const SDL_Rect& area) noexcept;
void RebuildClutStpMaskFromVram(std::span<const std::uint8_t> vram_le16) noexcept;
[[nodiscard]] bool IsHwBlendMode(PsxBlendMode mode) noexcept;
void DrawBatchToTarget(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec);
[[nodiscard]] SDL_Rect VerticesBoundsInClip(const GPUVertex* verts, std::size_t count,
                                            int offset_x_extra, const SDL_Rect& clip,
                                            int units = 1);
[[nodiscard]] SDL_Rect BatchWideClip(int extra) noexcept;
void RecordHwBlendDepth(const SDL_Rect& box, const SDL_Rect& wide_box) noexcept;
[[nodiscard]] PsxBlendMode ResolveBlendMode(bool is_textured, bool is_semi, std::uint16_t tpage,
                                            std::uint16_t clut, const SDL_Rect& box);
void FlushForHazard(bool is_textured, PsxBlendMode blend, std::uint16_t tpage, std::uint16_t clut,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::size_t need_verts,
                    std::size_t need_indices);
void AppendVertices(const GPUVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, PsxBlendMode blend,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::uint16_t item_key = 0U,
                    bool force_passthrough = false);
void CommitPrimitive(const std::array<GPUVertex, kQuadVertices>& vertices, std::size_t n_verts,
                     const std::uint16_t* idx, std::size_t n_idx, bool textured, bool semi,
                     std::uint16_t tpage, std::uint16_t clut, std::uint16_t item_key = 0U);
void PlanSingleDstCopy(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUTexture* dst_tex,
                       SDL_GPUTexture* msaa_target, SDL_GPUTexture* msaa_dst, unsigned tw,
                       unsigned th, const SDL_Rect& copy_rect, SDL_Rect& msaa_dirty_rect,
                       bool& msaa_needs_resolve, SDL_GPUTexture*& out_src,
                       SDL_GPUTexture*& out_dst);
void DispatchLightMask(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units);
void DispatchMaterialNormal(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units);

void TrackFieldVertices(const GPUVertex* verts, std::size_t count, bool textured);
void DrawFieldMidpoint(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_upscaled);
[[nodiscard]] bool CanPresentFieldMotion(const GPUContext& gpu, float& out_alpha) noexcept;
void PrepareFractionalMotionForPresent(SDL_GPUCommandBuffer* cmd);

int PushPolygon(const GPUPacketWord* packets, int max_len, std::uint8_t code);
int PushLine(const GPUPacketWord* packets, int max_len, std::uint8_t code);
int PushTile(const GPUPacketWord* packets, int max_len, std::uint8_t code, std::uint16_t item_key);
[[nodiscard]] std::uint16_t SpriteQuadFlags(const std::array<GPUVertex, kQuadVertices>& verts,
                                            std::uint16_t tpage) noexcept;
[[nodiscard]] SDL_Rect IsolatedSpriteRect(const GPUVertex& v) noexcept;

} // namespace detail
} // namespace platform::gfx
