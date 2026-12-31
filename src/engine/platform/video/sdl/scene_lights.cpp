#include "engine/platform/video/sdl/scene_lights.h"

#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

namespace platform::gfx::detail
{
namespace
{

constexpr std::size_t kRuleHeaderCount = 0U;
constexpr std::size_t kRuleHeaderSpellMod = 1U;
constexpr std::size_t kRuleHeaderElementHint = 3U;
constexpr std::size_t kSpellGainLane = 3U;
constexpr int kAuthoredRule = 1;
constexpr int kNativePalette = 2;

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

constexpr int kDrizzle = 9;
constexpr int kBlizzard = 10;

constexpr float WeatherWetnessForRegion(int weather, SceneEnvironment region) noexcept
{
    if (!psx::ReceivesSunlight(region))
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
    if (weather == kDrizzle || weather == kShowersMode)
    {
        return weather == kDrizzle ? 0.26F : 0.44F;
    }
    return weather == kSnowMode || weather == kBlizzard ? 0.22F : 0.0F;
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

AtmosphereLightingProfile SceneLightingProfile(const GPUContext& gpu, const FieldEnvironment& field,
                                               const RenderAtmosphereOverride& atmo,
                                               float sun_phase) noexcept
{
    const auto& base = gpu.present.field_effects;
    const int weather =
        atmo.builtin_only && base.weather != 0 ? base.weather : atmo.weather.value_or(base.weather);
    auto profile = ResolveAtmosphereLightingProfile(sun_phase, base.day_night_cycle, weather,
                                                    field.region, atmo.sun_azimuth.has_value(),
                                                    WeatherStrength(field, weather));
    // A cast blocks the sun but leaves most of the sky hemisphere visible.
    // The fixed outdoor key represents daylight when the clock is off.
    const auto& controls = gpu.present.light_controls;
    if (psx::ReceivesSunlight(field.region) &&
        (controls.modern_shadows || controls.diorama_details))
    {
        const float daylight =
            sun_phase < 0.0F ? 1.0F : std::clamp(0.5F + std::sin(sun_phase * kTwoPi), 0.0F, 1.0F);
        profile.shadow_strength_mult *= 1.0F - 0.32F * daylight;
        profile.shadow_softness_mult *= 1.0F + 0.30F * daylight;
    }
    if (field.light_atlas == SceneAtlasSanctuary && !IsBattleRegion(field.region) &&
        controls.modern_shadows)
    {
        constexpr float kLabContrast = 1.55F;
        constexpr float kLabPenumbra = 0.55F;
        profile.shadow_strength_mult *= kLabContrast;
        profile.shadow_softness_mult *= kLabPenumbra;
    }
    return profile;
}

std::array<float, kVec4Count> BuildDirectionalKeyVec(float sun_phase, const FieldEnvironment& field,
                                                     bool details,
                                                     const RenderAtmosphereOverride& atmo,
                                                     const AtmosphereLightingProfile& prof) noexcept
{
    // A zero direction selects local cast shadows and contact only in enclosed
    // rooms. An authored key remains an explicit lighting direction.
    if (details && !psx::ReceivesSunlight(field.region) && !atmo.sun_azimuth.has_value())
    {
        return {0.0F, 0.0F, 0.0F, prof.key_angular_radius};
    }
    const float cam_yaw = field.cam_yaw;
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

float ResolveProjectedLightViewZ(const FieldEnvironment& field, const RenderDynamicLight& light,
                                 float sx, float sy) noexcept
{
    if (light.view_z > 0.0F && std::isfinite(light.view_z))
    {
        return light.view_z;
    }
    const bool battle = IsBattleRegion(field.region);
    const bool active = battle && (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U;
    if (light.space == LightSpace::Actor)
    {
        return active ? field.active_actor_view_z : field.foot_view_z;
    }
    // Screen motes and 2D map lights have no known Z. Borrowing the player's
    // depth makes their shadows swim with the party, even on the opposite wall.
    if (!light.spell_derived)
    {
        return 0.0F;
    }
    // Impulses carry the projected impact point. Accept a nearby recipient
    // only, keeping remote or unanchored effects in the diffuse pass.
    constexpr float kBodyReach = 40.0F;
    float best_z = 0.0F;
    float best_d2 = kBodyReach * kBodyReach;
    const auto consider = [&](int x, int y, float z)
    {
        if (z > 0.0F && std::isfinite(z) && ValidSceneScreenPos(x, y))
        {
            const float dx = static_cast<float>(x) - sx;
            const float dy = static_cast<float>(y) - sy;
            const float d2 = dx * dx + dy * dy;
            if (d2 < best_d2)
            {
                best_d2 = d2;
                best_z = z;
            }
        }
    };
    if (battle)
    {
        if ((field.battle_visual_flags & SceneBattleVisTargetActor) != 0U)
        {
            consider(field.target_actor_x, field.target_actor_y, field.target_actor_view_z);
        }
        if (active)
        {
            consider(field.active_actor_x, field.active_actor_y, field.active_actor_view_z);
        }
        const auto count =
            std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const auto& c = field.combatants[i];
            consider(c.screen_x, c.screen_y, c.view_z);
        }
    }
    else
    {
        consider(field.foot_x, field.foot_y, field.foot_view_z);
    }
    return best_z;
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
    light.view_z = ResolveProjectedLightViewZ(query.field, light, sx, sy);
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
    std::uint32_t prev_frame = 0U;
    std::uint16_t area = 0U;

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

    [[nodiscard]] float AdvanceWeight(std::uint32_t id, bool headless_mode,
                                      std::uint32_t frame) const noexcept
    {
        if (headless_mode || id == 0U)
        {
            return 1.0F;
        }
        for (std::size_t i = 0U; i < prev_count; ++i)
        {
            if (prev_ids[i] == id)
            {
                // Midpoint presents and paused redraws must not advance a light.
                const float advance = static_cast<float>(frame - prev_frame);
                return std::min(1.0F, prev_weights[i] + kRampPerFrame * advance);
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

// At most three local shadow rays fit the AO/composite contract. Score each
// candidate once, with hysteresis for stable selection and ID order for the MRT.
struct LocalSelection
{
    std::array<std::size_t, kMaxLocal3DLights> indices{};
    std::array<float, kMaxLocal3DLights> scores{};
    std::size_t count = 0U;

    void Consider(const RenderDynamicLight& light, std::size_t index,
                  const LightSelectionTracker& tracker) noexcept
    {
        if (light.spell_derived || !(light.view_z > 0.0F) || !std::isfinite(light.view_z) ||
            light.radius <= 0.0F)
        {
            return;
        }
        const float stick = tracker.WasSelected(light.id) ? 1.18F : 1.0F;
        const float score = light.intensity * std::max(12.0F, light.radius) * stick;
        if (count == indices.size() && score <= scores.back())
        {
            return;
        }
        auto slot = std::min(count, indices.size() - 1U);
        while (slot > 0U && score > scores[slot - 1U])
        {
            scores[slot] = scores[slot - 1U];
            indices[slot] = indices[slot - 1U];
            --slot;
        }
        scores[slot] = score;
        indices[slot] = index;
        count = std::min(count + 1U, indices.size());
    }
};

// A row of identical glass faces should not occupy every shadow channel.
// Keep the strongest nearby mount in each bank. The flat dial only emits.
void SelectLabShadows(LocalSelection& selection, const LightSelectionTracker& tracker,
                      std::span<const RenderDynamicLight> lights, std::size_t first,
                      std::span<const std::array<float, kVec4Count>> supports,
                      LightViewAnchor centre)
{
    struct Mount
    {
        std::size_t index;
        float score;
    };

    std::array<Mount, FixtureList::kCapacity> mounts{};
    std::size_t count = 0;
    for (auto i = first; i < lights.size(); ++i)
    {
        const auto& lamp = lights[i];
        if (supports[i - first][2] <= 0.0F || lamp.radius <= 0.0F)
        {
            continue;
        }
        const float dx = lamp.x - centre.x;
        const float dy = lamp.y - centre.y;
        const float score =
            lamp.intensity / (1.0F + (dx * dx + dy * dy) / (lamp.radius * lamp.radius));
        auto banks = std::span{mounts}.first(count);
        auto bank = std::ranges::find_if(banks, [&](const Mount& m)
                                         { return lights[m.index].color_rgb == lamp.color_rgb; });
        if (bank == banks.end())
        {
            mounts[count++] = {i, score};
        }
        else if (score > bank->score)
        {
            *bank = {i, score};
        }
    }
    for (const auto& mount : std::span{mounts}.first(count))
    {
        auto lamp = lights[mount.index];
        lamp.intensity = mount.score;
        selection.Consider(lamp, mount.index, tracker);
    }
}

// Ground spread follows the measured mount in camera space. Screen distance
// alone shortens the shaft as the camera tilts toward the floor.
std::array<float, kVec4Count> ProjectLampFoot(const DisplayPageState& page,
                                              std::uint32_t post_owner, ProjectedPoint foot,
                                              const LightView& view, int margin,
                                              RenderDynamicLight& light)
{
    // Wall wicks can lack a separate floor anchor. Scale their direct range
    // even when there is no support plane for a reflected pool.
    const float native_radius = light.radius;
    light.radius *= view.reach;
    if (post_owner != 0U)
    {
        const auto posts = std::span{page.posts}.first(page.post_count);
        const auto post = std::ranges::find(posts, post_owner, &DisplayPageState::LampPost::id);
        if (post != posts.end())
        {
            foot = post->foot;
            if (view.interpolated)
            {
                const auto pose =
                    SampleFixture(page, ActiveGPU().motion_state.motion, post->motion);
                if (pose.foot.depth > 0.0F)
                {
                    foot = pose.foot;
                }
            }
        }
    }
    if (!(foot.depth > 0.0F) || !(light.view_z > 0.0F))
    {
        return {};
    }
    const auto xy = ProjectScreenToLightView(foot.x, foot.y, margin, view.ubo);
    const auto& camera = view.lights.view;
    const float height = LampHeightPx({light.x, light.y, light.view_z}, {xy.x, xy.y, foot.depth},
                                      camera[0], camera[1], camera[2]);
    if (!(height >= 4.0F && height <= view.ubo.dst_h))
    {
        return {};
    }
    constexpr std::uint32_t kGlassAmber = 0xFF801CU; // wickLight glass tint in bof3_light_sources.
    // A broad fire can sit low in its hearth. Both the height and the spread of
    // the source constrain the pool of light on the supporting plane.
    const float spread = std::max(height * 0.72F, native_radius * 0.4F);
    const float radius = std::clamp(spread * view.reach, 4.0F, 80.0F);
    light.radius = std::max(light.radius, std::sqrt(height * height + radius * radius));
    if (light.color_rgb == kWarmFixture)
    {
        light.color_rgb = kGlassAmber;
    }
    return {xy.x, xy.y, foot.depth, radius};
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

bool WantsAuraAnchors(const FieldEnvironment& field, float aura_scalar, bool presence) noexcept
{
    return field.region != SceneMap && field.combatant_count > 0U &&
           (presence || aura_scalar > kAuraVisibleMin);
}

namespace
{
struct AuraInstanceTrack
{
    std::uint32_t key = 0U;
    float envelope = 0.0F;
    float kind = 0.0F;
    std::array<float, 4> col{};
    bool active_this_frame = false;
};

struct AuraPresentationTracker
{
    std::array<AuraInstanceTrack, SCENE_MAX_BATTLE_COMBATANTS> tracks{};
    std::size_t count = 0U;
    std::uint64_t last_tick_ns = 0U;
    float clock_sec = 0.0F;
    std::uint16_t last_area_id = 0U;
    SceneEnvironment last_region = SceneOutdoor;
};

AuraPresentationTracker s_aura_tracker{};

float PersistentPhaseFromKey(std::uint32_t key) noexcept
{
    constexpr float kTwoPi = 6.28318530717958647692F;
    std::uint32_t h = key ^ 0x9E3779B9U;
    h ^= h >> 16U;
    h *= 0x85EBCA6BU;
    h ^= h >> 13U;
    h *= 0xC2B2AE35U;
    h ^= h >> 16U;
    return static_cast<float>(h & 0xFFFFU) * (kTwoPi / 65536.0F);
}
} // namespace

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
            if (e_count < enemy.size())
            {
                enemy[e_count++] = r;
            }
        }
        else if (p_count < party.size())
        {
            party[p_count++] = r;
        }
    }
    auto by_score = [](const Ranked& a, const Ranked& b)
    { return a.score != b.score ? a.score > b.score : a.idx < b.idx; };
    auto sort_ranked = [&](auto& arr, std::size_t n)
    {
        for (std::size_t i = 1U; i < n; ++i)
        {
            const Ranked key = arr[i];
            std::size_t j = i;
            while (j > 0U && by_score(key, arr[j - 1U]))
            {
                arr[j] = arr[j - 1U];
                --j;
            }
            arr[j] = key;
        }
    };
    sort_ranked(party, p_count);
    sort_ranked(enemy, e_count);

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
        static_cast<float>(!muted && !lc.reduced_motion &&
                           (lc.impact_motion || lc.spell_impact_fx || lc.battle_modern_fx ||
                            lc.experimental_spell_aura_mode)),
        muted ? 0.0F : EffectIntensityScalar(lc.spell_impact_fx)};
    ubo.eye_candy_time = {
        lc.reduced_motion ? 0.0F : static_cast<float>(field.frame) * kEyeCandyFrameTimeScale,
        field.region == SceneWater ? 1.0F : 0.0F, IsBattleRegion(field.region) ? 1.0F : 0.0F,
        muted ? 1.0F : 0.0F};
}

} // namespace

LightMaskModUbo BuildLightMaskModUbo(const FieldEnvironment& field,
                                     std::span<const RenderVRAMLightRule> rules)
{
    LightMaskModUbo mod{.floors = BuildSpriteFloorUbo(field)};
    const auto& present = ActiveGPU().present;
    const bool has_overrides = present.render_overrides_any;
    const bool battle = IsBattleRegion(field.region);
    bool suppressed = (field.flags & SceneEnvFlagNoEffectLight) != 0U;
    bool luminous = (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    if (battle && has_overrides)
    {
        if (const auto rule = ResolveRenderSpellRule(field.active_bmagic_id))
        {
            if (rule->suppress.has_value())
            {
                suppressed = *rule->suppress;
                luminous = !suppressed;
            }
            const std::uint32_t c = rule->color_tint.value_or(0xFFFFFFU);
            mod.spell_mod = {static_cast<float>((c >> kHalfWordShift) & kByteMask) / kRgbChannelMax,
                             static_cast<float>((c >> kByteShift) & kByteMask) / kRgbChannelMax,
                             static_cast<float>(c & kByteMask) / kRgbChannelMax, rule->gain};
            mod.rule_header[kRuleHeaderSpellMod] = kAuthoredRule;
        }
    }
    // Preserve the actual animated CLUT and vertex colors. Authored mod
    // rules own both tint and gain whenever one matches the active module.
    const int level = std::max<int>(present.field_effects.spell_particles,
                                    present.light_controls.spell_impact_fx);
    if (battle && field.active_bmagic_id && present.spell_radiance_cb && level > 0 &&
        !present.flash_reduction && !present.light_controls.reduced_motion &&
        !mod.rule_header[kRuleHeaderSpellMod])
    {
        const float gain = present.spell_radiance_cb(field.active_ability_id);
        if (gain > 0.0F)
        {
            // Only actual colored additive texels can light a dark cast.
            // Keep its neutral cores and ordinary alpha-blended clouds dark.
            suppressed = false;
            mod.rule_header[kRuleHeaderSpellMod] = kNativePalette;
            mod.spell_mod[kSpellGainLane] = std::lerp(1.0F, gain, VisualIntensityScale(level));
        }
    }
    std::size_t out_count = 0U;
    // Mod VRAM light rules have highest priority.
    for (const auto& r : rules)
    {
        if (out_count >= kMaxEmitterRules)
        {
            break;
        }
        std::int32_t flags = 0;
        if (r.battle_only)
        {
            flags |= SceneRuleFlagBattleOnly;
        }
        if (r.field_only)
        {
            flags |= SceneRuleFlagFieldOnly;
        }
        if (present.light_controls.diorama_details)
        {
            flags |= SceneRuleFlagExactTexel | SceneRuleFlagAuthoredMask;
        }
        auto& dst = mod.rules[out_count++];
        dst.match = {static_cast<std::int32_t>(r.page), r.clut, flags, SceneRuleChromaDirect};
        dst.uvRect = {static_cast<std::int32_t>(r.u0), static_cast<std::int32_t>(r.v0),
                      static_cast<std::int32_t>(r.u1), static_cast<std::int32_t>(r.v1)};
        dst.emit = {static_cast<float>((r.color_rgb >> kHalfWordShift) & kByteMask) /
                        kRgbChannelMax,
                    static_cast<float>((r.color_rgb >> kByteShift) & kByteMask) / kRgbChannelMax,
                    static_cast<float>(r.color_rgb & kByteMask) / kRgbChannelMax, r.gain};
        dst.extra = {r.threshold, 1.0F, 0.0F, 0.0F};
    }
    // Append game-layer active scene/arena emitter rules.
    const std::size_t game_rules =
        std::min<std::size_t>(field.emitter_rule_count, SCENE_MAX_EMITTER_RULES);
    for (std::size_t i = 0U; i < game_rules && out_count < kMaxEmitterRules; ++i)
    {
        const auto& src = field.emitter_rules[i];
        if (battle && present.light_controls.battle_modern_fx == 0 &&
            (src.match[2] & SceneRuleFlagGlassFacet) != 0)
        {
            continue;
        }
        auto& dst = mod.rules[out_count++];
        dst.match = {src.match[0], src.match[1], src.match[2], src.match[3]};
        dst.uvRect = {src.uv_rect[0], src.uv_rect[1], src.uv_rect[2], src.uv_rect[3]};
        dst.emit = {src.emit[0], src.emit[1], src.emit[2], src.emit[3]};
        dst.extra = {src.extra[0], src.extra[1], src.extra[2], src.extra[3]};
    }
    if (!battle)
    {
        mod.spell_mod[3] = field.light_atlas == SceneAtlasStation ? 0.45F : 1.0F;
    }
    mod.rule_header[kRuleHeaderCount] = static_cast<std::int32_t>(out_count);
    if (battle && suppressed)
    {
        mod.rule_header[kRuleHeaderSpellState] = -1;
    }
    else if (battle && field.active_bmagic_id != 0U)
    {
        const auto signature = ResolveElementalSignature(field.active_element_mask);
        mod.rule_header[kRuleHeaderSpellState] = luminous ? 1 : 0;
        mod.rule_header[kRuleHeaderElementHint] =
            static_cast<std::int32_t>(signature.shader_element_hint);
    }
    return mod;
}

AtmosphereLightingProfile ResolveAtmosphereLightingProfile(float sun_phase, int clock_mode,
                                                           int weather_mode,
                                                           SceneEnvironment region,
                                                           bool has_sun_azimuth,
                                                           float weather_strength) noexcept
{
    const bool outdoor = psx::ReceivesSunlight(region);
    const float rain = std::clamp(weather_strength, 0.0F, 1.0F);
    AtmosphereLightingProfile prof{
        .key_elevation = outdoor ? 0.78F : 0.92F,
        .key_angular_radius = outdoor ? 0.075F : 0.11F,
        .shadow_strength_mult = 1.0F,
        .shadow_softness_mult = 1.0F,
        .wetness = WeatherWetnessForRegion(weather_mode, region) * rain,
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
            prof.key_elevation = 0.36F + (0.40F * (-alt));
            prof.key_angular_radius = 0.100F + (0.005F * (-alt));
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
    if (weather_mode == 5 || weather_mode == kBlizzard)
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
    else if (weather_mode == kDrizzle || weather_mode == kShowersMode)
    {
        const float strength = weather_mode == kDrizzle ? 0.55F : rain;
        prof.key_angular_radius =
            std::lerp(prof.key_angular_radius, std::max(prof.key_angular_radius, 0.16F), strength);
        prof.shadow_strength_mult *= 1.0F - 0.18F * strength;
        prof.shadow_softness_mult *= 1.0F + 0.18F * strength;
    }
    return prof;
}

AtmosphereFogParams ResolveAtmosphereFog(float sun_phase, int clock_mode, int weather_mode,
                                         SceneEnvironment region, int depth_fog_level,
                                         const RenderAtmosphereOverride& atmo,
                                         float weather_strength) noexcept
{
    const float rain =
        weather_mode == kShowersMode ? std::clamp(weather_strength, 0.0F, 1.0F) : 1.0F;
    constexpr std::uint32_t kDefaultFogRgb = 0xA8B8CCU;
    constexpr std::uint32_t kRainFog = 0x788BA0U;
    constexpr std::uint32_t kSnowFog = 0xC8D4E2U;
    constexpr std::uint32_t kStormFog = 0x344256U;
    constexpr std::uint32_t kEmberFog = 0x52342AU;
    constexpr std::uint32_t kSandFog = 0xB89462U;
    constexpr std::uint32_t kChrysmFog = 0x527C96U;
    constexpr float kBuiltinDepthFogDensity = 0.14F;
    const bool outdoor = psx::ReceivesSunlight(region);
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
        case kDrizzle:
        case kShowersMode:
        case 2:
            fog_rgb = LerpRgb24(fog_rgb, kRainFog, weather_mode == 2 ? 0.42F : 0.16F * rain);
            break;
        case kBlizzard:
        case 3:
            fog_rgb = LerpRgb24(fog_rgb, kSnowFog, weather_mode == 3 ? 0.45F : 0.62F);
            break;
        case 5:
            fog_rgb = LerpRgb24(fog_rgb, kStormFog, 0.58F);
            break;
        case 6:
            fog_rgb = LerpRgb24(fog_rgb, kEmberFog, 0.45F);
            break;
        case 7:
            fog_rgb = LerpRgb24(fog_rgb, kSandFog, 0.62F);
            break;
        case 8:
            fog_rgb = LerpRgb24(fog_rgb, kChrysmFog, 0.40F);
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
            if (weather_mode == 7 || weather_mode == kBlizzard)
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
            else if (weather_mode == kDrizzle || weather_mode == kShowersMode)
            {
                mult = 1.0F + (0.07F * rain);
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
    const bool constrained = ActiveGPU().res.policy.compact_post;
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

SDL_GPUComputePipeline* EnsureLightOccupancyPipeline()
{
    return ActiveGPU().res.light_occupancy_pipe.Resolve(
        "light_occupancy.comp", {kLightOccupancySpv, kLightOccupancySpvLen}, 16U, 8U, 0U);
}

SDL_GPUTexture* FindRadianceTiles(FrameCommands cmd, SDL_GPUTexture* scene)
{
    // White enables every tile, including when a device cannot run this optional pass.
    auto* pipeline = EnsureLightOccupancyPipeline();
    if (!pipeline)
    {
        return EnsureWhiteFallbackTex(cmd);
    }
    auto& gpu = ActiveGPU();
    auto& tiles = gpu.targets.light_occupancy;
    if (!tiles)
    {
        auto* dev = gpu.res.device.get();
        tiles.Reset(dev,
                    CreateFrameTexture2D(dev, kRadianceTileCount, kRadianceTileCount,
                                         SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                         SDL_GPU_SAMPLECOUNT_1, TextureComputePipeline::kUsage));
        if (!tiles)
        {
            return EnsureWhiteFallbackTex(cmd);
        }
    }
    SDL_GPUStorageTextureReadWriteBinding dst{};
    dst.texture = tiles.Get();
    const ScopedComputePass pass(cmd, &dst, 1U);
    if (!pass)
    {
        return EnsureWhiteFallbackTex(cmd);
    }
    SDL_BindGPUComputePipeline(pass.Get(), pipeline);
    const SDL_GPUTextureSamplerBinding src{scene, gpu.res.sampler.Get()};
    SDL_BindGPUComputeSamplers(pass.Get(), 0U, &src, 1U);
    SDL_DispatchGPUCompute(pass.Get(), 1U, 1U, 1U);
    return tiles.Get();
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

void ResetAuraPresentationTracker() noexcept
{
    s_aura_tracker = {};
}

AuraSelectionResult ResolveAuraPresentation(const GPUContext& gpu, const FieldEnvironment& field,
                                            const LightView& view,
                                            LightCompositeModUbo& mod_ubo) noexcept
{
    AuraSelectionResult res{};
    const auto& present = gpu.present;
    const auto& lc = present.light_controls;
    res.muted = present.flash_reduction || lc.reduced_motion;
    const float aura_scalar = EffectIntensityScalar(present.field_effects.status_aura_fx);
    const bool enabled = aura_scalar > kAuraVisibleMin && field.region != SceneMap;
    if (!enabled)
    {
        ResetAuraPresentationTracker();
        mod_ubo.modern_params[3] = 0.0F;
        return res;
    }

    const auto& page = present.pages[DisplayPageIndex(static_cast<int>(view.ubo.src_y))];
    const auto& auras = page.tailored_auras;
    const bool tailored = auras.serial != 0U && page.environment.frame == field.frame &&
                          page.environment.area_id == field.area_id;
    if (tailored || s_aura_tracker.last_area_id != field.area_id ||
        s_aura_tracker.last_region != field.region)
    {
        ResetAuraPresentationTracker();
        s_aura_tracker.last_area_id = field.area_id;
        s_aura_tracker.last_region = field.region;
    }

    float dt = 0.0F;
    const bool paused = (field.flags & SceneEnvFlagPaused) != 0U;
    if (tailored)
    {
        s_aura_tracker.clock_sec = static_cast<float>(field.frame % 480U) / 30.0F;
    }
    else if (gpu.res.headless_mode)
    {
        dt = paused ? 0.0F : (1.0F / 60.0F);
    }
    else
    {
        const auto now_ns =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        if (s_aura_tracker.last_tick_ns != 0U && now_ns > s_aura_tracker.last_tick_ns)
        {
            dt = std::min(static_cast<float>(now_ns - s_aura_tracker.last_tick_ns) * 1e-9F, 0.05F);
        }
        s_aura_tracker.last_tick_ns = now_ns;
        dt = paused ? 0.0F : dt;
    }
    if (!res.muted && dt > 0.0F)
    {
        s_aura_tracker.clock_sec = std::fmod(s_aura_tracker.clock_sec + dt, 16.0F);
    }
    res.anim_time_sec = res.muted ? 0.0F : s_aura_tracker.clock_sec;

    for (std::size_t i = 0U; i < s_aura_tracker.count; ++i)
    {
        s_aura_tracker.tracks[i].active_this_frame = false;
    }

    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    std::array<std::size_t, kMaxCombatantAnchors> chosen{};
    const std::size_t count = SelectSixCombatantAnchors(field, chosen);
    res.anchor_count = count;

    constexpr float kFadeInRate = 1.0F / 0.40F;
    constexpr float kFadeOutRate = 1.0F / 0.48F;
    constexpr float kBoundsPadPx = 14.0F;

    for (std::size_t row = 0U; row < count; ++row)
    {
        const BattleCombatantVisual& c = field.combatants[chosen[row]];
        const CombatantAuraSignature sig = ResolveCombatantAuraSignature(c);
        const bool active = !tailored && sig.priority > 0;
        const std::uint32_t key =
            c.instance_key != 0U
                ? c.instance_key
                : (static_cast<std::uint32_t>(c.slot_id) |
                   (static_cast<std::uint32_t>(c.form_or_stat_hint & SceneCombatantEnemyFlag)
                    << 8U) |
                   (static_cast<std::uint32_t>(chosen[row] + 1U) << 16U));

        auto tracks = std::span{s_aura_tracker.tracks}.first(s_aura_tracker.count);
        const auto match = std::ranges::find(tracks, key, &AuraInstanceTrack::key);
        auto* tr = match == tracks.end() ? nullptr : &*match;
        if (tr == nullptr && active && s_aura_tracker.count < s_aura_tracker.tracks.size())
        {
            tr = &s_aura_tracker.tracks[s_aura_tracker.count++];
            *tr = AuraInstanceTrack{.key = key, .envelope = 0.0F, .kind = sig.shader_kind};
        }

        float env = 0.0F;
        if (tailored && PackTailoredAura(auras, c, present, res.tail_rows[row]))
        {
            env = 1.0F;
            res.tailored_row_mask |= 1U << row;
        }
        else if (tr != nullptr)
        {
            tr->active_this_frame = true;
            if (active)
            {
                tr->envelope =
                    gpu.res.headless_mode ? 1.0F : std::min(1.0F, tr->envelope + dt * kFadeInRate);
                tr->kind = sig.shader_kind;
                tr->col = mod_ubo.anchors[row].col;
            }
            else
            {
                tr->envelope = std::max(0.0F, tr->envelope - dt * kFadeOutRate);
            }
            env = tr->envelope;
        }

        const float body_h = c.body_height_px >= 6U ? static_cast<float>(c.body_height_px) : 30.0F;
        const float clearance = static_cast<float>(c.clearance_px);
        const float phase = PersistentPhaseFromKey(key);
        const LightViewAnchor pos = ProjectScreenToLightView(
            static_cast<float>(c.screen_x), static_cast<float>(c.screen_y), margin, view.ubo);
        const float view_z = (c.view_z > 0.0F && std::isfinite(c.view_z)) ? c.view_z : 0.0F;

        res.aura_meta[row] = {body_h, clearance, phase, env};
        res.owner_foot_z_clear[row] = {pos.x, pos.y, view_z, clearance};
        res.owner_bounds[row] = {pos.x - body_h * 0.85F - kBoundsPadPx,
                                 pos.y - body_h - clearance - kBoundsPadPx,
                                 pos.x + body_h * 0.85F + kBoundsPadPx, pos.y + kBoundsPadPx};

        const std::uint8_t slot = c.slot_id != 0U ? c.slot_id : static_cast<std::uint8_t>(row + 1U);
        if (env > 0.001F && slot >= 1U && slot < res.slot_to_row.size())
        {
            res.slot_to_row[slot] = static_cast<std::int32_t>(row + 1U);
            res.has_active_aura = true;
            if (mod_ubo.anchors[row].pos[3] <= 0.0F && tr != nullptr)
            {
                mod_ubo.anchors[row].pos[2] = tr->kind;
                mod_ubo.anchors[row].pos[3] = aura_scalar;
                mod_ubo.anchors[row].col = tr->col;
            }
        }
    }

    // Compact expired tracks.
    std::size_t write = 0U;
    for (std::size_t i = 0U; i < s_aura_tracker.count; ++i)
    {
        auto& tr = s_aura_tracker.tracks[i];
        if (!tr.active_this_frame)
        {
            tr.envelope = std::max(0.0F, tr.envelope - dt * kFadeOutRate);
        }
        if (tr.envelope > 0.001F)
        {
            s_aura_tracker.tracks[write++] = tr;
        }
    }
    s_aura_tracker.count = write;

    if (!res.has_active_aura)
    {
        mod_ubo.modern_params[3] = 0.0F;
    }
    return res;
}

bool PrepareLightEmitters(LightView& view, const FieldEnvironment& field, bool include_retail,
                          bool has_depth, float sun_phase)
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
    const LightViewQuery query{field, view.ubo, margin, animate, animate, &ProjectViewLight};
    std::array<RenderDynamicLight, kMaxDynamicLights + FixtureList::kCapacity> lights{};
    std::size_t before_particles = 0U;
    const auto count = FillViewLights(lights.data(), kMaxDynamicLights, &query, &before_particles);
    const auto mat = HasRenderMaterialOverrides()
                         ? ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground)
                         : RenderMaterialProfile{};
    mod.header[1] = mat.active ? mat.emissive_gain : 1.0F;

    // Only the radiance field receives extra emission. The visible lamp retains
    // its original palette and the composite shoulder limits reflected energy.
    constexpr float kWorldEmissionGain = 3.0F;
    const bool world_lights = HasModernWorldLights(present.light_controls);
    if (world_lights && !present.flash_reduction)
    {
        mod.header[1] *= kWorldEmissionGain;
    }

    auto& tracker = LocalLightTracker();
    // Shadow weights belong to stable emitter IDs in this area, including during
    // a battle. An empty depth pass can miss a lamp without extinguishing it.
    constexpr std::uint32_t kMaxMissingFrames = 4U;
    if (tracker.area != field.area_id || field.frame < tracker.prev_frame)
    {
        tracker.prev_count = 0U;
    }
    LocalSelection selection{};
    std::array<std::array<float, kVec4Count>, FixtureList::kCapacity> supports{};
    std::array<float, FixtureList::kCapacity> glass_radii{};
    const bool want_local_3d =
        world_lights || (present.light_controls.modern_shadows && present.soft_shadows > 0);
    const bool lab = field.light_atlas == SceneAtlasSanctuary && !IsBattleRegion(field.region);
    auto next = count;
    if (want_local_3d && mod.view[3] > 0.0F)
    {
        // Screen motes have no persistent mount, even if a projection supplies depth.
        for (std::size_t i = 0U; i < before_particles; ++i)
        {
            selection.Consider(lights[i], i, tracker);
        }
        if (include_retail)
        {
            const auto page = DisplayPageIndex(static_cast<int>(view.ubo.tex_h));
            const auto& fixtures = present.pages[page].fixtures;
            for (const auto& lamp : std::span{fixtures.lights}.first(fixtures.count))
            {
                auto pose = view.interpolated ? SampleFixture(present.pages[page],
                                                              gpu.motion_state.motion, lamp.motion)
                                              : FixturePose{};
                if (!(pose.source.depth > 0.0F))
                {
                    pose = {{lamp.x, lamp.y, lamp.view_z}, lamp.foot, lamp.radius};
                }
                auto& l = lights[next];
                l = {.id = lamp.id,
                     .x = pose.source.x,
                     .y = pose.source.y,
                     .view_z = pose.source.depth,
                     .radius = pose.radius,
                     .intensity = lamp.strength,
                     .color_rgb = lamp.color};
                if (query.Project(l))
                {
                    // A fixture whose wick lies in the guard band has no visible
                    // mask samples. Reserve the limited shadow slots for lit glass.
                    constexpr float kEdge = 12.0F;
                    const float distance =
                        std::min({l.x, l.y, view.ubo.dst_w - l.x, view.ubo.dst_h - l.y});
                    const float t = std::clamp(distance / kEdge, 0.0F, 1.0F);
                    l.intensity *= t * t * (3.0F - 2.0F * t);
                    if (l.intensity > kFlickerEpsilon)
                    {
                        if (lamp.motion.kind == FixtureKind::Cage)
                        {
                            // A suspended lamp has no measured post. Its volume intersects
                            // the actual stair treads, beams and landing at their own depth.
                            glass_radii[next - count] = l.radius / kCageRange;
                            l.radius *= view.reach;
                            supports[next - count] = {l.x, l.y, l.view_z, l.radius};
                        }
                        else
                        {
                            supports[next - count] = ProjectLampFoot(
                                present.pages[page], lamp.post_owner, pose.foot, view, margin, l);
                        }
                        if (!lab)
                        {
                            selection.Consider(l, next, tracker);
                        }
                        ++next;
                    }
                }
            }
        }
    }
    if (lab && next > count)
    {
        const auto centre = ProjectScreenToLightView(field.foot_x, field.foot_y, margin, view.ubo);
        SelectLabShadows(selection, tracker, std::span{lights}.first(next), count, supports,
                         centre);
    }
    auto selected = std::span{selection.indices}.first(selection.count);
    // Three shadow channels need a stable light order even when their scores cross.
    const auto by_id = [&](std::size_t a, std::size_t b)
    { return lights[a].id != lights[b].id ? lights[a].id < lights[b].id : a < b; };
    for (auto rest = selected; rest.size() > 1; rest = rest.subspan(1))
    {
        std::ranges::iter_swap(rest.begin(), std::ranges::min_element(rest, by_id));
    }
    // Depth-aware sources precede planar lights in the radiance pass.
    std::array<std::size_t, kMaxDynamicLights> order{};
    std::size_t dynamic_3d = 0U;
    LightSelectionTracker next_tracker{
        .prev_count = selection.count, .prev_frame = field.frame, .area = field.area_id};
    view.local_3d_count = selection.count;
    std::size_t ground_count = 0U;
    mod.ground = {};
    // The daylight grade follows the RC pass. Retain the indoor exposure when
    // the clock is off and ease the reflected pool down under direct sunlight.
    float adaptation = 1.0F;
    if (world_lights && psx::ReceivesSunlight(field.region) && sun_phase >= 0.0F &&
        std::ranges::any_of(selected, [&](std::size_t i)
                            { return i >= count && supports[i - count][2] > 0.0F; }))
    {
        const float night = std::clamp(0.5F - std::sin(sun_phase * kTwoPi), 0.0F, 1.0F);
        constexpr float kDayReturn = 0.30F;
        constexpr float kNightReturn = 2.10F;
        adaptation = std::lerp(kDayReturn, kNightReturn, night * night * (3.0F - 2.0F * night));
    }
    constexpr float kLabEmitterRadius = 4.0F;
    constexpr float kMaxEmitterRadius = 12.0F;
    for (std::size_t i = 0U; i < selection.count; ++i)
    {
        const auto& l = lights[selected[i]];
        if (selected[i] < count)
        {
            order[dynamic_3d++] = selected[i];
        }
        next_tracker.prev_ids[i] = l.id;
        next_tracker.prev_weights[i] =
            tracker.AdvanceWeight(l.id, gpu.res.headless_mode, field.frame);
        const LinearRgb lin = Rgb24ToLinear(l.color_rgb);
        const float glass = selected[i] >= count ? glass_radii[selected[i] - count] : 0.0F;
        view.local_3d[i] = {
            .x = l.x,
            .y = l.y,
            .view_z = l.view_z,
            .range_px = l.radius,
            .r = lin.r,
            .g = lin.g,
            .b = lin.b,
            .intensity = l.intensity * next_tracker.prev_weights[i],
            .emitter_radius_px =
                std::clamp(glass > 0.0F ? glass : l.radius * 0.14F, 2.5F,
                           lab && selected[i] >= count ? kLabEmitterRadius : kMaxEmitterRadius),
            .glass = glass > 0.0F,
        };
        if (world_lights && selected[i] >= count && supports[selected[i] - count][2] > 0.0F)
        {
            mod.ground[ground_count++] = {
                .source = {l.x, l.y, l.view_z, view.local_3d[i].intensity * adaptation},
                .foot = supports[selected[i] - count],
                .color = {lin.r, lin.g, lin.b, glass},
            };
        }
    }
    if (selection.count != 0U || field.frame - tracker.prev_frame > kMaxMissingFrames)
    {
        tracker = next_tracker;
    }
    // The lab glass and dial also inject coloured light into the cascades.
    // Append their measured positions to the depth-aware prefix, preserving
    // capacity for every registered mod light and impulse.
    auto emitted = count;
    if (lab && world_lights && !present.flash_reduction)
    {
        constexpr float kLabBounceGain = 0.34F;
        constexpr float kLabBounceRadius = 0.65F;
        for (auto i = count; i < next && emitted < order.size(); ++i)
        {
            lights[i].intensity *= kLabBounceGain;
            if (supports[i - count][2] > 0.0F)
            {
                lights[i].radius *= kLabBounceRadius;
            }
            order[dynamic_3d++] = i;
            ++emitted;
        }
    }
    // A spell may borrow a recipient's depth for radiance only. It never
    // owns a shadow channel or participates in fixture hysteresis.
    const auto depth_impact = [&](std::size_t i)
    { return mod.view[3] > 0.0F && lights[i].spell_derived && lights[i].view_z > 0.0F; };
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (depth_impact(i))
        {
            order[dynamic_3d++] = i;
        }
    }
    auto write = dynamic_3d;
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (!depth_impact(i) && !std::ranges::contains(selected, i))
        {
            order[write++] = i;
        }
    }

    view.dominant = 0U;
    view.shadow_source = {};
    view.dominant_spell = false;
    // Beam impacts share the ordinary spell peak but illuminate a smaller footprint.
    constexpr std::array<std::uint16_t, 1> kBeamAbilities{150U}; // Eye Beam
    const bool focused = field.active_bmagic_id != 0U &&
                         std::ranges::contains(kBeamAbilities, field.active_ability_id);
    float best_intensity = -1.0F;
    for (std::size_t i = 0U; i < emitted; ++i)
    {
        const auto& light = lights[order[i]];
        const LinearRgb lin = Rgb24ToLinear(light.color_rgb);
        const float view_z = i < dynamic_3d ? light.view_z : 0.0F;
        // Screen-space impacts are secondary accents. Limit their reach before
        // cascade integration so overlapping flashes cannot flood the arena.
        const bool transient =
            light.spell_derived || (order[i] >= before_particles && order[i] < count);
        const bool accent = transient && IsBattleRegion(field.region);
        constexpr float kImpactReach = 48.0F;
        constexpr float kImpactGain = 0.35F;
        constexpr float kBeamReach = 0.75F;
        const float reach = accent ? std::min(light.radius, kImpactReach) : light.radius;
        mod.pos_radius[i] = {light.x, light.y,
                             accent && focused && light.spell_derived ? reach * kBeamReach : reach,
                             accent ? light.intensity * kImpactGain : light.intensity};
        mod.color_pad[i] = {lin.r, lin.g, lin.b, view_z};
        // The strongest flash can light an actor, but it cannot redirect the
        // scene's projected shadows. Screen particles have no world position.
        if (order[i] < before_particles && !light.spell_derived &&
            light.intensity > view.shadow_source[3])
        {
            view.shadow_source = mod.pos_radius[i];
        }
        const bool spell = light.spell_derived && IsBattleRegion(field.region);
        if ((spell && !view.dominant_spell) ||
            (spell == view.dominant_spell && mod.pos_radius[i][3] > best_intensity))
        {
            view.dominant_spell = spell;
            best_intensity = mod.pos_radius[i][3];
            view.dominant = i;
        }
    }
    mod.header[0] = static_cast<float>(emitted);
    mod.header[3] = static_cast<float>(dynamic_3d);
    return emitted != 0U;
}

constexpr int kLightFlagDiorama = 1;
constexpr int kLightFlagModernShadows = 2;
constexpr int kLightFlagModernLighting = 4;
constexpr int kLightFlagModernShadowMask = kLightFlagDiorama | kLightFlagModernShadows;

[[nodiscard]] float PackSceneLightFlags(const LightControls& lc, bool modern_shadows_active,
                                        std::span<const SelectedLocal3DLight> lights = {},
                                        bool molten = false) noexcept
{
    constexpr int kMoltenBed = 1 << 6;
    int flags = (lc.diorama_details ? kLightFlagDiorama : 0) |
                (modern_shadows_active ? kLightFlagModernShadows : 0) |
                (HasModernWorldLights(lc) ? kLightFlagModernLighting : 0) |
                (molten ? kMoltenBed : 0);
    // Bits 3 through 5 describe the same ordered lights as pos_zr in the composite.
    constexpr int kFirstGlassBit = 3;
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        if (lights[i].glass)
        {
            flags |= 1 << (kFirstGlassBit + i);
        }
    }
    return static_cast<float>(flags);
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
    const auto& dom = view.shadow_source;
    const float exp_shadow_mode =
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region));
    const auto& controls = gpu.present.light_controls;
    const auto dust =
        ApplyBoolOverride(gpu.present.field_effects.ambient_particles, atmo.ambient_particles);
    const bool animate = dust > 0 && !controls.reduced_motion && !IsBattleRegion(field.region) &&
                         !gpu.present.flash_reduction;
    const bool modern_shadows_active = controls.modern_shadows && eff.soft_shadows != 0;
    const bool trace_3d_active =
        (controls.diorama_details || modern_shadows_active) && eff.soft_shadows != 0 && has_depth;
    const float shadow_flags = PackSceneLightFlags(controls, modern_shadows_active);
    const float step_budget = trace_3d_active ? gpu.res.policy.trace_steps : 0.0F;
    const auto atmo_prof = SceneLightingProfile(gpu, field, atmo, sun_phase);
    LightAoModUbo mod_ubo{
        .mod_params = {atmo.ao_strength.value_or(1.0F) * ao_mul,
                       gpu.present.flash_reduction ? 0.0F : atmo.shaft_strength.value_or(1.0F),
                       atmo.sun_azimuth.value_or(0.0F), atmo.sun_azimuth.has_value() ? 1.0F : 0.0F},
        .shadow_params = {atmo.shadow_strength.value_or(1.0F) * atmo_prof.shadow_strength_mult,
                          atmo.shadow_softness.value_or(1.0F) * atmo_prof.shadow_softness_mult,
                          ao_rad, shadow_flags},
        .shadow_map_params = {ProjectionFocalPixels(gpu, view.ubo), has_depth ? 1.0F : 0.0F, dom[0],
                              dom[1]},
        .dom_light_params = {dom[2], dom[3], IsBattleRegion(field.region) ? 1.0F : 0.0F,
                             exp_shadow_mode},
        .volume = {field.cam_x, field.cam_y, animate ? EffectIntensityScalar(dust) : 0.0F,
                   field.region == SceneMap ? 1.0F : (field.region == SceneWater ? -1.0F : 0.0F)},
        .view = BuildViewProjectionVec(gpu, view.ubo, has_depth),
        .key = BuildDirectionalKeyVec(
            sun_phase, field, controls.diorama_details || modern_shadows_active, atmo, atmo_prof),
        .trace = {static_cast<float>(view.local_3d_count), step_budget, 1.0F,
                  std::clamp(32.0F * view.reach, 24.0F, 72.0F)},
    };
    for (std::size_t i = 0U; i < view.local_3d_count; ++i)
    {
        const auto& l = view.local_3d[i];
        mod_ubo.pos_zr[i] = {l.x, l.y, l.view_z, l.range_px};
        mod_ubo.local_params[i] = {l.intensity, l.emitter_radius_px, 0.0F, 0.0F};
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
    const auto atmo_prof = SceneLightingProfile(gpu, field, atmo, sun_phase);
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
    const bool modern_shadows_active = lc.modern_shadows && eff.soft_shadows != 0;
    const bool molten =
        field.light_atlas == SceneAtlasMagma || field.light_atlas == SceneAtlasVolcano;
    const float shadow_flags = PackSceneLightFlags(
        lc, modern_shadows_active, std::span{view.local_3d}.first(view.local_3d_count), molten);
    ubo.modern_params = {EffectIntensityScalar(lc.pbr_shading), shadow_flags,
                         EffectIntensityScalar(lc.battle_modern_fx), aura_scalar};
    constexpr int kPrismBit = 1;
    const bool spell_prism =
        !muted && !lc.reduced_motion && lc.spell_impact_fx > 0 && field.active_bmagic_id != 0U;
    const int aura_mode = lc.experimental_spell_aura_mode | (spell_prism ? kPrismBit : 0);
    ubo.exp_mode_params = {
        static_cast<float>(lc.experimental_pbr_mode),
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region)),
        static_cast<float>(aura_mode),
        ResolveElementalSignature(field.active_element_mask).shader_element_hint};
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool battle = IsBattleRegion(field.region);
    const BattleSplit split = battle ? ComputeBattleSplit(field, margin, view.ubo) : BattleSplit{};
    std::size_t active_anchors = 0U;
    if (WantsAuraAnchors(field, aura_scalar, lc.diorama_details || lc.battle_modern_fx > 0))
    {
        const bool emit_aura = aura_scalar > kAuraVisibleMin;
        std::array<std::size_t, kMaxCombatantAnchors> chosen{};
        active_anchors = SelectSixCombatantAnchors(field, chosen);
        for (std::size_t i = 0U; i < active_anchors; ++i)
        {
            FillAnchorRecord(field.combatants[chosen[i]], margin, view.ubo, aura_scalar, emit_aura,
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
    constexpr float kCasting = 1.0F;
    constexpr float kCastingWithImpulse = 2.0F;
    const bool casting = !muted && !lc.reduced_motion && battle &&
                         (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    const bool impulse = !muted && !lc.reduced_motion && battle && field.active_bmagic_id != 0U &&
                         view.dominant_spell && dom[3] > 0.0F;
    const float state = impulse ? kCastingWithImpulse : casting ? kCasting : 0.0F;
    ubo.direct_light_pos = {dom[0], dom[1], dom[2], state};
    ubo.direct_light_color = {color[0], color[1], color[2], dom[3]};
    ubo.view = BuildViewProjectionVec(gpu, view.ubo, has_depth);
    ubo.key = BuildDirectionalKeyVec(sun_phase, field, lc.diorama_details || modern_shadows_active,
                                     atmo, atmo_prof);
    const int retained =
        gpu.present.TrimScenery()
            ? std::clamp(lc.base_light, kMinSceneryBrightness, kFullSceneryBrightness)
            : kFullSceneryBrightness;
    constexpr float kUnitPercent = 0.01F;
    const bool gallery = lc.diorama_details && field.light_atlas == SceneAtlasSanctuary;
    const float ground_profile = field.region == SceneMap ? 1.0F : (gallery ? -1.0F : 0.0F);
    ubo.local_ctrl = {static_cast<float>(view.local_3d_count), has_light_vis ? 1.0F : 0.0F,
                      ground_profile,
                      static_cast<float>(kFullSceneryBrightness - retained) * kUnitPercent};
    for (std::size_t i = 0U; i < view.local_3d_count; ++i)
    {
        const auto& l = view.local_3d[i];
        ubo.pos_zr[i] = {l.x, l.y, l.view_z, l.range_px};
        ubo.linear_rgbi[i] = {l.r, l.g, l.b, l.intensity};
    }
    return ubo;
}

// Only per-pixel emitter and spell tests remain in the visibility shader.
bool WantsLightVisibility(const LightView& view, const LightAoModUbo& ao, float fade) noexcept
{
    const bool umbra = ao.dom_light_params[3] == 1.0F || ao.dom_light_params[3] == 3.0F;
    const int light_flags = static_cast<int>(ao.shadow_params[3] + 0.5F);
    return (light_flags & kLightFlagModernShadowMask) != 0 && ao.view[3] > 0.5F &&
           ao.view[2] > 0.0F && ao.trace[1] > 0.0F && ao.trace[3] > 0.0F &&
           ao.shadow_params[0] > 0.0F && (view.ubo.disp_h > 0.0F || umbra) && fade > 0.0F;
}

SDL_GPUTexture* GatherAoShadow(FrameCommands cmd, const LightView& view, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* light, SDL_GPUTexture* cones,
                               SDL_GPUTexture* depth_tex, const FieldEnvironment& field,
                               float sun_phase, float fade, const LightAoModUbo& mod_ubo,
                               bool want_visibility, SDL_GPUTexture*& vis_out)
{
    vis_out = nullptr;
    auto& slot = PostPass(PostSlot::LightAo);
    const auto fmt = LightAoFormat();
    const auto w = static_cast<unsigned>(view.rect.w);
    const auto h = static_cast<unsigned>(view.rect.h);
    auto* target = EnsurePostTarget(slot, w, h, fmt);
    // Always bind a matching-size LightVis target so LightAo uses one unified 2-MRT pipeline
    // (0 Vulkan VUIDs, eliminates kLightAoSingleSpv).
    SDL_GPUTexture* vis_tex =
        EnsurePostTarget(PostPass(PostSlot::LightVis), w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    auto* pipe = EnsureLightAoPipeline(true);
    if (!pipe || !target || !vis_tex || !depth_tex)
    {
        return nullptr;
    }
    SDL_GPUTexture* sole_tex = ComputeSoleContact(cmd, view, mask, depth_tex, mod_ubo);
    if (!sole_tex)
    {
        return nullptr;
    }
    auto* sampler = ActiveGPU().res.sampler.Get();
    auto* linear = ActiveGPU().res.linear_sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, kLightAoSamplers> inputs = {
        {{src, sampler},
         {mask, sampler},
         {light, linear},
         {depth_tex, sampler},
         {cones ? cones : light, linear},
         {sole_tex, sampler}}};
    const FieldUbo ubo{
        .base = view.ubo,
        .extra_x = sun_phase,
        .extra_y = field.cam_yaw,
        .extra_z = static_cast<float>(field.frame),
        .extra_w = fade,
    };
    DrawFullscreenPassUbos(cmd, pipe, target, false, view.rect, inputs, &ubo,
                           static_cast<Uint32>(sizeof(ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)), true, vis_tex);
    vis_out = want_visibility ? vis_tex : nullptr;
    return target;
}

} // namespace platform::gfx::detail
