#pragma once

#include "compat/psx/gpu/aura_abi.h"
#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/platform/api/host_video.h"
#include "engine/platform/api/video_types.h"
#include "engine/platform/video/gpu_adapter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{

struct MovieFrame
{
    unsigned width;
    unsigned height;
    std::span<const std::uint32_t> pixels;
};

class IMovieSource
{
public:
    virtual ~IMovieSource() = default;

    [[nodiscard]] virtual unsigned Repeats() const noexcept { return 0; }

    [[nodiscard]] virtual MovieFrame Frame(std::uint64_t tick) = 0;
};

void SetMovieSource(std::unique_ptr<IMovieSource> source);
void SetGpuDebugEnabled(bool enabled) noexcept;
void BeginSceneAuraStaging() noexcept;
[[nodiscard]] std::uint32_t AuraControls(void* host) noexcept;
[[nodiscard]] std::uint32_t SubmitTailoredAuras(void* host, const EngineAuraSample* samples,
                                                std::uint32_t count) noexcept;

struct PresentRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    [[nodiscard]] constexpr bool operator==(const PresentRect&) const noexcept = default;
};

struct PresentLayout
{
    PresentRect src{};
    PresentRect dst{};

    [[nodiscard]] constexpr bool operator==(const PresentLayout&) const noexcept = default;
};

[[nodiscard]] PresentLayout ComputePresentLayout(AspectMode mode, int win_w, int win_h,
                                                 PresentRect full_src, int disp_w, int disp_h,
                                                 float display_aspect) noexcept;
[[nodiscard]] float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept;
[[nodiscard]] PresentRect MapSafeAreaToDrawable(PresentRect safe, int window_w, int window_h,
                                                int drawable_w, int drawable_h) noexcept;

struct VideoConfigSnapshot
{
    std::uint32_t internal_res = 1;
    AspectMode aspect_mode = AspectMode::Fit;
    OutputFilter output_filter = OutputFilter::SharpBilinear;
    PostFilter post_filter = PostFilter::None;
    PostAaMode post_aa_mode = PostAaMode::None;
    DisplayEffect display_effect = DisplayEffect::None;
    int radiance_cascades = 0;
    int soft_shadows = 0;
    int light_intensity = 65;
    int base_light = 100;
    int light_reach = 80;
    int shadow_strength = 80;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int ambient_particles = 0;
    int water_effects = 0;
    int day_night_cycle = 0;
    int weather = 0;
    int color_grade = 0;
    int scene_detail = 0;
    TextureFilter tex_3d_filter = TextureFilter::Nearest;
    TexturePolicy texture_policy = TexturePolicy::All;
    DitherMode dither_mode = DitherMode::Auto;
    bool color_24bit = false;
    bool chroma_smooth = false;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    TextureScaleAlgo tex_scale_algo = TextureScaleAlgo::Mmpx;
    bool present_linear = false;
    bool flash_reduction = false;
    int pbr_shading = 0;
    int combat_particles = 0;
    int status_aura_fx = 0;
    int battle_modern_fx = 0;
    int experimental_pbr_mode = 0;
    int experimental_shadow_mode = 0;
    int experimental_spell_aura_mode = 0;
    int pixel_art_smoothing = 0;
    VsyncMode vsync_mode = VsyncMode::Auto;
};

[[nodiscard]] VideoConfigSnapshot GetVideoConfigSnapshot() noexcept;

struct DisplayViewport
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int disp_w = 320;
    int disp_h = 240;
    float src_x0 = 0.0F;
    float src_y0 = 0.0F;
    float src_w = 320.0F;
    float src_h = 240.0F;
};

struct VideoStats
{
    double frame_time_ms = 0.0;
    double draw_time_ms = 0.0;
    double fps = 0.0;
    std::uint32_t internal_res = 1;
    std::uint32_t gpu_batches = 0;
    std::uint32_t gpu_triangles = 0;
    std::uint32_t gpu_hazard_flushes = 0;
    std::uint64_t vram_used_bytes = 0;
    std::uint64_t vram_upload_total = 0;
    std::uint64_t vram_upload_skips = 0;
    std::uint64_t tex_scale_cache_hits = 0;
    std::uint64_t tex_scale_cache_misses = 0;
    std::uint64_t tex_scale_evictions = 0;
    std::uint64_t tex_scale_cache_bytes = 0;
    double tex_scale_upload_us = 0.0;
    bool driver_vsync = false;
    bool display_on = false;
};

