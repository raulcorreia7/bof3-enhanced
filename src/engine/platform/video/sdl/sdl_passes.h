#pragma once

#include "engine/platform/video/sdl/sdl_state.h"
#include "engine/platform/video/texture_source.h"
#include "psx/gpu/aura_abi.h"

namespace platform::gfx
{

enum class OverlayLayerState : std::uint8_t
{
    Empty = 0,
    Cleared = 1,
    Drawn = 2,
};

struct TailoredAuraPageData
{
    std::array<EngineAuraSample, SCENE_MAX_BATTLE_COMBATANTS> samples{};
    std::size_t count = 0U;
    std::uint64_t serial = 0U;

    void Clear() noexcept
    {
        count = 0U;
        serial = 0U;
    }
};

// Each field pose is a rigid billboard. Its first cell supplies the same
// subpixel translation and signed anchor depth as the lighting mask.
struct FieldCaster
{
    static constexpr std::size_t kCapacity = 16;
    static constexpr int kExtentRadix = 256;
    std::uint64_t owner = 0;
    detail::ProjectedPoint foot{};
    std::uint16_t half_width = 0;
    std::uint16_t height = 0;
    detail::ProjectedPoint midpoint{};
    std::uint64_t draw_tick = 0;
    std::size_t first_vertex = 0;
    float dx = 0.0F;
    float dy = 0.0F;
};

struct GlowPalette
{
    GlowColors colors{-1, -1, -1, -1};
    GlowColors keys{-1, -1, -1, -1};

    GlowPalette() = default;
    explicit GlowPalette(const GlowColors& rgb) noexcept;
};

struct DisplayPageState
{
    FieldEnvironment environment{};
    std::optional<GlowPalette> glow_override;
    TailoredAuraPageData tailored_auras{};
    FixtureList fixtures{};

    struct LampPost
    {
        std::uint32_t id = 0;
        detail::ProjectedPoint foot{};
        FixtureMotion motion{};
    };

    std::array<LampPost, FixtureList::kCapacity> posts{};
    std::size_t post_count = 0U;
    std::array<FieldCaster, FieldCaster::kCapacity> casters{};
    std::size_t caster_count = 0U;
    bool light = false;
    bool light_sources = false;
    bool column_emitted = false;
    bool material_normal = false;
    bool battle_reveal = false;
    bool battle_reveal_midpoint = false;
    bool scene_depth = false;
    bool scene_depth_midpoint = false;
    float projection_focal = 0.0F;
    float projection_cx = 0.0F;
    float projection_cy = 0.0F;
    bool projection_valid = false;
    OverlayLayerState game_ui = OverlayLayerState::Empty;
    OverlayLayerState top_fade = OverlayLayerState::Empty;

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

    void ClearOverlayLayers() noexcept { game_ui = top_fade = OverlayLayerState::Empty; }

    void ClearLightAndReveal() noexcept
    {
        light = battle_reveal = battle_reveal_midpoint = false;
        scene_depth = scene_depth_midpoint = false;
        light_sources = material_normal = projection_valid = false;
        fixtures.count = post_count = caster_count = 0U;
        tailored_auras.Clear();
    }

    void ClearAuxAttachments() noexcept
    {
        fixtures.count = post_count = caster_count = 0U;
        projection_focal = 0.0F;
        projection_cx = 0.0F;
        projection_cy = 0.0F;
        projection_valid = false;
        material_normal = battle_reveal = battle_reveal_midpoint = scene_depth =
            scene_depth_midpoint = false;
        ClearOverlayLayers();
    }

    void SetEnvironment(const FieldEnvironment& env) noexcept;

    void BeginLight(const FieldEnvironment& env, bool has_sources) noexcept
    {
        SetEnvironment(env);
        light = true;
        light_sources = has_sources;
        column_emitted = false;
        ClearAuxAttachments();
    }

    void MirrorFrom(const DisplayPageState& src) noexcept
    {
        environment = src.environment;
        glow_override = src.glow_override;
        tailored_auras = src.tailored_auras;
        fixtures = src.fixtures;
        posts = src.posts;
        post_count = src.post_count;
        casters = src.casters;
        caster_count = src.caster_count;
        light = true;
        light_sources = src.light_sources;
        material_normal = src.material_normal;
        battle_reveal = src.battle_reveal;
        scene_depth = src.scene_depth;
        projection_focal = src.projection_focal;
        projection_cx = src.projection_cx;
        projection_cy = src.projection_cy;
        projection_valid = src.projection_valid;
        battle_reveal_midpoint = scene_depth_midpoint = false;
        ClearOverlayLayers();
    }

