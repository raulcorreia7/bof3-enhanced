#include "platform/video/sdl/scene_lights.h"

#include "platform/video/hdr_color.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace platform::gfx::detail
{
namespace
{

constexpr unsigned kRgbRedShift = 16U;
constexpr unsigned kRgbGreenShift = 8U;
constexpr std::uint32_t kRgbChannelMask = 0xFFU;
constexpr float kRgbChannelMax = 255.0F;
constexpr float kSrgbLinearCutoff = 0.04045F;
constexpr float kSrgbLinearScale = 12.92F;
constexpr float kSrgbCurveOffset = 0.055F;
constexpr float kSrgbCurveScale = 1.055F;
constexpr float kSrgbGamma = 2.4F;
constexpr float kFlickerEpsilon = 0.001F;
constexpr float kTwoPi = 6.28318530718F;
constexpr int kSceneMinScreenX = -(psx::kMaxWidescreenExtraCols + 64);
constexpr int kSceneMaxScreenX = kWideBaseWidth + psx::kMaxWidescreenExtraCols + 64;
constexpr int kSceneMaxScreenY = 260;
constexpr int kCombatantFootRaise = 16;
constexpr float kBattleSplitMinDistSq = 16.0F;
constexpr float kMidpointScale = 0.5F;
constexpr float kRegularRoleMode = 1.0F;
constexpr float kBossRoleMode = 2.0F;
constexpr float kMinImpactProgress = 0.001F;
constexpr float kMinImpactDuration = 0.001F;
constexpr float kAuraVisibleMin = 0.001F;
constexpr float kExperimentalAuraStrength = 0.72F;
constexpr int kExperimentalAuraMinMode = 2;

const std::array<float, 256U>& SrgbToLinearLut() noexcept
{
    static const std::array<float, 256U> kLut = []
    {
        std::array<float, 256U> lut{};
        for (std::size_t i = 0U; i < lut.size(); ++i)
        {
            const float c = static_cast<float>(i) / kRgbChannelMax;
            lut[i] = c <= kSrgbLinearCutoff
                         ? (c / kSrgbLinearScale)
                         : std::pow((c + kSrgbCurveOffset) / kSrgbCurveScale, kSrgbGamma);
        }
        return lut;
    }();
    return kLut;
}

float Rgb24ChannelToLinear(std::uint32_t rgb, unsigned shift) noexcept
{
    return SrgbToLinearLut()[(rgb >> shift) & kRgbChannelMask];
}

std::array<float, kVec4Count> PackMatProfile(const RenderMaterialProfile& m) noexcept
{
    return m.active ? std::array<float, kVec4Count>{m.roughness, m.metallic, m.normal_strength,
                                                    m.specular_strength}
                    : std::array<float, kVec4Count>{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
}

constexpr float WeatherWetnessForRegion(int weather, SceneEnvironment region) noexcept
{
    if (!IsOutside(region) && region != SceneWater)
    {
        return 0.0F;
    }
    constexpr int kRainMode = 2;
    constexpr int kSnowMode = 3;
    constexpr int kStormMode = 5;
    if (weather == kStormMode)
    {
        return 0.85F;
    }
    if (weather == kRainMode)
    {
        return 0.55F;
    }
    return weather == kSnowMode ? 0.22F : 0.0F;
}

std::uint32_t LerpRgb24(std::uint32_t a, std::uint32_t b, float t) noexcept
{
    const float w = std::clamp(t, 0.0F, 1.0F);
    const auto mix = [&](unsigned shift) -> std::uint32_t
    {
        const auto ca = static_cast<float>((a >> shift) & kRgbChannelMask);
        const auto cb = static_cast<float>((b >> shift) & kRgbChannelMask);
        const auto v =
            static_cast<std::uint32_t>(std::clamp(std::lround(ca + (cb - ca) * w), 0L, 255L));
        return v << shift;
    };
    return mix(kRgbRedShift) | mix(kRgbGreenShift) | mix(0U);
}

std::uint32_t FogColorForSolarPhase(float sun_phase, int clock_mode) noexcept
{
    constexpr std::uint32_t kDawnFog = 0xC89E82U;
    constexpr std::uint32_t kNoonFog = 0xA8B8CCU;
    constexpr std::uint32_t kGoldenFog = 0xD4A676U;
    constexpr std::uint32_t kDuskFog = 0x7A5E72U;
    constexpr std::uint32_t kBlueHourFog = 0x3E5278U;
    constexpr std::uint32_t kNightFog = 0x222D48U;
    constexpr std::uint32_t kOvercastFog = 0x8A95A2U;
    constexpr std::uint32_t kBloodMoonFog = 0x5A2A36U;
    if (clock_mode == 8)
    {
        return kBlueHourFog;
    }
    if (clock_mode == 9)
    {
        return kOvercastFog;
    }
    if (clock_mode == 10)
    {
        return kBloodMoonFog;
    }
    if (sun_phase < 0.0F)
    {
        return kNoonFog;
    }
    const float p = sun_phase - std::floor(sun_phase);
    if (p < 0.25F)
    {
        return LerpRgb24(kDawnFog, kNoonFog, p / 0.25F);
    }
    if (p < 0.41F)
    {
        return LerpRgb24(kNoonFog, kGoldenFog, (p - 0.25F) / 0.16F);
    }
    if (p < 0.50F)
    {
        return LerpRgb24(kGoldenFog, kDuskFog, (p - 0.41F) / 0.09F);
    }
    if (p < 0.75F)
    {
        return LerpRgb24(kDuskFog, kNightFog, (p - 0.50F) / 0.25F);
    }
    return LerpRgb24(kNightFog, kDawnFog, (p - 0.75F) / 0.25F);
}

std::array<float, kVec4Count> BuildDirectionalKeyVec(float sun_phase, float cam_yaw,
                                                     const RenderAtmosphereOverride& atmo,
                                                     const AtmosphereLightingProfile& prof) noexcept
{
    float wx = 0.92F;
    float wy = 0.10F;
    if (atmo.sun_azimuth.has_value())
    {
        const float az = *atmo.sun_azimuth;
        wx = std::cos(az) * 0.92F;
        wy = 0.56F + (0.28F * std::sin(az));
    }
    else if (sun_phase >= 0.0F)
    {
        const float az = sun_phase * kTwoPi;
        wx = std::cos(az) * 0.92F;
        wy = 0.56F + (0.28F * std::sin(az));
    }
    const float cy = std::cos(cam_yaw);
    const float sy = std::sin(cam_yaw);
    const float sx = (wx * cy) - (wy * sy);
    const float sz = (wx * sy) + (wy * cy);
    // (sx, sz) points along the shadow; negate X and use +Z for toward-light in view axes
    // (+X right, +Y down, +Z away from camera).
    const float lx = -sx;
    const float ly = -prof.key_elevation;
    const float lz = sz;
    const float len = std::sqrt((lx * lx) + (ly * ly) + (lz * lz));
    const float inv = len > 1e-4F ? (1.0F / len) : 1.0F;
    return {lx * inv, ly * inv, lz * inv, prof.key_angular_radius};
}

float ResolveTraceStepBudget(const GpuFeatureCapabilities& caps) noexcept
{
    if (caps.is_handheld_apu || caps.is_low_power_igpu || caps.tier == GpuFeatureTier::Standard ||
        caps.tier == GpuFeatureTier::Basic)
    {
        return 8.0F;
    }
    return caps.tier == GpuFeatureTier::Ultra ? 16.0F : 12.0F;
}

float ResolveProjectedLightViewZ(const FieldEnvironment& field, LightSpace space, float sx,
                                 float sy, float existing_view_z) noexcept
{
    if (existing_view_z > 0.0F && std::isfinite(existing_view_z))
    {
        return existing_view_z;
    }
    if (space == LightSpace::Actor)
    {
        if (IsBattleRegion(field.region) && field.active_actor_view_z > 0.0F)
        {
            return field.active_actor_view_z;
        }
        if (field.foot_view_z > 0.0F)
        {
            return field.foot_view_z;
        }
        return 0.0F;
    }
    if (IsBattleRegion(field.region))
    {
        float best_z = 0.0F;
        float best_d2 = 1e12F;
        const auto count =
            std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const BattleCombatantVisual& c = field.combatants[i];
            if (c.view_z <= 0.0F || !std::isfinite(c.view_z))
            {
                continue;
            }
            const float dx = static_cast<float>(c.screen_x) - sx;
            const float dy = static_cast<float>(c.screen_y) - sy;
            const float d2 = (dx * dx) + (dy * dy);
            if (d2 < best_d2)
            {
                best_d2 = d2;
                best_z = c.view_z;
            }
        }
        if (best_z > 0.0F)
        {
            return best_z;
        }
        if (field.target_actor_view_z > 0.0F)
        {
            return field.target_actor_view_z;
        }
        if (field.active_actor_view_z > 0.0F)
        {
            return field.active_actor_view_z;
        }
    }
    if (field.foot_view_z > 0.0F)
    {
        return field.foot_view_z;
    }
    return 0.0F;
}

bool ProjectViewLight(const LightViewQuery& query, RenderDynamicLight& light) noexcept
{
    float sx = light.x;
    float sy = light.y;
    if (light.space == LightSpace::World)
    {
        sx -= query.field.cam_x;
        sy -= query.field.cam_y;
    }
    else if (light.space == LightSpace::Actor)
    {
        if (IsBattleRegion(query.field.region) &&
            (query.field.battle_visual_flags & SceneBattleVisActiveActor) != 0U)
        {
            sx += static_cast<float>(query.field.active_actor_x);
            sy += static_cast<float>(query.field.active_actor_y);
        }
        else if (ValidSceneScreenPos(query.field.foot_x, query.field.foot_y))
        {
            sx += static_cast<float>(query.field.foot_x);
            sy += static_cast<float>(query.field.foot_y);
        }
        else
        {
            return false;
        }
    }
    const auto pos = ProjectScreenToLightView(sx, sy, query.wide_margin, query.view);
    if (pos.x + light.radius <= 0.0F || pos.y + light.radius <= 0.0F ||
        pos.x - light.radius >= query.view.dst_w || pos.y - light.radius >= query.view.dst_h ||
        light.color_rgb == 0U)
    {
        return false;
    }
    light.view_z = ResolveProjectedLightViewZ(query.field, light.space, sx, sy, light.view_z);
    light.x = pos.x;
    light.y = pos.y;
    if (!ActiveGPU().res.headless_mode)
    {
        constexpr float kEdgeFadePx = 16.0F;
        const float edge_dist = std::min({pos.x + light.radius, pos.y + light.radius,
                                          query.view.dst_w - (pos.x - light.radius),
                                          query.view.dst_h - (pos.y - light.radius)});
        if (edge_dist < kEdgeFadePx)
        {
            const float t = std::clamp(edge_dist / kEdgeFadePx, 0.0F, 1.0F);
            light.intensity *= t * t * (3.0F - (2.0F * t));
        }
    }
    if (query.animate && light.flicker_amp > kFlickerEpsilon && light.flicker_hz > kFlickerEpsilon)
    {
        const float time_sec = static_cast<float>(query.field.frame) / 30.0F;
        light.intensity *=
            1.0F + light.flicker_amp * std::sin(time_sec * light.flicker_hz * kTwoPi);
    }
    return light.intensity > kFlickerEpsilon;
}

struct LightSelectionTracker
{
    static constexpr float kRampPerFrame = 0.1F;
    std::array<std::uint32_t, kMaxLocal3DLights> prev_ids{};
    std::array<float, kMaxLocal3DLights> prev_weights{};
    std::size_t prev_count = 0U;

    [[nodiscard]] bool WasSelected(std::uint32_t id) const noexcept
    {
        if (id == 0U)
        {
            return false;
        }
        for (std::size_t i = 0U; i < prev_count; ++i)
        {
            if (prev_ids[i] == id)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] float AdvanceWeight(std::uint32_t id, bool headless_mode) const noexcept
    {
        if (headless_mode || id == 0U)
        {
            return 1.0F;
        }
        for (std::size_t i = 0U; i < prev_count; ++i)
        {
            if (prev_ids[i] == id)
            {
                return std::min(1.0F, prev_weights[i] + kRampPerFrame);
            }
        }
        return kRampPerFrame;
    }
};

LightSelectionTracker& LocalLightTracker() noexcept
{
    static LightSelectionTracker s_tracker;
    return s_tracker;
}

float EstimateLightViewZ(const RenderDynamicLight& light) noexcept
{
    if (light.radius <= 0.0F || light.view_z <= 0.0F || !std::isfinite(light.view_z))
    {
        return 0.0F;
    }
    return light.view_z;
}

struct BattleSplit
{
    float role_mode = 0.0F;
    float theta = 0.0F;
    float proj = kNoSplitProjection;
};

struct CentroidAccum
{
    float sum_x = 0.0F;
    float sum_y = 0.0F;
    int count = 0;

    void Add(float x, float y) noexcept
    {
        sum_x += x;
        sum_y += y;
        ++count;
    }

    [[nodiscard]] float MeanX() const noexcept { return sum_x / static_cast<float>(count); }

    [[nodiscard]] float MeanY() const noexcept { return sum_y / static_cast<float>(count); }
};

BattleSplit ComputeBattleSplit(const FieldEnvironment& field, int margin,
                               const PresentUbo& view_ubo) noexcept
{
    BattleSplit split{};
    split.role_mode =
        (field.battle_visual_flags & SceneBattleVisBoss) != 0U ? kBossRoleMode : kRegularRoleMode;
    CentroidAccum party;
    CentroidAccum enemy;
    const auto count = std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const BattleCombatantVisual& c = field.combatants[i];
        const LightViewAnchor pos = ProjectScreenToLightView(
            static_cast<float>(c.screen_x), static_cast<float>(c.screen_y - kCombatantFootRaise),
            margin, view_ubo);
        if ((c.form_or_stat_hint & SceneCombatantEnemyFlag) != 0U)
        {
            enemy.Add(pos.x, pos.y);
        }
        else
        {
            party.Add(pos.x, pos.y);
        }
    }
    if (party.count > 0 && enemy.count > 0)
    {
        const float dx = enemy.MeanX() - party.MeanX();
        const float dy = enemy.MeanY() - party.MeanY();
        if ((dx * dx) + (dy * dy) > kBattleSplitMinDistSq)
        {
            split.theta = std::atan2(dy, dx);
            split.proj = kMidpointScale * ((party.MeanX() + enemy.MeanX()) * std::cos(split.theta) +
                                           (party.MeanY() + enemy.MeanY()) * std::sin(split.theta));
        }
    }
    return split;
}

std::array<float, kVec4Count> BattleFocusPositions(const FieldEnvironment& field, int margin,
                                                   const PresentUbo& view_ubo) noexcept
{
    const bool has_active = (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U;
    const bool has_target = (field.battle_visual_flags & SceneBattleVisTargetActor) != 0U;
    const LightViewAnchor active =
        has_active
            ? ProjectScreenToLightView(static_cast<float>(field.active_actor_x),
                                       static_cast<float>(field.active_actor_y), margin, view_ubo)
            : LightViewAnchor{};
    const LightViewAnchor target =
        has_target
            ? ProjectScreenToLightView(static_cast<float>(field.target_actor_x),
                                       static_cast<float>(field.target_actor_y), margin, view_ubo)
            : LightViewAnchor{};
    return {active.x, active.y, target.x, target.y};
}

void FillBattleImpactFields(LightCompositeModUbo& ubo, int margin,
                            const PresentUbo& view_ubo) noexcept
{
    ActiveBattleImpactPulse best{};
    if (QueryPeakBattleImpactPulse(best) && best.duration_sec > kMinImpactDuration)
    {
        const float prog =
            std::clamp(best.elapsed_sec / best.duration_sec, kMinImpactProgress, 1.0F);
        const LinearRgb lin = Rgb24ToLinear(best.color_rgb);
        const LightViewAnchor pos =
            ProjectScreenToLightView(best.screen_x, best.screen_y, margin, view_ubo);
        ubo.battle_impact_pos = {pos.x, pos.y, best.radius, best.shockwave ? -prog : prog};
        ubo.battle_impact_color = {lin.r, lin.g, lin.b, best.intensity};
    }
}

bool WantsAuraAnchors(const FieldEnvironment& field, float aura_scalar, int aura_mode,
                      bool diorama_details) noexcept
{
    return field.region != SceneMap && field.combatant_count > 0U &&
           (diorama_details || aura_scalar > kAuraVisibleMin ||
            aura_mode >= kExperimentalAuraMinMode);
}

void FillAnchorRecord(const BattleCombatantVisual& c, int margin, const PresentUbo& view_ubo,
                      float aura_scalar, bool emit_aura, CombatantAnchorRecord& out) noexcept
{
    const CombatantAuraSignature sig = ResolveCombatantAuraSignature(c);
    const LightViewAnchor pos = ProjectScreenToLightView(
        static_cast<float>(c.screen_x), static_cast<float>(c.screen_y), margin, view_ubo);
    const bool is_enemy = (c.form_or_stat_hint & SceneCombatantEnemyFlag) != 0U;
    const bool has_status_aura = emit_aura && sig.priority > 0;
    out.pos = {pos.x, pos.y, sig.shader_kind, has_status_aura ? aura_scalar : 0.0F};
    const LinearRgb lin = Rgb24ToLinear(sig.pigment.start_rgb);
    out.col = {lin.r, lin.g, lin.b, has_status_aura ? sig.beam_strength : 0.0F};
    out.foot = {pos.x, pos.y, (c.view_z > 0.0F && std::isfinite(c.view_z)) ? c.view_z : 0.0F,
                is_enemy ? -1.0F : 1.0F};
}

int ScoreCombatantForAnchor(const BattleCombatantVisual& c, const FieldEnvironment& field,
                            int aura_pri) noexcept
{
    int score = aura_pri * 10;
    const bool has_active = (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U;
    const bool has_target = (field.battle_visual_flags & SceneBattleVisTargetActor) != 0U;
    if (has_active && std::abs(c.screen_x - field.active_actor_x) <= 6 &&
        std::abs(c.screen_y - field.active_actor_y) <= 12)
    {
        score += 10000;
    }
    if (has_target && std::abs(c.screen_x - field.target_actor_x) <= 6 &&
        std::abs(c.screen_y - field.target_actor_y) <= 12)
    {
        score += 5000;
    }
    return score;
}

std::size_t SelectSixCombatantAnchors(const FieldEnvironment& field,
                                      std::array<std::size_t, kMaxCombatantAnchors>& out) noexcept
{
    const auto count = std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    if (count == 0U)
    {
        return 0U;
    }

    struct Ranked
    {
        std::size_t idx = 0U;
        int score = 0;
        bool enemy = false;
    };

    std::array<Ranked, SCENE_MAX_BATTLE_COMBATANTS> party{};
    std::array<Ranked, SCENE_MAX_BATTLE_COMBATANTS> enemy{};
    std::size_t p_count = 0U;
    std::size_t e_count = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& c = field.combatants[i];
        if (!ValidSceneScreenPos(c.screen_x, c.screen_y))
        {
            continue;
        }
        const int pri = ResolveCombatantAuraSignature(c).priority;
        const bool is_enemy = (c.form_or_stat_hint & SceneCombatantEnemyFlag) != 0U;
        const Ranked r{i, ScoreCombatantForAnchor(c, field, pri), is_enemy};
        if (is_enemy)
        {
            enemy[e_count++] = r;
        }
        else
        {
            party[p_count++] = r;
        }
    }
    auto by_score = [](const Ranked& a, const Ranked& b)
    { return a.score != b.score ? a.score > b.score : a.idx < b.idx; };
    std::sort(party.begin(), party.begin() + static_cast<std::ptrdiff_t>(p_count), by_score);
    std::sort(enemy.begin(), enemy.begin() + static_cast<std::ptrdiff_t>(e_count), by_score);

    const std::size_t take_p = std::min<std::size_t>(p_count, 3U);
    const std::size_t take_e = std::min<std::size_t>(e_count, 3U);
    std::size_t out_n = 0U;
    for (std::size_t i = 0U; i < take_p; ++i)
    {
        out[out_n++] = party[i].idx;
    }
    for (std::size_t i = 0U; i < take_e; ++i)
    {
        out[out_n++] = enemy[i].idx;
    }
    for (std::size_t i = take_p; i < p_count && out_n < kMaxCombatantAnchors; ++i)
    {
        out[out_n++] = party[i].idx;
    }
    for (std::size_t i = take_e; i < e_count && out_n < kMaxCombatantAnchors; ++i)
    {
        out[out_n++] = enemy[i].idx;
    }
    return out_n;
}

void FillEyeCandyUboFields(LightCompositeModUbo& ubo, const GPUContext& gpu,
                           const FieldEnvironment& field, float fade) noexcept
{
    constexpr float kEyeCandyFrameTimeScale = 0.05F;
    const auto& lc = gpu.present.light_controls;
    const bool muted = gpu.present.flash_reduction;
    ubo.depth_wet_params[3U] = std::clamp(fade, 0.0F, 1.0F);
    ubo.eye_candy_params = {
        EffectIntensityScalar(lc.contact_shadows), EffectIntensityScalar(lc.pbr_micro_relief),
        static_cast<float>(!lc.reduced_motion && (!lc.diorama_details || lc.impact_motion)),
        muted ? 0.0F : EffectIntensityScalar(lc.spell_impact_fx)};
    ubo.eye_candy_time = {
        lc.reduced_motion ? 0.0F : static_cast<float>(field.frame) * kEyeCandyFrameTimeScale,
        field.region == SceneWater ? 1.0F : 0.0F, IsBattleRegion(field.region) ? 1.0F : 0.0F,
        muted ? 1.0F : 0.0F};
}

} // namespace

AtmosphereLightingProfile ResolveAtmosphereLightingProfile(float sun_phase, int clock_mode,
                                                           int weather_mode,
                                                           SceneEnvironment region,
                                                           bool has_sun_azimuth) noexcept
{
    const bool outdoor = IsOutside(region) || region == SceneWater;
    const bool indoor = !IsOutside(region) && !IsBattleRegion(region);
    AtmosphereLightingProfile prof{
        .key_elevation = IsBattleRegion(region) ? 0.86F : (indoor ? 0.92F : 0.78F),
        .key_angular_radius = indoor ? 0.11F : 0.075F,
        .shadow_strength_mult = 1.0F,
        .shadow_softness_mult = 1.0F,
        .wetness = WeatherWetnessForRegion(weather_mode, region),
    };
    if (!outdoor || (clock_mode <= 0 && weather_mode <= 0 && !has_sun_azimuth))
    {
        return prof;
    }
    if (sun_phase >= 0.0F)
    {
        const float alt = std::sin(sun_phase * kTwoPi);
        if (alt >= 0.0F)
        {
            prof.key_elevation = 0.36F + (0.56F * alt);
            prof.key_angular_radius = 0.075F + (0.025F * (1.0F - alt));
        }
        else
        {
            prof.key_elevation = 0.44F + (0.32F * (-alt));
            prof.key_angular_radius = 0.105F;
        }
    }
    if (clock_mode == 9)
    {
        prof.key_angular_radius = std::max(prof.key_angular_radius, 0.24F);
        prof.shadow_strength_mult *= 0.68F;
        prof.shadow_softness_mult *= 1.35F;
    }
    else if (clock_mode == 10)
    {
        prof.key_angular_radius = std::max(prof.key_angular_radius, 0.12F);
    }
    if (weather_mode == 5)
    {
        prof.key_angular_radius = std::max(prof.key_angular_radius, 0.26F);
        prof.shadow_strength_mult *= 0.65F;
        prof.shadow_softness_mult *= 1.40F;
    }
    else if (weather_mode == 2 || weather_mode == 3 || weather_mode == 7)
    {
        prof.key_angular_radius = std::max(prof.key_angular_radius, 0.16F);
        prof.shadow_strength_mult *= 0.82F;
        prof.shadow_softness_mult *= 1.18F;
    }
    return prof;
}

AtmosphereFogParams ResolveAtmosphereFog(float sun_phase, int clock_mode, int weather_mode,
                                         SceneEnvironment region, int depth_fog_level,
                                         const RenderAtmosphereOverride& atmo) noexcept
{
    constexpr std::uint32_t kDefaultFogRgb = 0xA8B8CCU;
    constexpr float kBuiltinDepthFogDensity = 0.14F;
    const bool outdoor = IsOutside(region) || region == SceneWater;
    std::uint32_t fog_rgb = kDefaultFogRgb;
    if (atmo.fog_color.has_value())
    {
        fog_rgb = *atmo.fog_color;
    }
    else if (outdoor && (sun_phase >= 0.0F || clock_mode > 0 || weather_mode > 0))
    {
        fog_rgb = FogColorForSolarPhase(sun_phase, clock_mode);
        switch (weather_mode)
        {
        case 2:
            fog_rgb = LerpRgb24(fog_rgb, 0x788BA0U, 0.42F);
            break;
        case 3:
            fog_rgb = LerpRgb24(fog_rgb, 0xC8D4E2U, 0.45F);
            break;
        case 5:
            fog_rgb = LerpRgb24(fog_rgb, 0x344256U, 0.58F);
            break;
        case 6:
            fog_rgb = LerpRgb24(fog_rgb, 0x52342AU, 0.45F);
            break;
        case 7:
            fog_rgb = LerpRgb24(fog_rgb, 0xB89462U, 0.62F);
            break;
        case 8:
            fog_rgb = LerpRgb24(fog_rgb, 0x527C96U, 0.40F);
            break;
        default:
            break;
        }
    }
    float fog_density = 0.0F;
    if (atmo.fog_density.has_value())
    {
        fog_density = *atmo.fog_density;
    }
    else if (depth_fog_level != 0)
    {
        float mult = 1.0F;
        if (outdoor)
        {
            if (weather_mode == 7)
            {
                mult = 1.40F;
            }
            else if (weather_mode == 5)
            {
                mult = 1.35F;
            }
            else if (weather_mode == 2 || weather_mode == 3 || clock_mode == 9)
            {
                mult = 1.18F;
            }
        }
        fog_density = kBuiltinDepthFogDensity * EffectIntensityScalar(depth_fog_level) * mult;
    }
    return {.color_rgb = fog_rgb, .density = fog_density};
}

LinearRgb Rgb24ToLinear(std::uint32_t rgb) noexcept
{
    return {Rgb24ChannelToLinear(rgb, kRgbRedShift), Rgb24ChannelToLinear(rgb, kRgbGreenShift),
            Rgb24ChannelToLinear(rgb, 0U)};
}

SDL_GPUTextureFormat BloomMipFormat() noexcept
{
    const auto& caps = ActiveGPU().present.feature_caps;
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    const bool constrained = caps.is_handheld_apu || caps.is_low_power_igpu ||
                             caps.tier == GpuFeatureTier::Standard ||
                             caps.tier == GpuFeatureTier::Basic;
    if (constrained && caps.supports_r11g11b10_float &&
        post_fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
    {
        return SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
    }
    return post_fmt;
}

SDL_GPUTexture* EnsureFallbackTex(FrameCommands cmd, GPUTextureHandle& slot,
                                  const std::array<std::uint8_t, 4>& pixel)
{
    if (slot)
    {
        return slot.Get();
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    if (dev == nullptr)
    {
        return nullptr;
    }
    const SDL_GPUTransferBufferCreateInfo tinfo{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 4U, 0U};
    GPUTransferBufferHandle xfer(dev, SDL_CreateGPUTransferBuffer(dev, &tinfo));
    if (!xfer)
    {
        return nullptr;
    }
    void* mapped = SDL_MapGPUTransferBuffer(dev, xfer.Get(), false);
    if (!mapped)
    {
        return nullptr;
    }
    std::memcpy(mapped, pixel.data(), pixel.size());
    SDL_UnmapGPUTransferBuffer(dev, xfer.Get());
    GPUTextureHandle texture{
        dev, CreateFrameTexture2D(dev, 1U, 1U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_SAMPLECOUNT_1, SDL_GPU_TEXTUREUSAGE_SAMPLER)};
    if (!texture)
    {
        return nullptr;
    }
    const ScopedCopyPass copy{cmd};
    if (!copy)
    {
        return nullptr;
    }
    const SDL_GPUTextureTransferInfo src{xfer.Get(), 0U, 1U, 1U};
    const SDL_GPUTextureRegion dst{texture.Get(), 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U};
    SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
    slot = std::move(texture);
    return slot.Get();
}

SDL_GPUTexture* EnsureNormalFallbackTex(FrameCommands cmd)
{
    constexpr std::array<std::uint8_t, 4> kNeutral{128U, 128U, 217U, 0U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.normal_fallback_tex, kNeutral);
}

SDL_GPUTexture* EnsureWhiteFallbackTex(FrameCommands cmd)
{
    constexpr std::array<std::uint8_t, 4> kWhite{255U, 255U, 255U, 255U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.white_fallback_tex, kWhite);
}

SDL_GPUTexture* EnsureLivePostTarget(PostSlot canonical_slot, SDL_GPUTexture* current_src_tex,
                                     unsigned w, unsigned h, SDL_GPUTextureFormat fmt)
{
    const auto& gpu = ActiveGPU();
    if (gpu.res.headless_mode || fmt != ScenePostFmt())
    {
        return EnsurePostTarget(PostPass(canonical_slot), w, h, fmt);
    }
    PostPassResource& slot_a = PostPass(PostSlot::PingPongA);
    PostPassResource& slot_b = PostPass(PostSlot::PingPongB);
    PostPassResource& chosen = (slot_a.target.Get() == current_src_tex) ? slot_b : slot_a;
    return EnsurePostTarget(chosen, w, h, fmt);
}

bool ValidSceneScreenPos(int x, int y) noexcept
{
    return (x != 0 || y != 0) && x > kSceneMinScreenX && x < kSceneMaxScreenX && y > 0 &&
           y < kSceneMaxScreenY;
}

LightViewAnchor ProjectScreenToLightView(float sx, float sy, int wide_margin,
                                         const PresentUbo& view_ubo) noexcept
{
    constexpr float kPageHeight = static_cast<float>(kWideBaseHeight / 2);
    const float overscan_y =
        view_ubo.tex_h - (std::floor(view_ubo.tex_h / kPageHeight) * kPageHeight);
    return {
        .x = sx + static_cast<float>(wide_margin) - view_ubo.tex_w,
        .y = sy - overscan_y,
    };
}

int EffectiveExperimentalShadowMode(const GPUContext& gpu, SceneEnvironment region) noexcept
{
    return region == SceneMap ? 0 : gpu.present.light_controls.experimental_shadow_mode;
}

int ApplyBoolOverride(int base_level, std::optional<bool> override_val) noexcept
{
    if (!override_val.has_value())
    {
        return base_level;
    }
    if (!*override_val)
    {
        return 0;
    }
    return base_level != 0 ? base_level : kDefaultEnabledIntensity;
}

float ProjectionFocalPixels(const GPUContext& gpu, const PresentUbo& view) noexcept
{
    constexpr float kFieldFocal = 1000.0F;
    const auto page = DisplayPageIndex(static_cast<int>(view.tex_h));
    const float focal = gpu.present.pages[page].projection_focal;
    return focal > 0.0F ? focal : kFieldFocal;
}

std::array<float, kVec4Count> BuildViewProjectionVec(const GPUContext& gpu, const PresentUbo& view,
                                                     bool has_depth) noexcept
{
    const auto page_idx = DisplayPageIndex(static_cast<int>(view.tex_h));
    const auto& page = gpu.present.pages[page_idx];
    const float focal = ProjectionFocalPixels(gpu, view);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const float raw_cx = page.projection_valid ? page.projection_cx : 160.0F;
    const float raw_cy = page.projection_valid ? page.projection_cy : 120.0F;
    const LightViewAnchor principal = ProjectScreenToLightView(raw_cx, raw_cy, margin, view);
    const bool valid_depth = has_depth && page.projection_valid;
    return {principal.x, principal.y, focal, valid_depth ? 1.0F : 0.0F};
}

void ResetLocalLightTracker() noexcept
{
    LocalLightTracker().prev_count = 0U;
}

bool PrepareLightEmitters(LightView& view, const FieldEnvironment& field, bool include_particles,
                          bool has_depth)
{
    auto& mod = view.lights;
    const auto& gpu = ActiveGPU();
    const auto& present = gpu.present;
    mod.header[2] = present.flash_reduction
                        ? 0.0F
                        : EffectIntensityScalar(present.light_controls.spell_impact_fx);
    mod.view = BuildViewProjectionVec(gpu, view.ubo, has_depth);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool animate = !present.light_controls.reduced_motion && !present.flash_reduction;
    const LightViewQuery query{field,   view.ubo,         margin, include_particles && animate,
                               animate, &ProjectViewLight};
    std::array<RenderDynamicLight, kMaxDynamicLights> lights{};
    const auto count = FillViewLights(lights.data(), lights.size(), &query);
    if (HasRenderMaterialOverrides())
    {
        const auto mat = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
        mod.header[1] = mat.active ? mat.emissive_gain : 1.0F;
    }

    const bool select_3d = present.light_controls.diorama_details && count > 0U;
    auto& tracker = LocalLightTracker();
    std::array<std::size_t, kMaxDynamicLights> order{};
    view.local_3d_count = 0U;
    if (select_3d)
    {
        std::size_t eligible_3d = 0U;
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (has_depth && EstimateLightViewZ(lights[i]) > 0.0F)
            {
                order[eligible_3d++] = i;
            }
        }
        std::size_t write = eligible_3d;
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (!(has_depth && EstimateLightViewZ(lights[i]) > 0.0F))
            {
                order[write++] = i;
            }
        }
        const std::size_t top_n = std::min<std::size_t>(eligible_3d, kMaxLocal3DLights);
        if (top_n > 0U)
        {
            auto score_of = [&](std::size_t idx)
            {
                const auto& l = lights[idx];
                const float stick = tracker.WasSelected(l.id) ? 1.18F : 1.0F;
                return l.intensity * std::max(12.0F, l.radius) * stick;
            };
            std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(top_n),
                              order.begin() + static_cast<std::ptrdiff_t>(eligible_3d),
                              [&](std::size_t a, std::size_t b)
                              { return score_of(a) > score_of(b); });
            // Keep the top prefix in stable ID order to prevent flickering between slots.
            std::sort(
                order.begin(), order.begin() + static_cast<std::ptrdiff_t>(top_n),
                [&](std::size_t a, std::size_t b)
                { return lights[a].id != lights[b].id ? lights[a].id < lights[b].id : a < b; });
            std::array<std::uint32_t, kMaxLocal3DLights> next_ids{};
            std::array<float, kMaxLocal3DLights> next_weights{};
            const bool headless = gpu.res.headless_mode;
            for (std::size_t i = 0U; i < top_n; ++i)
            {
                const auto& l = lights[order[i]];
                next_ids[i] = l.id;
                next_weights[i] = tracker.AdvanceWeight(l.id, headless);
                const float fade_w = next_weights[i];
                const LinearRgb lin = Rgb24ToLinear(l.color_rgb);
                const float view_z = EstimateLightViewZ(l);
                view.local_3d[i] = {
                    .x = l.x,
                    .y = l.y,
                    .view_z = view_z,
                    .range_px = l.radius,
                    .r = lin.r,
                    .g = lin.g,
                    .b = lin.b,
                    .intensity = l.intensity * fade_w,
                    .emitter_radius_px = std::clamp(l.radius * 0.14F, 2.5F, 12.0F),
                    .spell_derived = l.spell_derived,
                };
            }
            tracker.prev_ids = next_ids;
            tracker.prev_weights = next_weights;
        }
        tracker.prev_count = top_n;
        view.local_3d_count = top_n;
    }
    else
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            order[i] = i;
        }
        tracker.prev_count = 0U;
    }

    view.dominant = 0U;
    float best_intensity = -1.0F;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& light = lights[order[i]];
        const LinearRgb lin = Rgb24ToLinear(light.color_rgb);
        const float view_z =
            (select_3d && i < view.local_3d_count) ? view.local_3d[i].view_z : 0.0F;
        mod.pos_radius[i] = {light.x, light.y, light.radius, light.intensity};
        mod.color_pad[i] = {lin.r, lin.g, lin.b, view_z};
        if (light.intensity > best_intensity)
        {
            best_intensity = light.intensity;
            view.dominant = i;
        }
    }
    mod.header[0] = static_cast<float>(count);
    mod.header[3] = static_cast<float>(view.local_3d_count);
    return count != 0U;
}

