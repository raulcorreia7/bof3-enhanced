#pragma once

#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/cache_pool.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/video/gpu_frame_replay.h"
#include "engine/platform/video/sdl/gpu_policy.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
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

// Both texture kernels read a sampled image and write an RGBA8 storage image.
// An unavailable pipeline keeps its CPU or full-ray fallback until shader reload.
struct TextureComputePipeline
{
    static constexpr SDL_GPUTextureUsageFlags kUsage =
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
    GPUComputePipelineHandle pipeline;
    bool attempted = false;

    [[nodiscard]] SDL_GPUComputePipeline* Resolve(std::string_view stem,
                                                  std::span<const std::uint8_t> shader,
                                                  Uint32 group_x, Uint32 group_y, Uint32 uniforms,
                                                  Uint32 samplers = 1U);
};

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
inline constexpr unsigned kHandheldAutoResMax = 2U;

[[nodiscard]] constexpr unsigned AutoInternalResCap(int system_ram_mib,
                                                    bool constrained_apu = false,
                                                    bool is_software = false) noexcept
{
    if (is_software)
    {
        return kVeryLowMemoryAutoResMax;
    }
    unsigned cap = kAutoInternalResMax;
    if (system_ram_mib > 0 && system_ram_mib <= kVeryLowMemoryMiB)
    {
        cap = kVeryLowMemoryAutoResMax;
    }
    else if (system_ram_mib <= kLowMemoryMiB)
    {
        cap = kLowMemoryAutoResMax;
    }
    return constrained_apu && cap > kHandheldAutoResMax ? kHandheldAutoResMax : cap;
}

inline constexpr unsigned kMaxTextureDim = 16384U;
inline constexpr unsigned kAndroidMaxTextureDim = 4096U;
// SwiftShader accepts 16K sampled images, but limits framebuffer attachments to 8K.
inline constexpr unsigned kSwiftShaderMaxTargetDim = 8192U;

[[nodiscard]] constexpr unsigned MaxRenderTargetDim(bool is_android,
                                                    bool swiftshader = false) noexcept
{
    if (is_android)
    {
        return ResolveGpuPlatformPolicy(true).max_render_target_dim;
    }
    return swiftshader ? kSwiftShaderMaxTargetDim
                       : ResolveGpuPlatformPolicy(false).max_render_target_dim;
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
// Only polygon sprite quads use the flip bit. A rectangle can use the
// same lane to exclude a presentation-only cell from the canonical VRAM.
inline constexpr std::uint16_t kTpageExtraCellBit = kTpageSpriteQuadFlipUBit;
// Reuses kTpageTileSeamBit only when kTpageSpriteQuadBit is set (mutually exclusive with wall
// seams packed by PackTileSeamUv).
inline constexpr std::uint16_t kTpageSpriteQuadClippedBit = kTpageTileSeamBit;
inline constexpr std::uint16_t kTpageCanDitherBit = 0x1000U;
inline constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
// Battle washes and rays share the flip lane only with sprites and extra map cells.
inline constexpr std::uint16_t kTpageSpellWashMask = kTpagePolygonBit | kTpageSpriteQuadFlipUBit;
// Texture motion and wall wedges are exclusive. A decal is a regular polygon,
// never a sprite or an untextured spell wash.
inline constexpr std::uint16_t kTpageDecalMask = kTpageTileSeamBit | kTpageSpriteQuadFlipUBit;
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

    void Insert(std::size_t index, const SDL_Rect& rect) noexcept;
    void Remove(std::size_t index, const SDL_Rect& rect) noexcept;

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

struct GpuExecutionPolicy
{
    unsigned auto_res_cap = kAutoInternalResMax;
    unsigned texture_misses = 2U;
    std::uint64_t texture_budget = kDefaultTexScaleCacheBudgetBytes;
    float trace_steps = 8.0F;
    bool cycle_transient_targets = true;
    bool compact_post = true;
    bool low_power_terrain = false;
    SDL_GPUTextureFormat edge_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
};

[[nodiscard]] constexpr GpuExecutionPolicy
ResolveGpuExecutionPolicy(const GpuFeatureCapabilities& caps, int ram_mib) noexcept
{
    constexpr auto kMiB = 1024ULL * 1024ULL;
    const bool basic = caps.tier == GpuFeatureTier::Basic || caps.adapter == GpuAdapterClass::Basic;
    const bool shared = caps.UsesSharedMemoryPolicy();
    const bool performance_apu = caps.adapter == GpuAdapterClass::PerformanceApu;
    const bool compact = shared || basic || caps.tier == GpuFeatureTier::Standard;
    const bool ultra = caps.tier == GpuFeatureTier::Ultra;
    const unsigned cap = AutoInternalResCap(ram_mib, shared && !performance_apu, caps.is_software);
    const bool low_ram = ram_mib > 0 && ram_mib <= kLowMemoryMiB;
    const unsigned max_res = basic ? 1U : (performance_apu ? 4U : kAutoInternalResMax);
    const bool full_quality = !compact || performance_apu;
    return {
        .auto_res_cap = std::min(cap, max_res),
        .texture_misses = basic ? 1U : (full_quality ? (ultra ? 8U : 4U) : 2U),
        .texture_budget = basic || low_ram
                              ? 16U * kMiB
                              : (shared ? 32U * kMiB : kDefaultTexScaleCacheBudgetBytes),
        .trace_steps = full_quality ? (ultra ? 16.0F : 12.0F) : 8.0F,
        .cycle_transient_targets = !shared && !basic && !low_ram,
        .compact_post = compact,
        .low_power_terrain = shared && !performance_apu,
        .edge_format = caps.supports_rg8_target ? SDL_GPU_TEXTUREFORMAT_R8G8_UNORM
                                                : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
    };
}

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

struct SpriteDraw
{
    std::uint32_t id = 0;
    psx::SpriteCell parent{};
    psx::SpriteFade fade{};
    bool indexed = false;
    std::uint64_t owner = 0;

    void BindOwner(bool semi, bool quad) noexcept;
};

struct BatchDrawRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    PsxBlendMode blend = PsxBlendMode::Opaque;
    std::uint16_t item_key = 0U;
    SpriteDraw sprite{};
};