struct FrameVideoStats
{
    double draw_time_ms = 0.0;
    std::uint32_t gpu_batches = 0;
    std::uint32_t gpu_triangles = 0;
    std::uint32_t gpu_hazard_flushes = 0;
};

void PresentDisplay(bool flush_pending = true);
void PresentPausedFrame();
void SetInternalResolution(std::uint32_t scale);
[[nodiscard]] std::uint32_t GetInternalResolution();
void SetAspectMode(int mode);
void SetWidescreenExtraCols(int extra_cols);
void SetWidescreenMode(int extra_cols, bool automatic);
void SetWidescreenPresetMode(int mode);
void KeepWidescreenOverscan(bool enabled);
void MarkWidescreenWorld(std::uint64_t vblank);

enum class WidescreenCategory : std::uint8_t
{
    Portrait,
    Standard,
    Widescreen,
    Ultrawide,
};

enum class WidescreenFitMode : std::uint8_t
{
    NativeAspect,
    AutoFillWide,
    ClampedPillarbox,
};

struct WidescreenLayout
{
    int extra_cols = 0;
    int logical_width = 320;
    float effective_aspect = 0.0F;
    float rendered_aspect = 0.0F;
    float motion_travel_scale = 1.0F;
    WidescreenCategory category = WidescreenCategory::Standard;
    WidescreenFitMode fit_mode = WidescreenFitMode::NativeAspect;

    [[nodiscard]] constexpr bool IsPortrait() const noexcept
    {
        return category == WidescreenCategory::Portrait;
    }

    [[nodiscard]] constexpr bool IsWidescreen() const noexcept
    {
        return category == WidescreenCategory::Widescreen ||
               category == WidescreenCategory::Ultrawide;
    }

    [[nodiscard]] constexpr bool IsUltrawide() const noexcept
    {
        return category == WidescreenCategory::Ultrawide;
    }

    [[nodiscard]] constexpr bool CanAutoFill() const noexcept
    {
        return fit_mode == WidescreenFitMode::AutoFillWide;
    }

    [[nodiscard]] constexpr bool IsClamped() const noexcept
    {
        return fit_mode == WidescreenFitMode::ClampedPillarbox;
    }

    [[nodiscard]] constexpr bool operator==(const WidescreenLayout&) const noexcept = default;
};

[[nodiscard]] WidescreenLayout DetectWidescreenLayout(int drawable_w, int drawable_h,
                                                      PresentRect safe_area, float base_aspect,
                                                      float pixel_aspect_ratio = 1.0F) noexcept;
[[nodiscard]] int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept;
[[nodiscard]] int GetWidescreenExtraCols();
void SetPresentLinearFilter(bool linear);
void SetPresentShader(int preset);
void SetOutputFilter(int mode);
void SetPostFilter(int mode);
void SetPostAaMode(int mode);
void SetDisplayEffect(int mode);

struct LightControls
{
    int light_intensity = 65;
    int base_light = 100;
    int light_reach = 80;
    int shadow_strength = 80;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    bool radiance_all_lighting = false;
    int contact_shadows = 0;
    bool hide_painted_shadows = false;
    int pbr_micro_relief = 0;
    int spell_impact_fx = 0;
    int pbr_shading = 0;
    int battle_modern_fx = 0;
    int experimental_pbr_mode = 0;
    int experimental_shadow_mode = 0;
    int experimental_spell_aura_mode = 0;
    bool modern_shadows = false;
    bool modern_lighting = false;
    bool diorama_details = false;
    bool wide_boss_framing = true;
    bool reduced_motion = false;
    bool impact_motion = false;

