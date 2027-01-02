#pragma once

#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/sdl/sdl_state.h"
#include "engine/platform/video/shader_contracts.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx
{
struct GPUContext;
}

namespace platform::gfx::detail
{

inline constexpr std::size_t kVec4Count = 4U;
inline constexpr std::size_t kMaxLocal3DLights = 3U;
inline constexpr std::size_t kMaxCombatantAnchors = 6U;
inline constexpr float kOffscreenCoord = -1000.0F;
inline constexpr float kNoSplitProjection = -10000.0F;
inline constexpr float kDefaultRoughness = 0.82F;
inline constexpr float kDefaultSunDiag = 0.7071F;
inline constexpr std::size_t kLightSceneModUboBytes = 688U;
inline constexpr std::size_t kLightAoModUboBytes = 496U;
inline constexpr std::size_t kLightCompositeModUboBytes = 704U;
inline constexpr std::size_t kFieldModUboBytes = 112U;

inline constexpr std::size_t kMaxEmitterRules = SCENE_MAX_EMITTER_RULES;
inline constexpr std::size_t kLightMaskModUboBytes = 2080U;
inline constexpr std::size_t kRuleHeaderSpellState = 2U;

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
    SpriteFloorUbo floors{};
};

static_assert(offsetof(FragUbo, floors) == 3U * sizeof(std::array<float, kVec4Count>));

struct alignas(16) BattleActorUbo
{
    std::array<float, kVec4Count> role{};
};