LightAoModUbo BuildLightAoModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                 bool has_depth, float sun_phase,
                                 const RenderAtmosphereOverride& atmo, const LightView& view)
{
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
        },
        gpu.present.feature_caps);
    const float ao_mul = AmbientOcclusionStrengthScalar(eff.ambient_occlusion);
    const float ao_rad = AmbientOcclusionRadiusScalar(eff.ambient_occlusion);
    const auto& dom = view.lights.pos_radius[view.dominant];
    const float exp_shadow_mode =
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region));
    const auto& controls = gpu.present.light_controls;
    const auto dust =
        ApplyBoolOverride(gpu.present.field_effects.ambient_particles, atmo.ambient_particles);
    const bool animate = controls.diorama_details && !controls.reduced_motion &&
                         !IsBattleRegion(field.region) && !gpu.present.flash_reduction;
    const bool trace_3d_active = controls.diorama_details && eff.soft_shadows != 0 && has_depth;
    const float step_budget =
        trace_3d_active ? ResolveTraceStepBudget(gpu.present.feature_caps) : 0.0F;
    const int eff_clock = gpu.present.field_effects.day_night_cycle;
    const int eff_weather = atmo.weather.value_or(gpu.present.field_effects.weather);
    const AtmosphereLightingProfile atmo_prof = ResolveAtmosphereLightingProfile(
        sun_phase, eff_clock, eff_weather, field.region, atmo.sun_azimuth.has_value());
    LightAoModUbo mod_ubo{
        .mod_params = {atmo.ao_strength.value_or(1.0F) * ao_mul,
                       gpu.present.flash_reduction ? 0.0F : atmo.shaft_strength.value_or(1.0F),
                       atmo.sun_azimuth.value_or(0.0F), atmo.sun_azimuth.has_value() ? 1.0F : 0.0F},
        .shadow_params = {atmo.shadow_strength.value_or(1.0F) * atmo_prof.shadow_strength_mult,
                          atmo.shadow_softness.value_or(1.0F) * atmo_prof.shadow_softness_mult,
                          ao_rad, static_cast<float>(controls.diorama_details)},
        .shadow_map_params = {ProjectionFocalPixels(gpu, view.ubo), has_depth ? 1.0F : 0.0F, dom[0],
                              dom[1]},
        .dom_light_params = {dom[2], dom[3], IsBattleRegion(field.region) ? 1.0F : 0.0F,
                             exp_shadow_mode},
        .volume = {field.cam_x, field.cam_y, animate ? EffectIntensityScalar(dust) : 0.0F,
                   field.region == SceneMap ? 1.0F : 0.0F},
        .view = BuildViewProjectionVec(gpu, view.ubo, has_depth),
        .key = BuildDirectionalKeyVec(sun_phase, field.cam_yaw, atmo, atmo_prof),
        .trace = {static_cast<float>(view.local_3d_count), step_budget, 1.0F,
                  std::clamp(32.0F * view.reach, 24.0F, 72.0F)},
    };
    for (std::size_t i = 0U; i < view.local_3d_count; ++i)
    {
        const auto& l = view.local_3d[i];
        mod_ubo.pos_zr[i] = {l.x, l.y, l.view_z, l.range_px};
        mod_ubo.local_params[i] = {l.intensity, l.emitter_radius_px, l.spell_derived ? 1.0F : 0.0F,
                                   0.0F};
    }
    return mod_ubo;
}