struct SpriteExtCacheKey
{
    std::uint32_t id = 0U;
    bool use_4x = false;
    std::uint64_t palette = 0;
    std::uint64_t source_palette = 0;
    psx::SpriteFade fade{};
    psx::HiddenSlots hidden{};

    [[nodiscard]] bool operator==(const SpriteExtCacheKey&) const noexcept = default;
};

struct SpriteExtCacheKeyHash
{
    [[nodiscard]] std::size_t operator()(const SpriteExtCacheKey& k) const noexcept
    {
        return ((static_cast<std::size_t>(k.id) << 1U) | (k.use_4x ? 1UZ : 0UZ)) ^
               static_cast<std::size_t>(k.palette ^ k.source_palette);
    }
};

struct SpriteExtCacheEntry
{
    GPUTextureHandle texture;
    int tex_scale = 0;
    int logical_w = 0;
    int logical_h = 0;
};

struct TexScaleKey
{
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    std::uint64_t source_palette = 0U;
    psx::SpriteFade fade{};
    std::uint32_t twin = kDefaultTwin;
    std::uint16_t tex_w = 0U;
    std::uint16_t tex_h = 0U;
    std::uint8_t bpp = 0U;
    std::uint8_t scale = 0U;
    std::uint8_t algo = 0U;
    std::uint16_t item_key = 0U;
    psx::HiddenSlots hidden{};
    bool pose = false;

    [[nodiscard]] bool operator==(const TexScaleKey&) const noexcept = default;
};

struct TexScaleKeyHash
{
    [[nodiscard]] std::size_t operator()(const TexScaleKey& k) const noexcept;
};

struct UpscaleScratch
{
    GPUTextureHandle texture;
    unsigned width = 0U;
    unsigned height = 0U;
};

struct TexScaleEntry
{
    GPUTextureHandle texture;
    GPUTextureHandle normal_tex;
    GPUTextureHandle orm_tex;
    std::uint64_t bytes = 0U;
    std::uint64_t last_used = 0U;
    std::uint32_t lru_slot = core::cache::CachePool<TexScaleKey>::kInvalid;
    // One texel at each native UV, matching the light mask's center sample.
    // The pinned allocation stays valid when the flat cache relocates its entries.
    std::vector<std::uint32_t> emission;
    bool generated = false;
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
    std::span<const std::uint32_t> emission{};
    bool generated = false;
    bool sprite = false;
    bool pose = false;
    SDL_GPUTexture* parent_emission = nullptr;
};

struct BattleActorRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    std::uint8_t role = 0U;
    bool sprite = false;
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
    FacetComposite,
    WeatherParticle,
    LightVis,
    SurfaceAux,
    SurfaceAuxMidpoint,
    BloomExcess,
    SoleContactH,
    SoleContactV,
    AuraSeed,
    AuraFieldH,
    AuraFieldV,
    PingPongA,
    PingPongB,
    Count,
};

inline constexpr std::size_t kPostSlotCount = static_cast<std::size_t>(PostSlot::Count);
inline constexpr std::size_t kPresentPipelineCacheCount = 2U;
inline constexpr std::size_t kMaxColorTargets = 4U;
inline constexpr std::size_t kMaxExtraColorTargets = kMaxColorTargets - 1U;
inline constexpr std::size_t kMaxFragmentUboSlots = 4U;

struct PostPassResource
{
    GPUPipelineHandle pipe;
    SDL_GPUTextureFormat pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::array<SDL_GPUTextureFormat, kMaxExtraColorTargets> pipe_extra_formats = {
        SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_TEXTUREFORMAT_INVALID,
        SDL_GPU_TEXTUREFORMAT_INVALID};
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
        pipe_extra_formats.fill(SDL_GPU_TEXTUREFORMAT_INVALID);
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
    // On a draw vertex, positive values enable perspective. Zero keeps integer
    // XY, -1 selects subpixel XY and values below -1 carry a flat actor's foot Z.
    float depth = 0;
};

enum class FixtureKind : std::uint8_t
{
    None,
    Wick,
    Post,
    Lamp,
    Camp,
    Brazier,
    Campfire,
    Hearth,
    Sconce,
    SplitSconce,
    Beacon,
    Lantern,
    Chrysm,
    Shard,
    Seal,
    Cage,
};

// Radius of the light in units of the glass half-width. A cage reaches
// the landing below it even when the adjacent timber wall has no post.
inline constexpr float kCageRange = 15.0F;

struct FixturePose
{
    ProjectedPoint source{};
    ProjectedPoint foot{};
    float radius = 0.0F;
};

struct GPUVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::int16_t pose_u = -1;
    std::int16_t pose_v = -1;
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
    float actor_height = 0.0F;
    psx::HiddenSlots hidden{};
    psx::HiddenSlots shadow{};
};

static_assert(std::is_trivially_copyable_v<GPUVertex>);

} // namespace detail

} // namespace platform::gfx