    [[nodiscard]] bool Enabled() const noexcept
    {
        return ambient_occlusion != 0 || rim_lighting != 0 || contact_shadows != 0 ||
               pbr_micro_relief != 0 || spell_impact_fx != 0 || pbr_shading != 0 ||
               battle_modern_fx != 0 || experimental_pbr_mode != 0 ||
               experimental_shadow_mode != 0 || experimental_spell_aura_mode != 0;
    }

    bool operator==(const LightControls&) const = default;
};

[[nodiscard]] bool UsesWideStage(SceneEnvironment region) noexcept;
void SetSceneLighting(int radiance, int shadows, LightControls controls = {});

struct BattleImpactPulse
{
    float screen_x = 160.0F;
    float screen_y = 120.0F;
    float intensity = 0.0F;
    float radius = 48.0F;
    float duration_sec = 0.28F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    bool shockwave = false;
};

using SpellRadianceCallback = float (*)(std::uint16_t ability_id) noexcept;
void SetSpellRadianceCallback(SpellRadianceCallback fn) noexcept;

using SustainedAuraCallback = void (*)(const FieldEnvironment& field, int level, std::uint64_t tick,
                                       int experimental_mode) noexcept;

void TriggerBattleImpactPulse(const BattleImpactPulse& pulse) noexcept;
// Feedback slots are zero based. A zero duration releases every held pose.
void HoldBattlePose(std::uint8_t actor_slot, std::uint32_t duration_ms) noexcept;
void ClearBattleImpactPulses() noexcept;
void SetSustainedAuraCallback(SustainedAuraCallback fn) noexcept;
[[nodiscard]] int ActiveVisualViewportWidth() noexcept;

void SetBattleOcclusionReveal(BattleOcclusionMode mode) noexcept;

void SetLayerIsolationDebugMode(LayerIsolationDebugMode mode) noexcept;
[[nodiscard]] LayerIsolationDebugMode GetLayerIsolationDebugMode() noexcept;

void SetHdrConfig(const HdrConfig& config) noexcept;
[[nodiscard]] HdrConfig GetHdrConfig() noexcept;

[[nodiscard]] BattleOcclusionMode GetBattleOcclusionReveal() noexcept;

struct FieldEffects
{
    int ambient_particles = 0;
    int water_effects = 0;
    int day_night_cycle = 0;
    int weather = 0;
    int color_grade = 0;
    int scene_detail = 0;
    int depth_fog = 0;
    int surface_sheen = 0;
    int spell_particles = 0;
    int combat_particles = 0;
    int status_aura_fx = 0;

    [[nodiscard]] bool Enabled() const noexcept
    {
        return ambient_particles != 0 || water_effects != 0 || day_night_cycle != 0 ||
               weather != 0 || color_grade != 0 || scene_detail != 0 || depth_fog != 0 ||
               surface_sheen != 0 || spell_particles != 0 || combat_particles != 0 ||
               status_aura_fx != 0;
    }

    bool operator==(const FieldEffects&) const = default;
};

struct PostEffects
{
    int bloom = 0;
    int depth_of_field = 0;
    int cas_sharpness = 0;
    bool sprite_contours = false;

    [[nodiscard]] bool Enabled() const noexcept { return bloom != 0 || depth_of_field != 0; }

    bool operator==(const PostEffects&) const = default;
};

enum class GpuFeatureTier : std::uint8_t
{
    Basic = 0,
    Standard = 1,
    High = 2,
    Ultra = 3,
};

struct GpuFeatureCapabilities
{
    GpuFeatureTier tier = GpuFeatureTier::Standard;
    std::string_view driver = "unknown";
    bool supports_scene_depth_mrt = true;
    bool supports_hdr_float = true;
    bool supports_r11g11b10_float = false;
    bool supports_compute = true;
    bool supports_msaa_4x = true;
    bool is_software = false;
    bool is_constrained_driver = false;
    bool is_handheld_apu = false;
    bool is_low_power_igpu = false;
    std::uint32_t vulkan_api_major = 0U;
    std::uint32_t vulkan_api_minor = 0U;
    VulkanDeviceFeatures device_features{};
    GpuAdapterClass adapter = GpuAdapterClass::Desktop;
    bool supports_rg8_target = false;