LightCompositeModUbo BuildLightCompositeModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                               float sun_phase, float fade, bool has_mat_buf,
                                               bool has_depth, bool has_light_vis,
                                               const RenderAtmosphereOverride& atmo,
                                               const LightView& view)
{
    const float sun_az = atmo.sun_azimuth.value_or(sun_phase >= 0.0F ? sun_phase * kTwoPi : 0.95F);
    const auto m_ground = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
    const auto m_actor = ResolveRenderMaterialForClass(MaterialSurfaceClass::Actor);
    const auto m_raised = ResolveRenderMaterialForClass(MaterialSurfaceClass::Raised);
    constexpr float kBloomHeadroom = 1.5F;
    const bool linear_post = ScenePostFmt() != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    const bool float_bloom =
        !gpu.present.HdrActive() && gpu.present.post_effects.bloom != 0 && linear_post;
    const float hdr_headroom =
        float_bloom ? kBloomHeadroom : HdrHeadroom(gpu.present.hdr, gpu.present.active_hdr_mode);
    const float emissive_gain = m_ground.active ? m_ground.emissive_gain : 1.0F;
    constexpr float kSurfaceSheenDefault = 0.36F;
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
            .surface_sheen = gpu.present.field_effects.surface_sheen,
        },
        gpu.present.feature_caps);
    const float rim_mul = EffectIntensityScalar(eff.rim_lighting);
    const float ao_mul = AmbientOcclusionStrengthScalar(eff.ambient_occlusion);
    const int eff_clock = gpu.present.field_effects.day_night_cycle;
    const int eff_weather = atmo.weather.value_or(gpu.present.field_effects.weather);
    const AtmosphereLightingProfile atmo_prof = ResolveAtmosphereLightingProfile(
        sun_phase, eff_clock, eff_weather, field.region, atmo.sun_azimuth.has_value());
    const float weather_wet = atmo_prof.wetness;
    const float sheen_wet = kSurfaceSheenDefault * EffectIntensityScalar(eff.surface_sheen);
    const float wetness = eff.surface_sheen != 0 ? std::max(weather_wet, sheen_wet) : weather_wet;

    LightCompositeModUbo ubo{
        .mat_ground = PackMatProfile(m_ground),
        .mat_actor = PackMatProfile(m_actor),
        .mat_raised = PackMatProfile(m_raised),
        .gain_rim_ao = {atmo.rim_strength.value_or(1.0F) * rim_mul,
                        atmo.ao_strength.value_or(1.0F) * ao_mul, emissive_gain,
                        HasRenderMaterialOverrides() ? 1.0F : 0.0F},
        .sun_dir_pad = {std::cos(sun_az), std::sin(sun_az), has_mat_buf ? 1.0F : 0.0F,
                        static_cast<float>(linear_post)},
        .hdr_shadow_params = {hdr_headroom,
                              atmo.shadow_strength.value_or(1.0F) * atmo_prof.shadow_strength_mult,
                              atmo.shadow_softness.value_or(1.0F) * atmo_prof.shadow_softness_mult,
                              emissive_gain},
        .depth_wet_params = {wetness, has_depth ? 1.0F : 0.0F, ProjectionFocalPixels(gpu, view.ubo),
                             0.0F},
    };
    FillEyeCandyUboFields(ubo, gpu, field, fade);

    const auto& lc = gpu.present.light_controls;
    const bool muted = gpu.present.flash_reduction;
    const float aura_scalar = EffectIntensityScalar(gpu.present.field_effects.status_aura_fx);
    ubo.modern_params = {EffectIntensityScalar(lc.pbr_shading),
                         static_cast<float>(lc.diorama_details),
                         EffectIntensityScalar(lc.battle_modern_fx), aura_scalar};
    ubo.exp_mode_params = {
        static_cast<float>(lc.experimental_pbr_mode),
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region)),
        static_cast<float>(lc.experimental_spell_aura_mode),
        ResolveElementalSignature(field.active_element_mask).shader_element_hint};
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool battle = IsBattleRegion(field.region);
    const BattleSplit split = battle ? ComputeBattleSplit(field, margin, view.ubo) : BattleSplit{};
    std::size_t active_anchors = 0U;
    if (WantsAuraAnchors(field, aura_scalar, lc.experimental_spell_aura_mode, lc.diorama_details))
    {
        const bool emit_aura = aura_scalar > kAuraVisibleMin ||
                               lc.experimental_spell_aura_mode >= kExperimentalAuraMinMode;
        const float eff_aura =
            aura_scalar > kAuraVisibleMin ? aura_scalar : kExperimentalAuraStrength;
        std::array<std::size_t, kMaxCombatantAnchors> chosen{};
        active_anchors = SelectSixCombatantAnchors(field, chosen);
        for (std::size_t i = 0U; i < active_anchors; ++i)
        {
            FillAnchorRecord(field.combatants[chosen[i]], margin, view.ubo, eff_aura, emit_aura,
                             ubo.anchors[i]);
        }
    }
    ubo.style_control_params = {static_cast<float>(active_anchors), split.role_mode, split.theta,
                                split.proj};
    if (battle)
    {
        ubo.battle_focus_pos = BattleFocusPositions(field, margin, view.ubo);
    }
    else if (ValidSceneScreenPos(field.foot_x, field.foot_y))
    {
        constexpr int kFieldFocusLift = 12;
        const LightViewAnchor leader = ProjectScreenToLightView(
            static_cast<float>(field.foot_x), static_cast<float>(field.foot_y - kFieldFocusLift),
            margin, view.ubo);
        ubo.battle_focus_pos = {leader.x, leader.y, kOffscreenCoord, kOffscreenCoord};
    }
    if (!muted && !lc.reduced_motion)
    {
        FillBattleImpactFields(ubo, margin, view.ubo);
    }
    const auto& dom = view.lights.pos_radius[view.dominant];
    const auto& color = view.lights.color_pad[view.dominant];
    const bool spell_dim =
        !muted && battle && (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    ubo.direct_light_pos = {dom[0], dom[1], dom[2], spell_dim ? 1.0F : 0.0F};
    ubo.direct_light_color = {color[0], color[1], color[2], dom[3]};
    ubo.view = BuildViewProjectionVec(gpu, view.ubo, has_depth);
    ubo.key = BuildDirectionalKeyVec(sun_phase, field.cam_yaw, atmo, atmo_prof);
    ubo.local_ctrl = {static_cast<float>(view.local_3d_count), has_light_vis ? 1.0F : 0.0F,
                      field.region == SceneMap ? 1.0F : 0.0F, 0.0F};
    for (std::size_t i = 0U; i < view.local_3d_count; ++i)
    {
        const auto& l = view.local_3d[i];
        ubo.pos_zr[i] = {l.x, l.y, l.view_z, l.range_px};
        ubo.linear_rgbi[i] = {l.r, l.g, l.b, l.intensity};
    }
    return ubo;
}

