#pragma once

#include "engine/platform/video/gpu_busy_probe.h"
#include "engine/platform/video/sdl/gpu_policy.h"
#include "engine/platform/video/sdl/sdl_handles.h"
#include "engine/platform/video/sdl/sdl_passes.h"
#include "engine/platform/video/sdl/sdl_state.h"

#include <array>
#include <cmath>

namespace platform::gfx
{
struct RenderDynamicLight;
struct RenderVRAMLightRule;

namespace detail
{
GPUContext& ActiveGPU();
void InvalidatePresentationAssets();
GpuFeatureCapabilities ProbeGpuFeatureCapabilities(SDL_GPUDevice* dev, bool headless) noexcept;
std::uint64_t ComputeGPUMemoryBytes() noexcept;
inline constexpr std::uint8_t kLightFlameAlpha = kSemiAlpha + 4U;
inline constexpr std::uint8_t kLightGlassAlpha = kSemiAlpha + 5U;
// Each texel names an inclusive interval of rows and holds 32 source columns.
inline constexpr std::uint32_t kRadianceTileCount = 32U;
inline constexpr auto kLightRaisedAlpha = kOpaqueAlpha - 1;
inline constexpr auto kLightLampAlpha = kLightRaisedAlpha - 1;
inline constexpr int kLightActorAlpha = 192;
inline constexpr auto kLightUnanchoredActor = kLightActorAlpha - 1;
inline constexpr auto kLightOpaqueEffectAlpha = kLightLampAlpha - 1;
inline constexpr auto kFlameClut = 0x78C7U;
inline constexpr auto kBeaconClut = 0x7A80U;
inline constexpr auto kEnamelClut = 0x7AC0U;
inline constexpr std::uint32_t kWarmFixture = 0xFFBD6AU;
[[nodiscard]] std::uint8_t RaisedEffectTag(const GPUContext& gpu, const GPUVertex& v) noexcept;
[[nodiscard]] bool IsLantern(const GPUVertex& v) noexcept;

[[nodiscard]] FixturePose SampleFixture(const DisplayPageState& page, const FieldMotion& frame,
                                        const FixtureMotion& binding) noexcept;

[[nodiscard]] inline float LampHeightPx(const ProjectedPoint& source, const ProjectedPoint& foot,
                                        float cx, float cy, float focal) noexcept
{
    const float relative = foot.depth / source.depth;
    const float dx = source.x - cx - (foot.x - cx) * relative;
    const float dy = source.y - cy - (foot.y - cy) * relative;
    const float dz = focal * (1.0F - relative);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void QueueFixture(GPUContext& gpu, std::span<const GPUVertex> vertices, bool wick) noexcept;
[[nodiscard]] bool IsProjectedLightMesh(const GPUContext& gpu, const GPUVertex& v) noexcept;
void CollectFixtures(GPUContext& gpu, std::span<const RenderVRAMLightRule> rules = {}) noexcept;

[[nodiscard]] inline unsigned EffectiveMaxTextureDim() noexcept
{
    return MaxRenderTargetDim(kCurrentGpuPlatformPolicy.is_android, ActiveGPU().res.swiftshader);
}

struct LightViewQuery
{
    const FieldEnvironment& field;
    const PresentUbo& view;
    int wide_margin;
    bool include_particles;
    bool animate;
    bool (*project)(const LightViewQuery&, RenderDynamicLight&) noexcept = nullptr;
    const struct FieldLightCamera* camera = nullptr;

    [[nodiscard]] bool Project(RenderDynamicLight& light) const noexcept
    {
        return project == nullptr || project(*this, light);
    }
};

[[nodiscard]] std::size_t FillViewLights(RenderDynamicLight* out, std::size_t capacity,
                                         const LightViewQuery* query,
                                         std::size_t* before_particles = nullptr) noexcept;

void ResetGPUBusy();

inline std::uint8_t Color5To8(unsigned c5)
{
    return static_cast<std::uint8_t>(core::math::DivRoundNearest(c5 * kChannel8Max, kChannel5Max));
}

inline unsigned Color8To5(unsigned c8)
{
    return core::math::DivRoundNearest(c8 * kChannel5Max, kChannel8Max);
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
    const int x0 = core::math::Clamp(r.x, 0, kVRAMWidth);
    const int y0 = core::math::Clamp(r.y, 0, kVRAMHeight);
    const int rx1 = r.x + r.w;
    const int ry1 = r.y + r.h;
    const int x1 = core::math::Clamp(rx1, x0, kVRAMWidth);
    const int y1 = core::math::Clamp(ry1, y0, kVRAMHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline std::uint64_t VRAMTileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::math::Clamp(x0 >> kVRAMTileShift, 0, kVRAMTileCols - 1);
    const int t1 = core::math::Clamp((x1 - 1) >> kVRAMTileShift, t0, kVRAMTileCols - 1);
    const int count = t1 - t0 + 1;
    if (count >= kVRAMTileCols)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

inline void SetTileBits(VRAMTileMask& tiles, const SDL_Rect& c, std::uint64_t mask) noexcept
{
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const int r0 = c.y >> kVRAMTileShift;
    const int r1 = (c.y + c.h - 1) >> kVRAMTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

inline bool AnyTileBitSet(const VRAMTileMask& tiles, const SDL_Rect& c, std::uint64_t mask) noexcept
{
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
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

inline void MarkTileBits(VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVRAM(area);
    SetTileBits(tiles, c, VRAMTileRowMask(c.x, c.x + c.w));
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
    return AnyTileBitSet(tiles, c, VRAMTileRowMask(c.x, c.x + c.w));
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
    SetTileBits(tiles, c, WideTileRowMask(c.x, c.x + c.w));
}

inline bool OverlapsWideTileBits(const VRAMTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToWideCanvas(area);
    return AnyTileBitSet(tiles, c, WideTileRowMask(c.x, c.x + c.w));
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
    auto& t = ActiveGPU().targets;
    ++t.paused_scene_gen;
    ++t.scene_content_gen;
}

void ResolveAllActiveMsaaTargets(SDL_GPUCommandBuffer* cmd);
void ResolvePresentedMsaaTarget(SDL_GPUCommandBuffer* cmd, bool midpoint, bool wide);

FrameCommands AcquireCmd();
void SubmitCmd();
void SubmitCmdAndWait();
void WaitGPUIdle();
void SubmitFrame();
SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format);
SDL_GPUGraphicsPipeline* EnsureLayerCompositePipeline(SDL_GPUTextureFormat format);
SDL_GPUGraphicsPipeline* EnsureLightAoPipeline(bool visibility);
inline constexpr std::uint32_t kLightSceneSamplers = 3U;
inline constexpr std::uint32_t kLightCascadeSamplers = 3U;
inline constexpr std::uint32_t kLightAoSamplers = 6U;
inline constexpr std::uint32_t kFieldEffectsSamplers = 4U;
inline constexpr std::uint32_t kFieldEffectsUbos = 3U;
inline constexpr std::uint32_t kBattleRevealSamplers = 4U;
SDL_GPUGraphicsPipeline*
EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv, std::size_t spv_len,
                   SDL_GPUTextureFormat format, std::uint32_t samplers = 1U,
                   std::uint32_t ubos = 1U,
                   SDL_GPUTextureFormat extra_color_format = SDL_GPU_TEXTUREFORMAT_INVALID);
SDL_GPUGraphicsPipeline*
EnsurePostPipelineMrt(PostPassResource& slot, const std::uint8_t* spv, std::size_t spv_len,
                      SDL_GPUTextureFormat format, std::uint32_t samplers, std::uint32_t ubos,
                      std::span<const SDL_GPUTextureFormat> extra_color_formats);
SDL_GPUTexture*
EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h,
                 SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
[[nodiscard]] SDL_GPUTextureFormat SelectLinearLightFormat(bool supports_hdr_float) noexcept;
[[nodiscard]] SDL_GPUTextureFormat LinearLightFormat() noexcept;
[[nodiscard]] SDL_GPUTextureFormat CascadeFormat() noexcept;
[[nodiscard]] SDL_GPUTextureFormat LightAoFormat() noexcept;
[[nodiscard]] std::uint32_t SurfaceFragFlagBits() noexcept;
[[nodiscard]] GpuFeatureTier ClassifyGpuTier(const GpuFeatureCapabilities& caps,
                                             bool headless = false) noexcept;
[[nodiscard]] bool HasApplicableSceneLightSources(const FieldEnvironment& env) noexcept;

[[nodiscard]] constexpr bool ShouldWarmDeferredPipelines(bool is_android,
                                                         GpuFeatureTier tier) noexcept
{
    return ResolveGpuPlatformPolicy(is_android).warm_deferred_pipelines &&
           tier != GpuFeatureTier::Basic;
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
CreateFrameTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h, SDL_GPUTextureFormat format,
                     SDL_GPUSampleCount samples,
                     SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                     unsigned levels = 1U);
bool EnsureCompareRefTarget(Uint32 sc_w, Uint32 sc_h, SDL_GPUTextureFormat fmt);
void BlitCompareRefLeftSlice(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                             Uint32 sc_h) noexcept;
void ConfigureVSync(double target_fps);
[[nodiscard]] double DetectDisplayRefreshHz();
void SetGpuDebugOverride(bool enabled) noexcept;
[[nodiscard]] std::uint64_t DisplayConfigGenerationValue() noexcept;
void NotifyGPURebuild() noexcept;
[[nodiscard]] bool IsOutside(SceneEnvironment region);
void UpdateTargetFramerate(double fps);
void ApplyPendingDisplaySettings();
void ApplyDisplayPendingChanges();
void ApplyPendingWidescreen();
void SyncLiveWidescreenForSwapchain(int sc_w, int sc_h);

// The scene target separates UI from the world even when the visible width is 320.
[[nodiscard]] inline bool NeedsSceneTarget(int extra_cols = psx::WidescreenHostExtraCols()) noexcept
{
    return extra_cols > 0 || ActiveGPU().present.light_controls.diorama_details;
}

[[nodiscard]] inline bool HasModernWorldLights(const LightControls& lc) noexcept
{
    return lc.diorama_details || lc.modern_lighting;
}

[[nodiscard]] inline bool SceneTargetAllocationFailed(const GPUContext& gpu) noexcept
{
    return !gpu.targets.wide_target && gpu.targets.wide_requested_w != 0U;
}

[[nodiscard]] bool CanUseWideDisplay(const GPUContext& gpu) noexcept;
[[nodiscard]] bool CanDropDisplayTargetsForWide() noexcept;
[[nodiscard]] PresentTargetKind ResolvePresentTargetKind(const GPUContext& gpu,
                                                         bool has_rgb24) noexcept;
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

// A battle receiver may be needed even with radiance and spell effects off.
inline bool BattleNeedsShadowMask(const GPUContext& gpu) noexcept
{
    const auto& present = gpu.present;
    const auto& light = present.light_controls;
    return (present.soft_shadows || light.contact_shadows || light.ambient_occlusion ||
            light.experimental_shadow_mode) &&
           IsBattleRegion(present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment.region);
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

void ResetTransientSceneEffects(GPUContext& gpu) noexcept;
void ClearLightPages(bool preserve_overlays = false) noexcept;
void PrepareLightPipeline(PostPassResource& slot);
void ClearPostPage(PostSlot slot, unsigned width, const SDL_Rect& clear);
void StepSceneParticles(GPUContext& gpu, const FieldEnvironment& field, int logical_w) noexcept;
void ActivateWorldLightPage(FieldEnvironment environment);
void SetSceneLayerNow(psx::SceneLayer layer, FieldEnvironment environment);
void SetDrawBucketNow(psx::DrawBucket bucket);
bool EnsureLayerPipelines();
bool EnsureWeatherPipeline(SDL_GPUTextureFormat target_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
bool ClearLayerTargetPage(PostSlot slot, unsigned width, unsigned height, FrameCommands cmd);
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
bool Rgb24Overlaps(const SDL_Rect& r);
void MarkVRAMDirty(const SDL_Rect& rect);
void NoteClutRowUpload(const SDL_Rect& area) noexcept;
void NoteTexturePageUpload(const SDL_Rect& area) noexcept;
void InvalidateUploadCache(const SDL_Rect& dirty) noexcept;
[[nodiscard]] std::uint64_t HashTextureUpload(std::span<const std::uint16_t> words) noexcept;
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
void PrepareBatchTexScaleRuns();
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
void RetireWideTargets();
void SyncVRAMDisplayBuffersToWide();
[[nodiscard]] bool WidePresentActive() noexcept;
[[nodiscard]] int EffectiveDisplayWidth() noexcept;
[[nodiscard]] DisplayViewport BuildDisplayViewport(const GPUContext& gpu) noexcept;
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
bool FillTargetRectWithPipe(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                            const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                            SDL_GPUGraphicsPipeline* pipe_override);
[[nodiscard]] bool ClearSceneDepthPage(PostSlot slot, unsigned width, const SDL_Rect& clear);
SDL_GPUTexture* EnsureSceneDepthDst(unsigned width);
void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear = false);
void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area);

inline void CopySampleRegions(SDL_GPUCopyPass* copy, const GPUVramTargets& targets,
                              const SDL_Rect& dirty, const SDL_Rect& dst)
{
    const auto copy_rect = [&](const SDL_Rect& rect)
    { CopyTextureRegion(copy, targets.vram_1x.Get(), targets.vram_sample.Get(), rect); };
    const SDL_Rect merged = UnionRect(dirty, dst);
    // A distant texture page and blend destination can span almost all VRAM.
    if (merged.w * merged.h > 2 * (dirty.w * dirty.h + dst.w * dst.h))
    {
        copy_rect(dirty);
        copy_rect(dst);
        return;
    }
    copy_rect(merged);
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src, int dst_x, int dst_y);
std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset);
bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect);
void EnsurePresentTexture(unsigned w, unsigned h);
SDL_GPUTexture* PrepareRgb24();
bool UploadMoviePixels(SDL_GPUTexture* texture, const MovieFrame& frame);
void UnpackRgb24ShadowToRgba(std::uint8_t* dst);
void SyncVramShadowNeed(GPUContext& gpu);
void TransitionDisplayColorMode(GPUContext& gpu, bool prev_rgb24);
bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out,
                           unsigned bytes_per_pixel = kRgbaBytesPerPixel);

unsigned char* AllocRgb24Region(int x, int y, int w, int h);
void DrawFullscreenPassUbo(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                           SDL_GPUTexture* target_tex, bool clear_target,
                           const SDL_Rect& viewport_rect,
                           std::span<const SDL_GPUTextureSamplerBinding> bindings, const void* ubo,
                           Uint32 ubo_size, bool cycle_target = false);

struct UniformBufferSlice
{
    const void* data = nullptr;
    Uint32 size = 0U;
};

void DrawFullscreenPassEx(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                          std::span<SDL_GPUTexture* const> color_targets, bool clear_target,
                          const SDL_Rect& viewport_rect,
                          std::span<const SDL_GPUTextureSamplerBinding> bindings,
                          std::span<const UniformBufferSlice> ubos, bool cycle_target = false);
void DrawFullscreenPassUbos(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                            SDL_GPUTexture* target_tex, bool clear_target,
                            const SDL_Rect& viewport_rect,
                            std::span<const SDL_GPUTextureSamplerBinding> bindings,
                            const void* ubo0, Uint32 ubo0_size, const void* ubo1, Uint32 ubo1_size,
                            bool cycle_target = false, SDL_GPUTexture* extra_target_tex = nullptr);
void DrawFullscreenPassBindings(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                                SDL_GPUTexture* target_tex, bool clear_target,
                                const SDL_Rect& viewport_rect,
                                std::span<const SDL_GPUTextureSamplerBinding> bindings,
                                const PresentUbo& ubo, bool cycle_target = false);
void DrawFullscreenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                        SDL_GPUTexture* target_tex, bool clear_target,
                        const SDL_Rect& viewport_rect, SDL_GPUTexture* src_tex,
                        const PresentUbo& ubo, bool cycle_target = false);
SDL_GPUTextureFormat ScenePostFmt() noexcept;

constexpr int CappedPostDim(int src_dim, int dst_dim, bool pending_ssaa = false) noexcept
{
    // A later 2x resolve still needs two source samples per destination pixel.
    if (dst_dim <= 0 || src_dim <= dst_dim)
    {
        return src_dim;
    }
    return pending_ssaa ? dst_dim + std::min(dst_dim, src_dim - dst_dim) : dst_dim;
}

[[nodiscard]] std::array<float, 4> BuildDepthRectUbo(const GPUContext& gpu,
                                                     const SDL_Rect& orig_src_rect, bool midpoint,
                                                     std::size_t page) noexcept;
[[nodiscard]] std::array<float, 4> ComputeLayerUvRect(const GPUContext& gpu,
                                                      const SDL_Rect& orig_src_rect,
                                                      std::size_t page, bool midpoint) noexcept;
[[nodiscard]] bool HasGlassFacets(const FieldEnvironment& field) noexcept;
[[nodiscard]] SDL_GPUTexture* ResolveFacetSurface(const GPUContext& gpu, std::size_t page,
                                                  bool midpoint) noexcept;
void RunLayerCompositePass(FrameCommands cmd, PassSource& cur, const SDL_Rect& orig_src_rect,
                           const SDL_Rect& dst_rect, int page_y, bool midpoint = false);
void FlattenLayerPagesToWideTarget(FrameCommands cmd, std::size_t page);
PresentUbo MakePresentUbo(const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                          const SDL_Rect& dst_rect, float param0) noexcept;
PresentUbo BuildPresentPassUbo(const PassSource& cur, const SDL_Rect& dst_rect,
                               int output_filter) noexcept;

// The scene, light mask and actor reveal use the same projected support planes.
struct alignas(16) SpriteFloorUbo
{
    std::array<std::array<float, 4>, 2> planes{};
    std::array<float, 4> inv_axes{};
};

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
    SDL_GPUTexture* aux_target = nullptr;
    SDL_GPUTexture* depth_target = nullptr;
    SDL_GPUGraphicsPipeline* material_normal = nullptr;
    SDL_GPUGraphicsPipeline* battle_actor = nullptr;
    float units_per_pixel = 1.0F;
    float motion_alpha = 1.0F;
    SpriteFloorUbo floors{};