    [[nodiscard]] constexpr bool UsesSharedMemoryPolicy() const noexcept
    {
        return is_handheld_apu || is_low_power_igpu || adapter != GpuAdapterClass::Desktop;
    }
};

struct RequestedRenderFeatures
{
    int radiance_cascades = 0;
    int soft_shadows = 0;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int depth_fog = 0;
    int surface_sheen = 0;
    int depth_of_field = 0;
    int bloom = 0;
    bool hdr_output = false;
    bool compute_upscale = false;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    PostAaMode post_aa_mode = PostAaMode::None;
};

struct EffectiveRenderFeatures
{
    int radiance_cascades = 0;
    int soft_shadows = 0;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int depth_fog = 0;
    int surface_sheen = 0;
    int depth_of_field = 0;
    int bloom = 0;
    bool hdr_output = false;
    bool compute_upscale = false;
    bool depth_aware_effects = false;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    PostAaMode post_aa_mode = PostAaMode::None;
};

[[nodiscard]] constexpr const char* GpuFeatureTierName(GpuFeatureTier tier) noexcept
{
    switch (tier)
    {
    case GpuFeatureTier::Basic:
        return "Basic";
    case GpuFeatureTier::Standard:
        return "Standard";
    case GpuFeatureTier::High:
        return "High";
    case GpuFeatureTier::Ultra:
        return "Ultra";
    }
    return "Standard";
}

inline constexpr int kMaxLightingQuality = 4;
inline constexpr int kStandardMaxLightingQuality = 3;
inline constexpr int kMaxEffectIntensity = 3;
inline constexpr int kDefaultEnabledQuality = 2;
inline constexpr int kDefaultEnabledIntensity = 2;

[[nodiscard]] constexpr int ClampFxLevel(int level, int max_level) noexcept
{
    return level < 0 ? 0 : (level > max_level ? max_level : level);
}

[[nodiscard]] constexpr float EffectIntensityScalar(int level) noexcept
{
    constexpr std::array<float, 4> kScales = {0.0F, 0.55F, 1.15F, 1.85F};
    return kScales[static_cast<std::size_t>(ClampFxLevel(level, kMaxEffectIntensity))];
}

[[nodiscard]] constexpr float AmbientOcclusionStrengthScalar(int level) noexcept
{
    constexpr std::array<float, 5> kScales = {0.0F, 0.55F, 0.95F, 1.40F, 1.90F};
    return kScales[static_cast<std::size_t>(ClampFxLevel(level, kMaxLightingQuality))];
}

[[nodiscard]] constexpr float AmbientOcclusionRadiusScalar(int level) noexcept
{
    constexpr std::array<float, 5> kScales = {0.0F, 0.75F, 1.0F, 1.30F, 1.65F};
    return kScales[static_cast<std::size_t>(ClampFxLevel(level, kMaxLightingQuality))];
}