bool ShouldCyclePostTarget() noexcept
{
    const auto& caps = ActiveGPU().present.feature_caps;
    return !(caps.is_handheld_apu || caps.is_low_power_igpu || caps.tier == GpuFeatureTier::Basic);
}

namespace
{
struct LightingGatherCacheEntry
{
    bool valid = false;
    std::uint64_t scene_gen = 0U;
    std::uint64_t upload_clock = 0U;
    std::uint32_t field_frame = 0U;
    bool midpoint = false;
    bool has_depth = false;
    bool want_vis = false;
    SDL_GPUTexture* src = nullptr;
    SDL_GPUTexture* mask = nullptr;
    SDL_GPUTexture* depth = nullptr;
    SDL_Rect rect{};
    int spacing = 0;
    int levels = 0;
    float reach = 0.0F;
    float refine_flag = 0.0F;
    float sun_phase = 0.0F;
    float fade = 0.0F;
    PresentUbo ubo{};
    LightSceneModUbo lights{};
    LightAoModUbo ao_ubo{};
    LightingGatherCacheResult result{};
};

LightingGatherCacheEntry& ActiveLightingGatherCache() noexcept
{
    static LightingGatherCacheEntry s_cache;
    return s_cache;
}

bool MatchesTargetAlive(const LightingGatherCacheResult& res, bool want_vis) noexcept
{
    if (res.light == nullptr || res.gather == nullptr)
    {
        return false;
    }
    const bool light_ok = res.light == PostPass(PostSlot::LightEven).target.Get() ||
                          res.light == PostPass(PostSlot::LightOdd).target.Get();
    const bool ao_ok = res.gather == PostPass(PostSlot::LightAo).target.Get();
    const bool vis_ok =
        !want_vis ? (res.vis == nullptr)
                  : (res.vis != nullptr && res.vis == PostPass(PostSlot::LightVis).target.Get());
    return light_ok && ao_ok && vis_ok;
}
} // namespace