    void Reset() noexcept { *this = {}; }
};

struct FrameTimingStats
{
    double last_frame_time_us = 0.0;
    double last_draw_time_us = 0.0;
    double target_frame_time_us = 0.0;
    std::uint64_t total_frames = 0U;
    bool using_driver_vsync = false;
};

constexpr std::size_t kLayerCompositeUboBytes = 96U;

struct LayerCompositeUbo
{
    static constexpr std::size_t kVec4Count = 4U;
    static constexpr unsigned kLinearInput = 2U;
    static constexpr unsigned kCarryFacet = 4U;
    static constexpr unsigned kShadowPlane = 8U;

    std::array<float, kVec4Count> src_rect{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> layer_uv_rect{0.0F, 0.0F, 1.0F, 1.0F};
    std::array<float, 2> tex_size{1.0F, 1.0F};
    std::array<float, 2> flags{0.0F, 0.0F};
    std::array<float, kVec4Count> mode_info{};
    std::array<float, kVec4Count> facet_rect{};
    float facet_gain = 0.0F;
    std::array<float, 3> reserved{};
};

static_assert(sizeof(LayerCompositeUbo) == kLayerCompositeUboBytes);

struct PresentHdrUbo
{
    float swapchain_mode = 0.0F;
    float tonemap_mode = 0.0F;
    float paper_white_nits = 200.0F;
    float peak_nits = 1000.0F;
    std::uint32_t facet_alpha = 0U;
    std::array<std::uint32_t, 3> reserved{};
};

struct GPUPresentConfig
{
    FrameTimingStats stats{};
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
    std::uint8_t scenery_limits = 0;

    [[nodiscard]] bool FrameLeftStage(std::size_t page) const noexcept
    {
        return light_controls.wide_boss_framing && pages[page].light &&
               (pages[page].environment.flags & SceneEnvFlagLeftStage) != 0U;
    }

    void ClipScenery(SDL_Rect& clip, int extra, int pan) const noexcept
    {
        const bool scenery = draw_bucket == psx::DrawBucket::FieldScene ||
                             draw_bucket == psx::DrawBucket::SceneBack ||
                             (pan && draw_bucket == psx::DrawBucket::BattleScene);
        if (!scenery || scenery_limits == 0 || extra <= 0 || clip.x != 0 ||
            clip.w != psx::kRetailViewportWidth + 2 * extra)
        {
            return;
        }
        const auto inset = [](int units, int margin)
        {
            const int limit = units * SceneWingUnit;
            return limit > 0 && limit < margin ? margin - limit : 0;
        };
        const int left = inset(scenery_limits & SceneWingMask, extra + pan);
        clip.x += left;
        clip.w -= left + inset(scenery_limits >> SceneWingBits, extra - pan);
    }

    LayerIsolationDebugMode layer_isolation_debug = LayerIsolationDebugMode::Composite;
    std::optional<FieldEnvironment> pending_world_env;
    bool accepting_auras = false;
    TailoredAuraPageData staging_auras{};
    TailoredAuraPageData pending_world_auras{};
    std::uint64_t next_aura_page_serial = 1U;
    float facet_gain = 0.0F; // strength from the current frame's world-light pass
    bool facet_shadows = false;

    bool render_overrides_scene = false;
    bool render_overrides_any = false;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Silhouette;
    PendingBattleReveal pending_battle_reveal{};
    SpellRadianceCallback spell_radiance_cb = nullptr;
    SustainedAuraCallback sustained_aura_cb = nullptr;
    std::optional<std::uint64_t> last_weather_tick;
    float last_weather_cam_x = 0.0F;
    float last_weather_cam_y = 0.0F;
    std::uint16_t last_weather_area_id = 0xFFFFU;
    bool last_weather_in_battle = false;
    bool cam_delta_valid = false;

    // The paint stays stable when the last lamp crosses the edge of the view.
    [[nodiscard]] bool TrimScenery() const noexcept
    {
        return light_controls.base_light < 100 && LightMode() != RadianceLightMode::Off &&
               feature_caps.tier != GpuFeatureTier::Basic;
    }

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
               field_effects.surface_sheen != 0 || field_effects.status_aura_fx != 0 ||
               field_effects.spell_particles != 0 || field_effects.combat_particles != 0 ||
               render_overrides_scene;
    }

    [[nodiscard]] bool SpriteContours() const noexcept
    {
        return post_effects.sprite_contours && internal_res > 1U;
    }