[[nodiscard]] constexpr EffectiveRenderFeatures
ResolveEffectiveRenderFeatures(const RequestedRenderFeatures& req,
                               const GpuFeatureCapabilities& caps) noexcept
{
    EffectiveRenderFeatures out{
        .radiance_cascades = ClampFxLevel(req.radiance_cascades, kMaxLightingQuality),
        .soft_shadows = ClampFxLevel(req.soft_shadows, kMaxLightingQuality),
        .ambient_occlusion = ClampFxLevel(req.ambient_occlusion, kMaxLightingQuality),
        .rim_lighting = ClampFxLevel(req.rim_lighting, kMaxEffectIntensity),
        .depth_fog = ClampFxLevel(req.depth_fog, kMaxEffectIntensity),
        .surface_sheen = ClampFxLevel(req.surface_sheen, kMaxEffectIntensity),
        .depth_of_field = ClampFxLevel(req.depth_of_field, kMaxEffectIntensity),
        .bloom = ClampFxLevel(req.bloom, kMaxEffectIntensity),
        .hdr_output = req.hdr_output,
        .compute_upscale = req.compute_upscale,
        .depth_aware_effects = caps.supports_scene_depth_mrt,
        .aa_mode = req.aa_mode,
        .post_aa_mode = req.post_aa_mode,
    };
    if (!caps.supports_scene_depth_mrt)
    {
        out.depth_fog = 0;
        out.depth_of_field = 0;
        out.surface_sheen = 0;
        out.depth_aware_effects = false;
    }
    if (!caps.supports_hdr_float)
    {
        out.hdr_output = false;
    }
    if (!caps.supports_compute)
    {
        out.compute_upscale = false;
    }
    if (!caps.supports_msaa_4x && out.aa_mode == AntiAliasMode::Msaa4x)
    {
        out.aa_mode = AntiAliasMode::Msaa2x;
    }
    if (caps.UsesSharedMemoryPolicy() && out.post_aa_mode != PostAaMode::None &&
        out.aa_mode != AntiAliasMode::Off)
    {
        // Avoid redundant 2x per-sample MSAA shading when post-AA is active on low-power GPUs.
        out.aa_mode = AntiAliasMode::Off;
    }
    if (caps.tier == GpuFeatureTier::Basic)
    {
        out.radiance_cascades = 0;
        out.soft_shadows = 0;
        out.ambient_occlusion = 0;
        out.depth_of_field = 0;
        out.bloom = 0;
        out.aa_mode = AntiAliasMode::Off;
        if (out.post_aa_mode != PostAaMode::None)
        {
            out.post_aa_mode = PostAaMode::Cmaa2;
        }
    }
    else if (caps.tier == GpuFeatureTier::Standard)
    {
        out.radiance_cascades = ClampFxLevel(out.radiance_cascades, kStandardMaxLightingQuality);
        out.soft_shadows = ClampFxLevel(out.soft_shadows, kStandardMaxLightingQuality);
        out.ambient_occlusion = ClampFxLevel(out.ambient_occlusion, kStandardMaxLightingQuality);
    }
    return out;
}

[[nodiscard]] GpuFeatureCapabilities QueryGpuFeatureCapabilities() noexcept;

void SetFieldEffects(FieldEffects effects);
void SetPostEffects(PostEffects effects);
void SetTexturePolicy(int mode);
void SetDitherMode(int mode);
void SetColor24Bit(bool enabled);
void SetChromaSmoothing(bool enabled);
void SetAntiAliasMode(int mode);
void SetTextureFilter(int mode);
void SetPixelArtSmoothing(int level);
void SetTextureScale(int scale);
void RegisterPostFilters() noexcept;
// Prepare optional GPU programs once the session has applied all visual settings.
void WarmConfiguredPipelines();
// Packed 0xRRGGBB swatches. Negative entries end the optional screen-color mask.
using GlowColors = std::array<int, 4>;
void SetGlowColors(const GlowColors& colors) noexcept;
void RegisterTextureUpscaler() noexcept;
[[nodiscard]] int GetTextureScale();
void SetTextureScaleAlgo(int algo);
void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes);
[[nodiscard]] std::uint64_t GetTextureScaleCacheBudgetBytes();
void SetFlashReduction(bool enabled);
void SetScreenShakeOffset(float dx_norm, float dy_norm) noexcept;
[[nodiscard]] std::pair<float, float> GetScreenShakeOffset() noexcept;
void SetMotionInterpolation(bool enabled);
void SetMotionInterpolationMode(int mode);
[[nodiscard]] bool MotionInterpolationEnabled() noexcept;
[[nodiscard]] int MotionInterpolationModeValue() noexcept;
void SetMotionInterpolationAlpha(float vblank_alpha, bool fractional_present = true) noexcept;
[[nodiscard]] float MotionInterpolationAlphaValue() noexcept;
[[nodiscard]] double DisplayRefreshHz() noexcept;
[[nodiscard]] std::uint64_t DisplayConfigGeneration() noexcept;
void SetGPURebuildCallback(void (*fn)(void*) noexcept, void* user = nullptr) noexcept;
void QueueFieldMotion(std::uint64_t vblank, bool continuous,
                      const psx::FieldCameraSnapshot* camera = nullptr);