bool LookupLightingGatherCache(const GPUContext& gpu, const LightView& view,
                               const LightAoModUbo& ao_ubo, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* depth_tex, bool midpoint,
                               bool has_depth, bool want_vis, std::uint32_t field_frame,
                               float sun_phase, float fade, LightingGatherCacheResult& out) noexcept
{
    if (gpu.res.headless_mode)
    {
        return false;
    }
    const auto& c = ActiveLightingGatherCache();
    if (!c.valid || c.scene_gen != gpu.targets.scene_content_gen ||
        c.upload_clock != gpu.targets.upload_cache_clock || c.field_frame != field_frame ||
        c.midpoint != midpoint || c.has_depth != has_depth || c.want_vis != want_vis ||
        c.src != src || c.mask != mask || c.depth != depth_tex || c.rect.x != view.rect.x ||
        c.rect.y != view.rect.y || c.rect.w != view.rect.w || c.rect.h != view.rect.h ||
        c.spacing != view.spacing || c.levels != view.levels || c.reach != view.reach ||
        c.refine_flag != view.refine_flag || c.sun_phase != sun_phase || c.fade != fade ||
        std::memcmp(&c.ubo, &view.ubo, sizeof(PresentUbo)) != 0 ||
        std::memcmp(&c.lights, &view.lights, sizeof(LightSceneModUbo)) != 0 ||
        std::memcmp(&c.ao_ubo, &ao_ubo, sizeof(LightAoModUbo)) != 0 ||
        !MatchesTargetAlive(c.result, want_vis))
    {
        return false;
    }
    out = c.result;
    return true;
}