    [[nodiscard]] bool Deband() const noexcept
    {
        return dither_setting == static_cast<int>(DitherMode::Deband);
    }

    // Both operations read assembled world colors before any halos or interface layers.
    [[nodiscard]] bool FilterPaint() const noexcept { return Deband() || SpriteContours(); }

    // Standalone outline and halo filters need coverage without a lighting or depth pass.
    [[nodiscard]] bool PostNeedsCoverage() const noexcept
    {
        return post_effects.bloom != 0 || display_effect == DisplayEffect::SelectiveGlow ||
               SpriteContours();
    }

    [[nodiscard]] bool PostNeedsDepth() const noexcept
    {
        return (post_effects.depth_of_field != 0 || field_effects.depth_fog != 0 ||
                post_aa_mode == PostAaMode::Smaa) &&
               feature_caps.supports_scene_depth_mrt && feature_caps.tier != GpuFeatureTier::Basic;
    }

    [[nodiscard]] bool TerrainAa() const noexcept
    {
        return light_controls.diorama_details &&
               (post_aa_mode != PostAaMode::None || aa_mode == AntiAliasMode::Ssaa2x);
    }

    // A sprite only loses its painted shadow when a cast shadow can take its place.
    [[nodiscard]] bool HidesPaintedShadows() const noexcept
    {
        return light_controls.hide_painted_shadows && soft_shadows != 0;
    }

    [[nodiscard]] bool LightingEnabled() const noexcept
    {
        return SceneEffectsEnabled() || field_effects.Enabled() || render_overrides_any ||
               PostNeedsDepth() || TerrainAa();
    }

    [[nodiscard]] bool LayerIsolationEligible(bool display_rgb24,
                                              bool has_wide_target) const noexcept
    {
        if (display_rgb24 || debug_show_vram || !has_wide_target ||
            layer_isolation_debug == LayerIsolationDebugMode::Disabled)
        {
            return false;
        }
        return (light_controls.diorama_details && hdr.tonemap != TonemapMode::None) ||
               LightingEnabled() || post_aa_mode != PostAaMode::None || post_effects.Enabled() ||
               FilterPaint() || layer_isolation_debug != LayerIsolationDebugMode::Composite ||
               HasActiveWeatherParticles(pages[0].environment.area_id) ||
               HasActiveWeatherParticles(pages[1].environment.area_id);
    }

    enum class WidescreenModeKind : std::uint8_t
    {
        Off = 0,
        Auto = 1,
        Preset = 2,
        ManualCols = 3,
    };

    struct WidescreenConfig
    {
        WidescreenModeKind kind = WidescreenModeKind::Off;
        int preset_or_cols = 0;
        bool dirty = false;

        [[nodiscard]] bool IsAuto() const noexcept { return kind == WidescreenModeKind::Auto; }

        [[nodiscard]] bool IsPreset() const noexcept { return kind == WidescreenModeKind::Preset; }

        [[nodiscard]] bool IsDynamic() const noexcept { return IsAuto() || IsPreset(); }
    };

    GlowPalette user_glow{};

    [[nodiscard]] const GlowPalette& GlowForPage(std::size_t page) const noexcept
    {
        const auto& scoped = pages[page].glow_override;
        return scoped ? *scoped : user_glow;
    }

    TexturePolicy texture_policy = TexturePolicy::All;
    AspectMode present_aspect_mode = AspectMode::Fit;
    WidescreenConfig widescreen{};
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
            return mode != SceneAspectMode::Explicit4x3 && world_tick_lease.has_value() &&
                   draw_tick <= *world_tick_lease + kWorldFrameLifetime;
        }

        // Returns true when transitioning Wide -> 4:3 so the display target rebuilds.
        bool OnSceneLayer(std::uint8_t env_flags, psx::SceneLayer layer, bool display_rgb24,
                          std::uint64_t vblank_tick) noexcept;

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
    bool flash_was_active = false;
    std::uint64_t flash_last_update_ns = 0ULL;
    std::array<std::uint64_t, 4U> flash_onset_ns{};
    std::size_t flash_onset_count = 0U;

    void RecordFlashSample(int peak_rgb, bool saturated_red) noexcept
    {
        constexpr int kFlashThreshold = 216 * 3;
        constexpr float kChannel8MaxF = 255.0F * 3.0F;
        if (peak_rgb >= kFlashThreshold)
        {
            frame_flash_peak =
                std::max(frame_flash_peak, static_cast<float>(peak_rgb) / kChannel8MaxF);
        }
        else if (saturated_red)
        {
            constexpr float kRedFlashDampStrength = 0.85F;
            frame_flash_peak = std::max(frame_flash_peak, kRedFlashDampStrength);
        }
    }