struct LightMaskModUbo
{
    std::array<float, kVec4Count> spell_mod{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<std::int32_t, kVec4Count> rule_header{0, 0, 0, 0};
    std::array<EmitterRuleEntry, kMaxEmitterRules> rules{};
};

static_assert(sizeof(LightMaskModUbo) == kLightMaskModUboBytes);

LightMaskModUbo BuildLightMaskModUbo(const FieldEnvironment& field,
                                     std::span<const RenderVRAMLightRule> rules);

struct alignas(16) GroundLight
{
    std::array<float, kVec4Count> source{};
    std::array<float, kVec4Count> foot{};
    std::array<float, kVec4Count> color{};
    bool operator==(const GroundLight&) const = default;
};

struct alignas(16) LightSceneModUbo
{
    std::array<float, kVec4Count> header{0.0F, 1.0F, 0.0F, 0.0F};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> pos_radius{};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> color_pad{};
    std::array<float, kVec4Count> view{160.0F, 120.0F, 1000.0F, 0.0F};
    std::array<GroundLight, kMaxLocal3DLights> ground{};
    bool operator==(const LightSceneModUbo&) const = default;
};

struct alignas(16) LightAoModUbo
{
    std::array<float, kVec4Count> mod_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_map_params{0.0F, 0.0F, kOffscreenCoord, kOffscreenCoord};
    std::array<float, kVec4Count> dom_light_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> volume{};
    std::array<float, kVec4Count> view{160.0F, 120.0F, 1000.0F, 0.0F};
    std::array<float, kVec4Count> key{0.45F, -0.78F, -0.43F, 0.08F};
    std::array<float, kVec4Count> trace{0.0F, 12.0F, 1.0F, 48.0F};
    std::array<std::array<float, kVec4Count>, kMaxLocal3DLights> pos_zr{};
    std::array<std::array<float, kVec4Count>, kMaxLocal3DLights> local_params{};
    std::array<float, kVec4Count> ground_axis_count{};
    std::array<std::array<float, kVec4Count>, FieldCaster::kCapacity> casters{};
    bool operator==(const LightAoModUbo&) const = default;
};

struct alignas(16) CombatantAnchorRecord
{
    std::array<float, kVec4Count> pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> col{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> foot{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
};

struct alignas(16) LightCompositeModUbo
{
    std::array<float, kVec4Count> mat_ground{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> mat_actor{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> mat_raised{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> gain_rim_ao{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> sun_dir_pad{kDefaultSunDiag, kDefaultSunDiag, 0.0F, 0.0F};
    std::array<float, kVec4Count> hdr_shadow_params{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, kVec4Count> depth_wet_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> eye_candy_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> eye_candy_time{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> modern_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> battle_focus_pos{kOffscreenCoord, kOffscreenCoord,
                                                   kOffscreenCoord, kOffscreenCoord};
    std::array<float, kVec4Count> battle_impact_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> battle_impact_color{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> direct_light_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> direct_light_color{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<CombatantAnchorRecord, kMaxCombatantAnchors> anchors{};
    std::array<float, kVec4Count> exp_mode_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> style_control_params{0.0F, 0.0F, 0.0F, kNoSplitProjection};
    std::array<float, kVec4Count> view{160.0F, 120.0F, 1000.0F, 0.0F};
    std::array<float, kVec4Count> key{0.45F, -0.78F, -0.43F, 0.08F};
    std::array<float, kVec4Count> local_ctrl{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<std::array<float, kVec4Count>, kMaxLocal3DLights> pos_zr{};
    std::array<std::array<float, kVec4Count>, kMaxLocal3DLights> linear_rgbi{};
};

struct alignas(16) FieldModUbo
{
    std::array<float, kVec4Count> fog_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> tint_params{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, kVec4Count> reflect_params{0.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> style_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> fx_scale{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, kVec4Count> ambient_tint{};
    std::array<float, kVec4Count> key_tint{};
};

static_assert(sizeof(LightSceneModUbo) == kLightSceneModUboBytes);
static_assert(offsetof(LightSceneModUbo, pos_radius) == 16U);
static_assert(offsetof(LightSceneModUbo, color_pad) == 272U);
static_assert(offsetof(LightSceneModUbo, view) == 528U);
static_assert(offsetof(LightSceneModUbo, ground) == 544U);
static_assert(sizeof(GroundLight) == 48U);
static_assert(sizeof(LightAoModUbo) == kLightAoModUboBytes);
static_assert(offsetof(LightAoModUbo, view) == 80U);
static_assert(offsetof(LightAoModUbo, key) == 96U);
static_assert(offsetof(LightAoModUbo, trace) == 112U);
static_assert(offsetof(LightAoModUbo, pos_zr) == 128U);
static_assert(offsetof(LightAoModUbo, local_params) == 176U);
static_assert(offsetof(LightAoModUbo, ground_axis_count) == 224U);
static_assert(offsetof(LightAoModUbo, casters) == 240U);
static_assert(sizeof(CombatantAnchorRecord) == 48U);
static_assert(offsetof(CombatantAnchorRecord, pos) == 0U);
static_assert(offsetof(CombatantAnchorRecord, col) == 16U);
static_assert(offsetof(CombatantAnchorRecord, foot) == 32U);
static_assert(sizeof(LightCompositeModUbo) == kLightCompositeModUboBytes);
static_assert(offsetof(LightCompositeModUbo, direct_light_color) == 224U);
static_assert(offsetof(LightCompositeModUbo, anchors) == 240U);
static_assert(offsetof(LightCompositeModUbo, exp_mode_params) == 528U);
static_assert(offsetof(LightCompositeModUbo, style_control_params) == 544U);
static_assert(offsetof(LightCompositeModUbo, view) == 560U);
static_assert(offsetof(LightCompositeModUbo, key) == 576U);
static_assert(offsetof(LightCompositeModUbo, local_ctrl) == 592U);
static_assert(offsetof(LightCompositeModUbo, pos_zr) == 608U);
static_assert(offsetof(LightCompositeModUbo, linear_rgbi) == 656U);
static_assert(sizeof(FieldModUbo) == kFieldModUboBytes);

struct SelectedLocal3DLight
{
    float x = kOffscreenCoord;
    float y = kOffscreenCoord;
    float view_z = 0.0F;
    float range_px = 0.0F;
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float intensity = 0.0F;
    float emitter_radius_px = 4.0F;
    bool glass = false;
};

struct FieldLightCamera
{
    float focal = 0.0F;
    float cx = 0.0F;
    float cy = 0.0F;
    std::array<double, 3> translation{};

    [[nodiscard]] bool Project(const SceneCamera& camera, RenderDynamicLight& light) const noexcept;
};

struct LightView
{
    SDL_Rect rect{};
    PresentUbo ubo{};
    int spacing = 4;
    int levels = 4;
    float reach = 0.8F;
    float refine_flag = 0.5F;
    LightSceneModUbo lights{};
    std::size_t dominant = 0U;
    bool dominant_spell = false;
    std::array<float, 4> shadow_source{};
    std::size_t local_3d_count = 0U;
    std::array<SelectedLocal3DLight, kMaxLocal3DLights> local_3d{};
    bool interpolated = false;
    FieldLightCamera sample{};
};

void RecordLightGeometry(GPUContext& gpu, std::span<const GPUVertex> verts, bool textured,
                         bool semi) noexcept;
void SetFieldCasters(LightAoModUbo& out, const GPUContext& gpu, const LightView& view,
                     const FieldEnvironment& field) noexcept;
[[nodiscard]] std::array<float, kVec4Count>
ProjectLampFoot(const DisplayPageState& page, std::uint32_t post_owner, ProjectedPoint foot,
                const LightView& view, int margin, RenderDynamicLight& light);

struct LinearRgb
{
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
};

struct LightViewAnchor
{
    float x = kOffscreenCoord;
    float y = kOffscreenCoord;
};

struct AtmosphereLightingProfile
{
    float key_elevation = 0.78F;
    float key_angular_radius = 0.075F;
    float shadow_strength_mult = 1.0F;
    float shadow_softness_mult = 1.0F;
    float wetness = 0.0F;
};

struct AtmosphereFogParams
{
    std::uint32_t color_rgb = 0xA8B8CCU;
    float density = 0.0F;
};

[[nodiscard]] AtmosphereLightingProfile
ResolveAtmosphereLightingProfile(float sun_phase, int clock_mode, int weather_mode,
                                 SceneEnvironment region, bool has_sun_azimuth,
                                 float weather_strength = 1.0F) noexcept;
[[nodiscard]] AtmosphereFogParams ResolveAtmosphereFog(float sun_phase, int clock_mode,
                                                       int weather_mode, SceneEnvironment region,
                                                       int depth_fog_level,
                                                       const RenderAtmosphereOverride& atmo,
                                                       float weather_strength = 1.0F) noexcept;

[[nodiscard]] LinearRgb Rgb24ToLinear(std::uint32_t rgb) noexcept;
[[nodiscard]] SDL_GPUTextureFormat BloomMipFormat() noexcept;
[[nodiscard]] SDL_GPUTexture* EnsureFallbackTex(FrameCommands cmd, GPUTextureHandle& slot,
                                                const std::array<std::uint8_t, 4>& pixel);
[[nodiscard]] SDL_GPUTexture* EnsureNormalFallbackTex(FrameCommands cmd);
[[nodiscard]] SDL_GPUTexture* EnsureWhiteFallbackTex(FrameCommands cmd);
[[nodiscard]] SDL_GPUComputePipeline* EnsureLightOccupancyPipeline();
[[nodiscard]] SDL_GPUTexture* FindRadianceTiles(FrameCommands cmd, SDL_GPUTexture* scene);
[[nodiscard]] SDL_GPUTexture* EnsureLivePostTarget(PostSlot canonical_slot,
                                                   SDL_GPUTexture* current_src_tex, unsigned w,
                                                   unsigned h, SDL_GPUTextureFormat fmt);
[[nodiscard]] bool ValidSceneScreenPos(int x, int y) noexcept;
[[nodiscard]] LightViewAnchor ProjectScreenToLightView(float sx, float sy, int wide_margin,
                                                       const PresentUbo& view_ubo) noexcept;
[[nodiscard]] int EffectiveExperimentalShadowMode(const GPUContext& gpu,
                                                  SceneEnvironment region) noexcept;
[[nodiscard]] int ApplyBoolOverride(int base_level, std::optional<bool> override_val) noexcept;
[[nodiscard]] float ProjectionFocalPixels(const GPUContext& gpu, const PresentUbo& view) noexcept;
[[nodiscard]] std::array<float, kVec4Count>
BuildViewProjectionVec(const GPUContext& gpu, const PresentUbo& view, bool has_depth,
                       const FieldLightCamera& sample = {}) noexcept;
[[nodiscard]] FieldLightCamera BuildFieldLightCamera(const GPUContext& gpu, const LightView& view,
                                                     const FieldEnvironment& field) noexcept;
[[nodiscard]] bool PrepareLightEmitters(LightView& view, const FieldEnvironment& field,
                                        bool include_retail, bool has_depth,
                                        float sun_phase = -1.0F);
void ResetLocalLightTracker() noexcept;
void ResetAuraPresentationTracker() noexcept;

struct alignas(16) TailLayerUbo
{
    ShaderVec4 radiance{};
    ShaderVec4 motion{};
    ShaderVec4 band{};
    ShaderVec4 segment{};
    ShaderVec4 shape{};
    ShaderVec4 trim{};
};

struct alignas(16) TailRowUbo
{
    ShaderVec4 pose{};
    std::array<ShaderVec4, 2> guard{};
    ShaderVec4 limits{};
    std::array<TailLayerUbo, 2> layer{};
};

static_assert(sizeof(TailLayerUbo) == 96U);
static_assert(sizeof(TailRowUbo) == 256U);

[[nodiscard]] bool PackTailoredAura(const TailoredAuraPageData& auras,
                                    const BattleCombatantVisual& c, const GPUPresentConfig& present,
                                    TailRowUbo& out) noexcept;

struct AuraSelectionResult
{
    std::array<std::int32_t, 12> slot_to_row{};
    std::array<ShaderVec4, kMaxCombatantAnchors> aura_meta{};
    std::array<ShaderVec4, kMaxCombatantAnchors> owner_foot_z_clear{};
    std::array<ShaderVec4, kMaxCombatantAnchors> owner_bounds{};
    std::array<TailRowUbo, kMaxCombatantAnchors> tail_rows{};
    std::uint32_t tailored_row_mask = 0U;
    std::size_t anchor_count = 0U;
    float anim_time_sec = 0.0F;
    bool has_active_aura = false;
    bool muted = false;
};

[[nodiscard]] LightAoModUbo BuildLightAoModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                               bool has_depth, float sun_phase,
                                               const RenderAtmosphereOverride& atmo,
                                               const LightView& view);
[[nodiscard]] FrameRenderContextUbo BuildFrameRenderContextUbo(
    const GPUContext& gpu, const FieldEnvironment& field, const LightView& view, float sun_phase,
    const RenderAtmosphereOverride& atmo, int color_grade_mode = 0, int time_variant = 0) noexcept;
[[nodiscard]] StylizedShadingUbo BuildStylizedShadingUbo(const GPUContext& gpu,
                                                         SceneEnvironment region) noexcept;
[[nodiscard]] AuraStyleUbo BuildAuraStyleUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                             const LightView& view, float fade,
                                             bool has_depth) noexcept;

struct alignas(16) CompositeStyleBundleUbo
{
    StylizedShadingUbo style{};
    AuraStyleUbo aura{};
    std::array<CombatantAnchorUbo, kMaxCombatantAnchors> combatants{};
    std::array<ShaderVec4, kMaxCombatantAnchors> auraMeta{};
    std::array<TailRowUbo, kMaxCombatantAnchors> tailRows{};
};

static_assert(sizeof(CompositeStyleBundleUbo) == 2096U);
static_assert(offsetof(CompositeStyleBundleUbo, auraMeta) == 464U);
static_assert(offsetof(CompositeStyleBundleUbo, tailRows) == 560U);

[[nodiscard]] AuraSelectionResult ResolveAuraPresentation(const GPUContext& gpu,
                                                          const FieldEnvironment& field,
                                                          const LightView& view,
                                                          LightCompositeModUbo& mod_ubo) noexcept;

[[nodiscard]] CompositeStyleBundleUbo
BuildCompositeStyleBundleUbo(const GPUContext& gpu, const FieldEnvironment& field,
                             const LightView& view, float fade, bool has_depth,
                             const LightCompositeModUbo& mod_ubo,
                             const AuraSelectionResult& aura_sel) noexcept;
[[nodiscard]] SDL_GPUTexture* BuildAuraField(FrameCommands cmd, const LightView& view,
                                             SDL_GPUTexture* src, SDL_GPUTexture* mask,
                                             SDL_GPUTexture* surface_aux, SDL_GPUTexture* depth_tex,
                                             const FieldEnvironment& field,
                                             LightCompositeModUbo& mod_ubo,
                                             AuraSelectionResult& aura_sel);
[[nodiscard]] SDL_GPUTexture* ComputeSoleContact(FrameCommands cmd, const LightView& view,
                                                 SDL_GPUTexture* mask, SDL_GPUTexture* depth_tex,
                                                 const LightAoModUbo& mod_ubo);
[[nodiscard]] FieldModUbo BuildFieldModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                           const FieldEffects& eff, float sun_phase,
                                           const RenderAtmosphereOverride& atmo,
                                           const RenderMaterialProfile& mat_g, bool has_tint,
                                           float refl_strength, bool has_depth);

[[nodiscard]] LightCompositeModUbo
BuildLightCompositeModUbo(const GPUContext& gpu, const FieldEnvironment& field, float sun_phase,
                          float fade, bool has_mat_buf, bool has_depth, bool has_light_vis,
                          const RenderAtmosphereOverride& atmo, const LightView& view);

SDL_GPUTexture* GatherAoShadow(FrameCommands cmd, const LightView& view, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* light, SDL_GPUTexture* cones,
                               SDL_GPUTexture* depth_tex, const FieldEnvironment& field,
                               float sun_phase, float fade, const LightAoModUbo& mod_ubo,
                               bool want_visibility, SDL_GPUTexture*& vis_out);
bool WantsLightVisibility(const LightView& view, const LightAoModUbo& ao) noexcept;

struct LightingGatherCacheResult
{
    SDL_GPUTexture* light = nullptr;
    SDL_GPUTexture* gather = nullptr;
    SDL_GPUTexture* vis = nullptr;
};

struct LightingGatherKey
{
    std::uint64_t scene_gen;
    std::uint64_t upload_clock;
    std::uint64_t clear_epoch;
    std::size_t shader_gen;
    std::size_t page;
    std::uint32_t field_frame;
    std::uint16_t light_atlas;
    bool midpoint;
    bool has_depth;
    bool want_visibility;
    SDL_GPUTexture* src;
    SDL_GPUTexture* mask;
    SDL_GPUTexture* depth;
    SceneColor color;
    SDL_GPUTextureFormat scene_format;
    SDL_GPUTextureFormat cascade_format;
    SDL_GPUTextureFormat ao_format;
    SDL_GPUTextureFormat depth_format;
    int spacing;
    int levels;
    float reach;
    float refine_flag;
    float sun_phase;
    float cam_yaw;
    PresentUbo ubo;
    LightSceneModUbo lights;
    LightAoModUbo ao_ubo;

    bool operator==(const LightingGatherKey&) const = default;
};

struct LightingGatherCache
{
    LightingGatherKey key{};
    LightingGatherCacheResult result{};
    std::uint64_t clear_epoch = 0U;

    void Clear() noexcept
    {
        key.src = key.mask = key.depth = nullptr;
        result = {};
        ++clear_epoch;
    }
};

} // namespace platform::gfx::detail