void ResetFieldMotion();
[[nodiscard]] float GetFlashDampAlpha();
[[nodiscard]] DisplayViewport GetDisplayViewport();
[[nodiscard]] psx::FrameInfo GetFrameInfo();
[[nodiscard]] const char* GetGPUDriverName();

struct ShaderReloadResult
{
    bool ok = false;
    std::size_t reloaded_count = 0U;
    std::string error;
};

[[nodiscard]] ShaderReloadResult ReloadShaders();
[[nodiscard]] std::size_t ShaderReloadGeneration() noexcept;

void SetVsyncMode(int mode);
void SetDebugShowVRAM(bool show);
[[nodiscard]] VideoStats GetVideoStats();
[[nodiscard]] FrameVideoStats GetFrameVideoStats() noexcept;
[[nodiscard]] bool IsDriverVsyncActive() noexcept;

[[nodiscard]] std::optional<GPUBusy> SampleGPUBusy();
void ResetGPUForSoftReset();
[[nodiscard]] bool ReadCanonicalVRAM16(std::span<std::uint8_t> vram_out);
[[nodiscard]] bool CaptureVRAMAndGPUSnapshot(std::vector<std::uint8_t>& vram_out,
                                             std::vector<std::uint8_t>& gpu_out);
[[nodiscard]] bool RestoreVRAMAndGPUSnapshot(std::span<const std::uint8_t> vram_in,
                                             std::span<const std::uint8_t> gpu_in);
unsigned char* AllocVRAMDump(int& width, int& height);
unsigned char* AllocCapturedFrame(int& width, int& height);
unsigned char* AllocCapturedCompositeFrame(int& width, int& height);
/// Set the virtual drawable before the first headless frame. A zero size selects raw capture.
void SetHeadlessPresentationSize(int width, int height);
/// Request the final SDR image on every offscreen present. Fails without a GPU target.
[[nodiscard]] bool StartOffscreenPresentation(int width, int height);
unsigned char* AllocCapturedPresentFrame(int width, int height);
void CaptureCompareRefFrame() noexcept;
void SetCompareSplitOverlay(bool active, float split_x) noexcept;
void ReleaseCompareRefFrame() noexcept;

void SetOverlayHooks(IOverlayHooks* hooks);

class IHostVideo : public psx::IVideo
{
public:
    virtual void Present(bool flush_pending) = 0;

    virtual void AttachOverlay(IOverlayHooks*) {}
};

// The SDL_GPU video until platform init selects the software renderer.
[[nodiscard]] IHostVideo& HostVideo() noexcept;
[[nodiscard]] bool SoftwareRendering() noexcept;

class Sdl3VideoBackend final : public IHostVideo
{
public:
    void Present(bool flush_pending = true) override;
    void AttachOverlay(IOverlayHooks* hooks) override;

    [[nodiscard]] std::uint64_t PresentCount() const noexcept { return m_presents; }

    void Reset() override;
    void HardReset() override;
    void DisplayEnable(bool on) override;
    void DisplayArea(unsigned int x, unsigned int y) override;
    void DisplayHorizontalRange(unsigned int start, unsigned int end) override;
    void DisplayVerticalRange(unsigned int start, unsigned int end) override;
    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;
    void BeginSceneAuraStaging() noexcept override;
    void SetSceneLayer(psx::SceneLayer layer, FieldEnvironment environment) override;
    void SetDrawBucket(psx::DrawBucket bucket) override;
    void CaptureScene(std::vector<std::uint8_t>& out) override;
    void RestoreScene(std::span<const std::uint8_t> data) override;
    void SetViewportClip(bool enabled) override;
    void SetAreaStart(int x, int y) override;
    void SetAreaEnd(int x, int y) override;
    void SetOffset(int x, int y) override;
    void SetMask(int set_mask, int check_mask) override;
    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;
    void FlushBuffer() override;
    int ExequeSync() override;

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out) override;
    [[nodiscard]] bool
    ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                     std::span<const std::uint8_t> gpu_in) const noexcept override;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in) override;

private:
    std::uint64_t m_presents = 0;
};

[[nodiscard]] Sdl3VideoBackend& DefaultVideo() noexcept;

} // namespace platform::gfx