    void StepFlashGovernor(std::uint64_t now_ns) noexcept
    {
        if (!flash_reduction)
        {
            flash_damp_alpha = 0.0F;
            flash_was_active = false;
            flash_onset_count = 0U;
            flash_last_update_ns = 0ULL;
            frame_flash_peak = 0.0F;
            return;
        }
        constexpr std::uint64_t kOneSecondNs = 1'000'000'000ULL;
        constexpr float kWallClockDecayPerSec = 4.5F;
        constexpr float kStrobeGovernorBoost = 1.45F;
        constexpr float kStrobeGovernorHoldFloor = 1.0F;
        const float dt_sec =
            flash_last_update_ns > 0ULL && now_ns >= flash_last_update_ns
                ? std::min(0.25F, static_cast<float>(now_ns - flash_last_update_ns) * 1.0e-9F)
                : (1.0F / 60.0F);
        flash_last_update_ns = now_ns;
        std::size_t kept = 0U;
        for (std::size_t i = 0U; i < flash_onset_count; ++i)
        {
            if (now_ns >= flash_onset_ns[i] && (now_ns - flash_onset_ns[i]) <= kOneSecondNs)
            {
                flash_onset_ns[kept++] = flash_onset_ns[i];
            }
        }
        flash_onset_count = kept;
        const bool active_now = frame_flash_peak > 0.0F;
        if (active_now && !flash_was_active)
        {
            if (flash_onset_count < flash_onset_ns.size())
            {
                flash_onset_ns[flash_onset_count++] = now_ns;
            }
            else
            {
                for (std::size_t i = 1U; i < flash_onset_ns.size(); ++i)
                {
                    flash_onset_ns[i - 1U] = flash_onset_ns[i];
                }
                flash_onset_ns.back() = now_ns;
            }
        }
        flash_was_active = active_now;
        const bool strobe_exceeded = flash_onset_count >= flash_onset_ns.size();
        if (active_now)
        {
            const float target = strobe_exceeded ? std::max(frame_flash_peak, kStrobeGovernorBoost)
                                                 : frame_flash_peak;
            flash_damp_alpha = std::max(flash_damp_alpha, target);
        }
        else if (strobe_exceeded)
        {
            // Hold damping through the 1-second window so >3 Hz strobing cannot oscillate bright.
            flash_damp_alpha = std::max(flash_damp_alpha, kStrobeGovernorHoldFloor);
        }
        else
        {
            flash_damp_alpha = std::max(0.0F, flash_damp_alpha - (kWallClockDecayPerSec * dt_sec));
        }
        frame_flash_peak = 0.0F;
    }

    static void ClampShakeAxis(int& origin, int& extent, int tex_extent, int shift) noexcept
    {
        const int need = std::abs(shift);
        const int slack = std::min(origin, std::max(0, tex_extent - (origin + extent)));
        if (need > slack && extent > 8)
        {
            const int trim = std::min(need - slack, (extent - 8) / 2);
            origin += trim;
            extent -= trim * 2;
        }
        origin = core::math::Clamp(origin + shift, 0, std::max(0, tex_extent - extent));
    }

    SDL_Rect last_dst_rect{0, 0, 0, 0};
    float last_src_x0 = 0.0F;
    float last_src_y0 = 0.0F;
    float last_src_w = 0.0F;
    float last_src_h = 0.0F;
    psx::DisplayPages::Id last_game_frame = 0;

    static constexpr unsigned kInternalResAuto = 0U;
    static constexpr unsigned kInternalResMax = 16U;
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
    bool headless_drawable = false;
    bool continuous_offscreen = false;
    VsyncMode vsync_mode = VsyncMode::Auto;
    std::optional<VsyncMode> pending_vsync_mode;

    [[nodiscard]] VsyncMode EffectiveVsyncMode() const noexcept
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
    bool replaying = false;
    bool replay_world_layer = false;
    bool replay_dirty = false;
    platform::gfx::detail::FieldMotion motion;
    platform::gfx::detail::FrameReplayLog frame_replay;
};

enum class MoviePhase : std::uint8_t
{
    Idle = 0,
    Armed = 1,
    Playing = 2,
    Finished = 3
};