void StoreLightingGatherCache(const GPUContext& gpu, const LightView& view,
                              const LightAoModUbo& ao_ubo, SDL_GPUTexture* src,
                              SDL_GPUTexture* mask, SDL_GPUTexture* depth_tex, bool midpoint,
                              bool has_depth, bool want_vis, std::uint32_t field_frame,
                              float sun_phase, float fade,
                              const LightingGatherCacheResult& res) noexcept
{
    if (gpu.res.headless_mode)
    {
        return;
    }
    ActiveLightingGatherCache() = {
        .valid = res.light != nullptr && res.gather != nullptr,
        .scene_gen = gpu.targets.scene_content_gen,
        .upload_clock = gpu.targets.upload_cache_clock,
        .field_frame = field_frame,
        .midpoint = midpoint,
        .has_depth = has_depth,
        .want_vis = want_vis,
        .src = src,
        .mask = mask,
        .depth = depth_tex,
        .rect = view.rect,
        .spacing = view.spacing,
        .levels = view.levels,
        .reach = view.reach,
        .refine_flag = view.refine_flag,
        .sun_phase = sun_phase,
        .fade = fade,
        .ubo = view.ubo,
        .lights = view.lights,
        .ao_ubo = ao_ubo,
        .result = res,
    };
}

} // namespace platform::gfx::detail