    [[nodiscard]] SpriteFloorUbo ProjectFloors(const SDL_GPUViewport& viewport) const noexcept;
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

// Keep the battle menu, its target markers, the world and the intermediate
// passes on one horizontal origin. Only the world can extend above the frame.
[[nodiscard]] inline SDL_Point StageOffset(int extra) noexcept
{
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    if (extra <= 0 || !present.light_controls.wide_boss_framing ||
        present.present_widescreen_extra_cols <= 0 ||
        present.scene_layer == psx::SceneLayer::Inactive)
    {
        return {};
    }
    const auto& env = present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment;
    const int pan =
        std::abs(env.stage_anchor) == SceneFullMargin
            ? (env.stage_anchor / SceneFullMargin) * present.present_widescreen_extra_cols
            : env.stage_anchor;
    return {pan, present.scene_layer == psx::SceneLayer::World ? env.stage_top : 0};
}

[[nodiscard]] inline SDL_Rect BatchWideClip(int extra) noexcept
{
    const auto& gpu = ActiveGPU();
    const int margin = gpu.batch.clip_to_viewport ? 0 : extra;
    SDL_Rect clip = WideScissorRect(gpu.batch.scissor, margin);
    const auto pan = StageOffset(extra);
    const auto& env = gpu.present.pages[DisplayPageIndex(gpu.batch.scissor.y)].environment;
    // A disabled framing control must also ignore the translated arena's bounds.
    const bool staged = env.stage_anchor != SceneAnchorCenter || env.stage_top != 0;
    if (pan.x || pan.y || !staged || !IsBattleRegion(env.region))
    {
        gpu.present.ClipScenery(clip, margin, pan.x);
    }
    clip.x += extra - margin;
    if (!margin || !IsFullWidthMainDisplayScissor(gpu.batch.scissor))
    {
        clip.x += pan.x;
    }
    return clip;
}

void RecordHwBlendDepth(const SDL_Rect& box, const SDL_Rect& wide_box) noexcept;
[[nodiscard]] PsxBlendMode ResolveBlendMode(bool is_textured, bool is_semi, std::uint16_t tpage,
                                            std::uint16_t clut, const SDL_Rect& box,
                                            bool samples_pending = false);
void FlushForHazard(bool is_textured, PsxBlendMode blend, const SDL_Rect& box,
                    const SDL_Rect& wide_box, std::size_t need_verts, std::size_t need_indices,
                    bool samples_pending = false);
void AppendVertices(const GPUVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, PsxBlendMode blend,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::uint16_t item_key = 0U,
                    bool force_passthrough = false, SpriteDraw sprite = {});
void CommitPrimitive(const std::array<GPUVertex, kQuadVertices>& vertices, std::size_t n_verts,
                     const std::uint16_t* idx, std::size_t n_idx, bool textured, bool semi,
                     std::uint16_t tpage, std::uint16_t clut, std::uint16_t item_key = 0U,
                     SpriteDraw sprite = {});
std::size_t MatchActiveSpriteExtensions(const psx::SpriteCell& parent_cell,
                                        std::span<psx::SpriteExtensionTile> out,
                                        std::uint8_t& suppress_sides) noexcept;
void AppendBatchRun(std::uint32_t first_index, std::uint32_t index_count, PsxBlendMode blend,
                    std::uint16_t item_key, SpriteDraw sprite = {});
void PlanSingleDstCopy(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUTexture* dst_tex,
                       SDL_GPUTexture* msaa_target, SDL_GPUTexture* msaa_dst, unsigned tw,
                       unsigned th, const SDL_Rect& copy_rect, SDL_Rect& msaa_dirty_rect,
                       bool& msaa_needs_resolve, SDL_GPUTexture*& out_src,
                       SDL_GPUTexture*& out_dst);
void DispatchLightMask(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units);
void DispatchMaterialNormal(FrameCommands cmd, PostSlot slot, Uint32 offset, float units);

[[nodiscard]] FieldEnvironment SampleFieldEnvironment(const GPUContext& gpu, std::size_t page,
                                                      bool interpolated,
                                                      FieldLightCamera* sample = nullptr);
void TrackFieldVertices(const GPUVertex* verts, std::size_t count, bool textured);
void DrawFieldMidpoint(FrameCommands cmd, bool needs_dst, bool draw_upscaled);
[[nodiscard]] bool CanPresentFieldMotion(const GPUContext& gpu, float& out_alpha) noexcept;
void PrepareFractionalMotionForPresent(FrameCommands cmd);

int PushPolygon(const GPUPacketWord* packets, int max_len, std::uint8_t code);
int PushLine(const GPUPacketWord* packets, int max_len, std::uint8_t code);
int PushTile(const GPUPacketWord* packets, int max_len, std::uint8_t code, std::uint16_t item_key);
[[nodiscard]] std::uint16_t SpriteQuadFlags(const std::array<GPUVertex, kQuadVertices>& verts,
                                            std::uint16_t tpage) noexcept;
[[nodiscard]] SDL_Rect IsolatedSpriteRect(const GPUVertex& v) noexcept;

} // namespace detail
} // namespace platform::gfx