struct MoviePlaybackState
{
    std::unique_ptr<IMovieSource> source;
    MoviePhase phase = MoviePhase::Idle;
    std::uint64_t start_tick = 0U;
    std::optional<std::uint64_t> last_tick;
    void Arm(std::unique_ptr<IMovieSource> next) noexcept;
    void StartIfArmed(std::uint64_t now_tick) noexcept;
    void Reset() noexcept;
};

enum class PresentTargetKind : std::uint8_t
{
    Blank = 0,
    DebugVram = 1,
    Rgb24Movie = 2,
    Rgb24Native = 3,
    FieldMidpoint = 4,
    WideTarget = 5,
    DisplayScaled = 6,
    Vram1x = 7,
};

namespace detail
{
inline constexpr int kPageTexels = 256;
enum class TextureLevels : std::uint8_t
{
    Base,
    Full,
};
[[nodiscard]] GPUTextureHandle GenerateUpscaledTexture(const ITextureUpscaler& upscaler,
                                                       const TexWindowParams& window,
                                                       const SDL_Rect& rect, int scale);
[[nodiscard]] GPUTextureHandle
CreateAndUploadUpscaledTexture(unsigned width, unsigned height,
                               std::span<const std::uint32_t> pixels,
                               TextureLevels chain = TextureLevels::Base);
}

// Unlike generated textures, page replacements survive scale changes. GPU
// handles are disposable, but the selected images remain bound until a mod changes.
struct PageOverrides
{
    struct Layer
    {
        psx::TextureOverride image;
        detail::GPUTextureHandle texture;
    };

    std::vector<Layer> layers;
    std::uint32_t pages = 0;

    [[nodiscard]] bool Covers(unsigned tpage) const noexcept
    {
        return HasOverridePage(pages, tpage);
    }

    [[nodiscard]] const Layer* Resolve(const detail::GPUVertex& vertex)
    {
        return Covers(vertex.tpage) ? ResolveOnPage(vertex) : nullptr;
    }

private:
    [[nodiscard]] const Layer* ResolveOnPage(const detail::GPUVertex& vertex);
};

struct GPUContext : psx::GPURegisters
{
    std::unique_ptr<ITextureSource> textures;
    SpellSource spell_source;
    MoviePlaybackState movie;

    GPUDeviceResources res;
    GPUVramTargets targets;
    GPUBatchState batch;
    GPUTexScaleCache tex_cache;
    PageOverrides overrides;
    GPUPresentConfig present;
    GPUMotionState motion_state;

    void ReleasePageTextures() noexcept
    {
        if (overrides.layers.empty())
        {
            return;
        }
        motion_state.motion.fractional.valid = false;
        for (auto& layer : overrides.layers)
        {
            layer.texture.Reset();
        }
    }

    [[nodiscard]] bool SceneEffectsEnabled() const noexcept
    {
        return present.SceneEffectsEnabled();
    }

    [[nodiscard]] bool LightingEnabled() const noexcept { return present.LightingEnabled(); }

    [[nodiscard]] bool WorldPackets() const noexcept
    {
        // The ordering table still owns sprites when lighting passes are disabled.
        return present.scene_layer == psx::SceneLayer::World || motion_state.replay_world_layer;
    }

    platform::gfx::IOverlayHooks* overlay_hooks = nullptr;
    platform::gfx::detail::DecodePsxFn decode_psx_fn = nullptr;
    platform::gfx::detail::ResolveUpscalerFn resolve_upscaler_fn = nullptr;
    void (*scene_filter_fn)(detail::FrameCommands, platform::gfx::detail::PassSource&) = nullptr;
    void (*layer_composite_fn)(detail::FrameCommands, platform::gfx::detail::PassSource&,
                               const SDL_Rect&, const SDL_Rect&, int, bool) = nullptr;
    void (*flatten_layer_pages_fn)(detail::FrameCommands, std::size_t) = nullptr;
    platform::gfx::detail::PostFilterFn post_filter_fn = nullptr;
    void (*post_warm_fn)() = nullptr;
    void (*clear_lighting_gather)(SDL_GPUTexture*) noexcept = nullptr;
    void (*gpu_rebuild_fn)(void*) noexcept = nullptr;
    void* gpu_rebuild_user = nullptr;
};

inline void ClearLightingGatherCache(GPUContext& gpu, SDL_GPUTexture* retiring = nullptr) noexcept
{
    if (gpu.clear_lighting_gather != nullptr)
    {
        gpu.clear_lighting_gather(retiring);
    }
}

} // namespace platform::gfx
