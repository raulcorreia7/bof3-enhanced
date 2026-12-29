#include "engine/core/fs/fs.h"
#include "engine/feedback/mechanic_catalog.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "sdk/runtime/feedback.h"
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string_view>
#include <utility>

namespace runtime
{
namespace
{

using PK = platform::gfx::ParticleKind;
using LP = platform::gfx::LightImpulsePreset;
using MF = MechanicFamily;
using LC = LuminanceClass;
using AR = SpellAnchorRole;

constexpr std::uint8_t kGlintTier = 2U;
constexpr std::uint8_t kElementWaveTier = 2U;
constexpr std::uint8_t kWaveTier = 3U;

// A contact can scatter debris without emitting light. Only reflective or hot
// material contributes a short secondary glint to the existing world lighting.
struct Contact
{
    FeedbackCueID cue;
    FeedbackFlavor flavor;
    platform::gfx::ParticleKind kind;
    platform::gfx::PigmentPair pigment;
    float speed;
    float gravity;
    float peak;
    float offset_y;
};

using FC = FeedbackCueID;
using FF = FeedbackFlavor;
constexpr Contact kContacts[] = {
    {FC::Miss, FF::Default, PK::DesertSand, {0xD6C6ABU, 0x8B7663U}, 0.16F, 0.72F, 0.0F, 12.0F},
    {FC::DoorWarp, FF::Default, PK::AuraMote, {0xB8E6FFU, 0x7188BAU}, 0.13F, -0.12F, 0.06F, 7.0F},
    {FC::Interact,
     FF::Default,
     PK::ShimmerGlint,
     {0xFFF1B8U, 0xC58D50U},
     0.08F,
     0.08F,
     0.04F,
     -4.0F},
    {FC::Interact,
     FF::Electric,
     PK::StarGlimmer,
     {0xFFEAB0U, 0xCE934AU},
     0.11F,
     0.44F,
     0.07F,
     -5.0F},
    {FC::Interact, FF::Wind, PK::ShimmerGlint, {0xDBF6FFU, 0x779BC0U}, 0.27F, 0.48F, 0.08F, 4.0F},
    {FC::Interact, FF::Fire, PK::FlameCinder, {0xFFD692U, 0xB8532CU}, 0.22F, 0.34F, 0.12F, 1.0F},
    {FC::Interact, FF::Earth, PK::RockDebris, {0xCDB493U, 0x725947U}, 0.22F, 1.45F, 0.0F, 9.0F},
    {FC::Interact,
     FF::HeavyVisual,
     PK::DesertSand,
     {0xDAC29AU, 0x92725AU},
     0.14F,
     0.88F,
     0.0F,
     9.0F},
};

struct Style
{
    MF family;
    LC luminance;
    std::uint8_t tier;
    PK primary;
    PK secondary;
    std::uint32_t start_rgb;
    std::uint32_t end_rgb;
    float gravity;
    float drag;
    float speed;
    float speed_per_tier;
    float life_sec;
    float life_per_tier;
    float alpha_scale;
    LP preset;
    bool directional;
    bool impact_wave;
    AR anchor_role = AR::TargetBurst;
};

constexpr AbilityVisualProfile Compose(std::uint16_t id, const Style& s) noexcept
{
    const auto tier_scale = static_cast<float>(s.tier);
    return {id,
            s.family,
            s.luminance,
            s.tier,
            s.primary,
            s.secondary,
            s.start_rgb,
            s.end_rgb,
            s.gravity,
            s.drag,
            s.speed + (s.speed_per_tier * tier_scale),
            s.life_sec + (s.life_per_tier * tier_scale),
            s.alpha_scale,
            s.preset,
            s.directional,
            s.impact_wave,
            s.anchor_role};
}

constexpr std::uint32_t kFireStart = 0xFFE07AU;
constexpr std::uint32_t kFireEnd = 0xE84418U;
constexpr std::uint32_t kFrostStart = 0xD8F6FFU;
constexpr std::uint32_t kFrostEnd = 0x3AA0F0U;
constexpr std::uint32_t kThunderStart = 0xFFF2A8U;
constexpr std::uint32_t kThunderEnd = 0x4E8BFFU;
constexpr std::uint32_t kWindStart = 0xC6F0B4U;
constexpr std::uint32_t kWindEnd = 0x76B892U;
constexpr std::uint32_t kEarthStart = 0xE2BA78U;
constexpr std::uint32_t kEarthEnd = 0x9C6834U;
constexpr std::uint32_t kScorchStart = 0xFFD06EU;
constexpr std::uint32_t kScorchEnd = 0xD85020U;
constexpr std::uint32_t kHolyStart = 0xFFF4C4U;
constexpr std::uint32_t kHolyEnd = 0x8EF0B8U;
constexpr std::uint32_t kPsionicStart = 0xD8B8FFU;
constexpr std::uint32_t kPsionicEnd = 0x6280E8U;
constexpr std::uint32_t kHealStart = 0x009E73U;
constexpr std::uint32_t kHealEnd = 0xE69F00U;
constexpr std::uint32_t kReviveStart = 0xFFEFA8U;
constexpr std::uint32_t kReviveEnd = 0x009E73U;
constexpr std::uint32_t kCleanseStart = 0xE8FFF8U;
constexpr std::uint32_t kCleanseEnd = 0x56B4E9U;
constexpr std::uint32_t kTrickStart = 0xE8EEF8U;
constexpr std::uint32_t kTrickEnd = 0x9FB2CCU;
constexpr std::uint32_t kDrainManaStart = 0x56B4E9U;
constexpr std::uint32_t kDrainManaEnd = 0x0072B2U;
constexpr std::uint32_t kDrainLifeStart = 0xFF7272U;
constexpr std::uint32_t kDrainLifeEnd = 0x9E2438U;

constexpr Style kPlaceholderStyle{MF::Placeholder,
                                  LC::NonLuminous,
                                  0U,
                                  PK::ShimmerGlint,
                                  PK::ShimmerGlint,
                                  0x0U,
                                  0x0U,
                                  0.0F,
                                  3.0F,
                                  0.0F,
                                  0.0F,
                                  0.2F,
                                  0.0F,
                                  0.0F,
                                  LP::Custom,
                                  false,
                                  false};
constexpr Style kPhysicalStyle{MF::PhysicalStrike,
                               LC::NonLuminous,
                               1U,
                               PK::ShimmerGlint,
                               PK::StarGlimmer,
                               0xFFFFFFU,
                               0xD8E4F0U,
                               0.90F,
                               4.4F,
                               0.40F,
                               0.0F,
                               0.18F,
                               0.0F,
                               0.62F,
                               LP::Custom,
                               true,
                               false,
                               AR::TargetBurst};
constexpr Style kFireStyle{MF::FireSpell,
                           LC::ElementalGlow,
                           1U,
                           PK::FlameCinder,
                           PK::Ember,
                           kFireStart,
                           kFireEnd,
                           -0.34F,
                           3.6F,
                           0.38F,
                           0.05F,
                           0.20F,
                           0.04F,
                           0.90F,
                           LP::Fire,
                           false,
                           false,
                           AR::TargetBurst};
constexpr Style kFrostStyle{MF::FrostSpell,
                            LC::ElementalGlow,
                            1U,
                            PK::FrostShard,
                            PK::ShimmerGlint,
                            kFrostStart,
                            kFrostEnd,
                            0.72F,
                            3.4F,
                            0.36F,
                            0.04F,
                            0.22F,
                            0.04F,
                            0.88F,
                            LP::Frost,
                            false,
                            false,
                            AR::TargetBurst};
constexpr Style kThunderStyle{MF::ThunderSpell,
                              LC::ElementalGlow,
                              1U,
                              PK::LightningBolt,
                              PK::ArcaneSpark,
                              kThunderStart,
                              kThunderEnd,
                              0.05F,
                              5.4F,
                              0.54F,
                              0.05F,
                              0.16F,
                              0.04F,
                              0.92F,
                              LP::Thunder,
                              false,
                              false,
                              AR::TargetBurst};
constexpr Style kWindStyle{
    MF::WindSpell, LC::SubtleGlint, 1U,           PK::LeafPetal, PK::ShimmerGlint,
    kWindStart,    kWindEnd,        -0.14F,       3.4F,          0.44F,
    0.02F,         0.22F,           0.04F,        0.74F,         LP::Wind,
    false,         false,           AR::AreaSweep};
constexpr Style kScorchStyle{MF::EarthSpell,
                             LC::ElementalGlow,
                             1U,
                             PK::RockDebris,
                             PK::FlameCinder,
                             kScorchStart,
                             kScorchEnd,
                             -0.18F,
                             3.4F,
                             0.44F,
                             0.02F,
                             0.24F,
                             0.04F,
                             0.82F,
                             LP::Fire,
                             false,
                             false,
                             AR::AreaSweep};
constexpr Style kHolyStyle{MF::HolyDivine,
                           LC::ElementalGlow,
                           1U,
                           PK::SacredSigil,
                           PK::HolyMote,
                           kHolyStart,
                           kHolyEnd,
                           -0.28F,
                           3.4F,
                           0.32F,
                           0.02F,
                           0.24F,
                           0.04F,
                           0.86F,
                           LP::Holy,
                           false,
                           false,
                           AR::TargetBurst};
constexpr Style kPsionicStyle{MF::ShadowCurse,
                              LC::SubtleGlint,
                              1U,
                              PK::VoidWisp,
                              PK::ChrysmSparkle,
                              kPsionicStart,
                              kPsionicEnd,
                              -0.16F,
                              3.8F,
                              0.36F,
                              0.02F,
                              0.22F,
                              0.03F,
                              0.80F,
                              LP::Custom,
                              false,
                              false,
                              AR::TargetBurst};
constexpr Style kSummonStyle{MF::SummonUltimate,
                             LC::RadiantUltimate,
                             3U,
                             PK::ShimmerGlint,
                             PK::ShimmerGlint,
                             0xFFFFFFU,
                             0xFFFFFFU,
                             -0.22F,
                             3.2F,
                             0.46F,
                             0.0F,
                             0.38F,
                             0.0F,
                             0.92F,
                             LP::Custom,
                             false,
                             true,
                             AR::RisingColumn};
constexpr Style kDragonBreathStyle{MF::DragonBreath,
                                   LC::ElementalGlow,
                                   1U,
                                   PK::ShimmerGlint,
                                   PK::ShimmerGlint,
                                   0xFFFFFFU,
                                   0xFFFFFFU,
                                   0.0F,
                                   3.4F,
                                   0.46F,
                                   0.02F,
                                   0.24F,
                                   0.04F,
                                   0.88F,
                                   LP::Custom,
                                   true,
                                   false,
                                   AR::OriginToTarget};
constexpr Style kMonsterBreathStyle{MF::MonsterBreath,
                                    LC::NonLuminous,
                                    2U,
                                    PK::VenomBubble,
                                    PK::AuraMote,
                                    0xFFFFFFU,
                                    0xFFFFFFU,
                                    -0.10F,
                                    3.4F,
                                    0.38F,
                                    0.0F,
                                    0.28F,
                                    0.0F,
                                    0.78F,
                                    LP::Custom,
                                    true,
                                    false,
                                    AR::OriginToTarget};
constexpr Style kHealStyle{
    MF::HealHP, LC::SubtleGlint, 1U,       PK::HolyMote, PK::LightBeam, kHealStart,
    kHealEnd,   -0.32F,          3.4F,     0.20F,        0.0F,          0.24F,
    0.02F,      0.78F,           LP::Heal, false,        false,         AR::TargetBurst};
constexpr Style kReviveStyle{MF::ReviveBless,
                             LC::ElementalGlow,
                             1U,
                             PK::HolyMote,
                             PK::LightBeam,
                             kReviveStart,
                             kReviveEnd,
                             -0.36F,
                             3.2F,
                             0.26F,
                             0.0F,
                             0.28F,
                             0.03F,
                             0.86F,
                             LP::Holy,
                             false,
                             false,
                             AR::RisingColumn};
constexpr Style kCleanseStyle{MF::CleansePurify,
                              LC::SubtleGlint,
                              1U,
                              PK::StarGlimmer,
                              PK::LightBeam,
                              kCleanseStart,
                              kCleanseEnd,
                              -0.30F,
                              3.6F,
                              0.22F,
                              0.0F,
                              0.24F,
                              0.0F,
                              0.76F,
                              LP::Heal,
                              false,
                              false,
                              AR::TargetBurst};
constexpr Style kBuffStyle{MF::BuffOffense,
                           LC::SubtleGlint,
                           1U,
                           PK::AuraMote,
                           PK::StarGlimmer,
                           0xFFFFFFU,
                           0xFFFFFFU,
                           -0.24F,
                           3.6F,
                           0.20F,
                           0.0F,
                           0.24F,
                           0.0F,
                           0.68F,
                           LP::Custom,
                           false,
                           false,
                           AR::TargetBurst};
constexpr Style kDebuffStyle{MF::DebuffStat, LC::SubtleGlint, 1U,         PK::StatusSpiral,
                             PK::AuraMote,   0xFFFFFFU,       0xFFFFFFU,  0.34F,
                             3.4F,           0.18F,           0.0F,       0.24F,
                             0.0F,           0.72F,           LP::Custom, false,
                             false,          AR::TargetBurst};
constexpr Style kDrainStyle{MF::DrainLife,
                            LC::SubtleGlint,
                            1U,
                            PK::VoidWisp,
                            PK::ShimmerGlint,
                            kDrainLifeStart,
                            kDrainLifeEnd,
                            -0.06F,
                            3.4F,
                            0.38F,
                            0.0F,
                            0.26F,
                            0.0F,
                            0.78F,
                            LP::Custom,
                            true,
                            false,
                            AR::TargetToOriginDrain};
constexpr Style kAilmentStyle{MF::AilmentInflict,
                              LC::NonLuminous,
                              1U,
                              PK::StatusSpiral,
                              PK::AuraMote,
                              0xFFFFFFU,
                              0xFFFFFFU,
                              -0.08F,
                              3.6F,
                              0.22F,
                              0.0F,
                              0.26F,
                              0.0F,
                              0.72F,
                              LP::Custom,
                              false,
                              false,
                              AR::TargetBurst};
constexpr Style kTrickStyle{MF::TacticalTrick,
                            LC::NonLuminous,
                            1U,
                            PK::ShimmerGlint,
                            PK::AuraMote,
                            kTrickStart,
                            kTrickEnd,
                            -0.10F,
                            4.4F,
                            0.24F,
                            0.0F,
                            0.18F,
                            0.0F,
                            0.66F,
                            LP::Custom,
                            false,
                            false,
                            AR::TargetBurst};

constexpr float kDefaultPhysicalSpeed = 0.40F;
constexpr float kDefaultPhysicalGravity = 0.90F;
constexpr float kDefaultSummonGravity = -0.22F;
constexpr float kDefaultMonsterBreathGravity = -0.10F;

constexpr AbilityVisualProfile MakePlaceholder(std::uint16_t id) noexcept
{
    return Compose(id, kPlaceholderStyle);
}

constexpr AbilityVisualProfile MakePhys(std::uint16_t id, MF fam, std::uint8_t tier,
                                        std::uint32_t c0, std::uint32_t c1,
                                        float speed = kDefaultPhysicalSpeed,
                                        float grav = kDefaultPhysicalGravity, PK p = PK::SlashArc,
                                        PK s = PK::ShimmerGlint) noexcept
{
    Style st = kPhysicalStyle;
    st.family = fam;
    st.tier = tier;
    st.luminance = tier >= kGlintTier ? LC::SubtleGlint : LC::NonLuminous;
    st.primary = (fam == MF::HeavySlam && p == PK::SlashArc) ? PK::ImpactRing : p;
    st.secondary = (fam == MF::HeavySlam && s == PK::ShimmerGlint) ? PK::RockDebris : s;
    st.start_rgb = c0;
    st.end_rgb = c1;
    st.speed = speed;
    st.gravity = grav;
    return Compose(id, st);
}

constexpr AbilityVisualProfile MakeElem(std::uint16_t id, MF fam, LC lum, std::uint8_t tier, PK p,
                                        PK s, std::uint32_t c0, std::uint32_t c1, float grav,
                                        float drag, float speed, float life, LP preset, bool dir,
                                        bool wave, float alpha, AR role = AR::TargetBurst) noexcept
{
    return {id,   fam,   lum,  tier,  p,      s,   c0,   c1,  grav,
            drag, speed, life, alpha, preset, dir, wave, role};
}

constexpr AbilityVisualProfile WithAnchor(AbilityVisualProfile profile, AR role) noexcept
{
    profile.anchor_role = role;
    return profile;
}

constexpr AbilityVisualProfile WithSecondary(AbilityVisualProfile profile, PK secondary) noexcept
{
    profile.secondary_kind = secondary;
    return profile;
}

constexpr AbilityVisualProfile Elemental(std::uint16_t id, std::uint8_t tier, Style st, bool strike,
                                         bool wave) noexcept
{
    st.tier = tier;
    st.directional = strike;
    st.impact_wave = wave;
    if (strike)
    {
        st.family = MF::ElementalStrike;
        st.anchor_role = AR::OriginToTarget;
    }
    return Compose(id, st);
}

constexpr AbilityVisualProfile Fire(std::uint16_t id, std::uint8_t tier, bool strike = false,
                                    bool wave = false) noexcept
{
    return Elemental(id, tier, kFireStyle, strike, wave);
}

constexpr AbilityVisualProfile Frost(std::uint16_t id, std::uint8_t tier,
                                     bool strike = false) noexcept
{
    return Elemental(id, tier, kFrostStyle, strike, tier >= kElementWaveTier);
}

constexpr AbilityVisualProfile Thunder(std::uint16_t id, std::uint8_t tier,
                                       bool strike = false) noexcept
{
    return Elemental(id, tier, kThunderStyle, strike, tier >= kElementWaveTier);
}

constexpr AbilityVisualProfile Wind(std::uint16_t id, std::uint8_t tier,
                                    bool strike = false) noexcept
{
    return Elemental(id, tier, kWindStyle, strike, tier >= kElementWaveTier);
}

constexpr AbilityVisualProfile Psionic(std::uint16_t id, std::uint8_t tier,
                                       bool strike = false) noexcept
{
    return Elemental(id, tier, kPsionicStyle, strike, tier >= kElementWaveTier);
}

constexpr AbilityVisualProfile Holy(std::uint16_t id, std::uint8_t tier, bool strike = false,
                                    bool wave = false) noexcept
{
    Style st = kHolyStyle;
    if (wave)
    {
        st.luminance = LC::RadiantUltimate;
    }
    return Elemental(id, tier, st, strike, wave);
}

constexpr AbilityVisualProfile ScorchWind(std::uint16_t id, std::uint8_t tier) noexcept
{
    Style st = kScorchStyle;
    st.tier = tier;
    st.impact_wave = tier >= kWaveTier;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Summon(std::uint16_t id, std::uint32_t c0, std::uint32_t c1, PK p,
                                      PK s, LP preset, float grav = kDefaultSummonGravity) noexcept
{
    Style st = kSummonStyle;
    st.primary = p;
    st.secondary = s;
    st.start_rgb = c0;
    st.end_rgb = c1;
    st.preset = preset;
    st.gravity = grav;
    return Compose(id, st);
}

constexpr AbilityVisualProfile DragonBreath(std::uint16_t id, LC lum, std::uint8_t tier, PK p, PK s,
                                            std::uint32_t c0, std::uint32_t c1, float grav,
                                            LP preset, bool wave = false) noexcept
{
    Style st = kDragonBreathStyle;
    st.luminance = lum;
    st.tier = tier;
    st.primary = p;
    st.secondary = s;
    st.start_rgb = c0;
    st.end_rgb = c1;
    st.gravity = grav;
    st.preset = preset;
    st.impact_wave = wave;
    return Compose(id, st);
}

constexpr AbilityVisualProfile MonsterBreath(std::uint16_t id, PK p, std::uint32_t c0,
                                             std::uint32_t c1,
                                             float grav = kDefaultMonsterBreathGravity,
                                             PK s = PK::AuraMote) noexcept
{
    Style st = kMonsterBreathStyle;
    st.primary = p;
    st.secondary = s;
    st.start_rgb = c0;
    st.end_rgb = c1;
    st.gravity = grav;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Heal(std::uint16_t id, std::uint8_t tier) noexcept
{
    Style st = kHealStyle;
    st.tier = tier;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Revive(std::uint16_t id, std::uint8_t tier) noexcept
{
    Style st = kReviveStyle;
    st.tier = tier;
    st.impact_wave = tier >= kWaveTier;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Cleanse(std::uint16_t id) noexcept
{
    return Compose(id, kCleanseStyle);
}

constexpr AbilityVisualProfile Buff(std::uint16_t id, MF fam, std::uint8_t tier, std::uint32_t c0,
                                    std::uint32_t c1, LC lum = LC::SubtleGlint) noexcept
{
    Style st = kBuffStyle;
    st.family = fam;
    st.luminance = lum;
    st.tier = tier;
    st.start_rgb = c0;
    st.end_rgb = c1;
    if (fam == MF::WardBarrier)
    {
        st.primary = PK::ShieldHex;
        st.secondary = PK::LightBeam;
        st.luminance = LC::ElementalGlow;
        st.preset = LP::Holy;
    }
    else if (fam == MF::BuffSpeed)
    {
        st.primary = PK::StarGlimmer;
        st.secondary = PK::LeafPetal;
        st.preset = LP::Wind;
    }
    else if (fam == MF::BuffDefense)
    {
        st.primary = PK::ShieldHex;
        st.secondary = PK::LightBeam;
        st.preset = LP::Earth;
    }
    else if (fam == MF::BuffOffense)
    {
        st.primary = PK::Ember;
        st.preset = LP::Fire;
    }
    else if (fam == MF::StanceFocus)
    {
        st.secondary = PK::LightBeam;
    }
    return Compose(id, st);
}

constexpr AbilityVisualProfile Debuff(std::uint16_t id, std::uint32_t c0, std::uint32_t c1) noexcept
{
    Style st = kDebuffStyle;
    st.start_rgb = c0;
    st.end_rgb = c1;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Drain(std::uint16_t id, bool mana) noexcept
{
    Style st = kDrainStyle;
    if (mana)
    {
        st.family = MF::DrainMana;
        st.primary = PK::ArcaneSpark;
        st.start_rgb = kDrainManaStart;
        st.end_rgb = kDrainManaEnd;
    }
    return Compose(id, st);
}

constexpr AbilityVisualProfile Ailment(std::uint16_t id, PK p, std::uint32_t c0,
                                       std::uint32_t c1) noexcept
{
    Style st = kAilmentStyle;
    st.primary = p;
    st.start_rgb = c0;
    st.end_rgb = c1;
    return Compose(id, st);
}

constexpr AbilityVisualProfile Trick(std::uint16_t id) noexcept
{
    return Compose(id, kTrickStyle);
}

using AbilityTable = std::array<AbilityVisualProfile, kMechanicAbilityCount>;

constexpr auto kPhysicalSkillEntries = std::to_array<AbilityVisualProfile>({
    MakePhys(1, MF::HeavySlam, 2U, 0xE8C894U, 0x987444U, 0.36F, 0.75F, PK::DesertSand,
             PK::ShimmerGlint),
    MakePhys(2, MF::PhysicalStrike, 1U, 0xFFE2A2U, 0xC87834U),
    MakePhys(3, MF::PrecisionBlade, 2U, 0xFFF2C8U, 0xFF9844U, 0.48F, 0.90F),
    Thunder(4, 1U, true),
    Fire(5, 1U, true),
    Psionic(6, 1U, true),
    Debuff(7, 0x8A78B8U, 0x4E4278U),
    Ailment(8, PK::AuraMote, 0x7A7488U, 0x3A3446U),
    Ailment(9, PK::AuraMote, 0xA8C868U, 0x5A7432U),
    Debuff(10, 0xB89878U, 0x6E5642U),
    MakePhys(11, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U),
    MakePhys(12, MF::PhysicalStrike, 1U, 0xFFF0C2U, 0xD88A3EU, 0.44F),
    MakePhys(13, MF::PhysicalStrike, 1U, 0xF4E2B8U, 0xB88A56U, 0.38F),
    MakePhys(14, MF::HeavySlam, 1U, 0xF2D498U, 0xA87A40U, 0.44F, 0.85F),
    MakePhys(15, MF::HeavySlam, 2U, 0xFFE09AU, 0xC0762EU, 0.46F, 0.70F),
    MakePhys(16, MF::HeavySlam, 2U, 0xE8F2FFU, 0x8CA8D4U, 0.48F, 0.80F),
    Summon(17, 0xB8F0FFU, 0x8C6CFFU, PK::ChrysmSparkle, PK::StarGlimmer, LP::Thunder, -0.16F),
    Buff(18, MF::BuffOffense, 2U, 0xFFB068U, 0xD85028U),
    Holy(19, 2U, true),
    MakePhys(20, MF::PrecisionBlade, 2U, 0xFF9C7AU, 0xB02C34U, 0.46F, 0.95F),
    MakePhys(21, MF::HeavySlam, 2U, 0xFFD292U, 0xB85228U, 0.44F, 1.05F),
    Psionic(22, 2U, false),
    MakePhys(23, MF::PhysicalStrike, 1U, 0xD8C8B2U, 0x8A765CU, 0.30F),
    Trick(24),
    WithSecondary(Buff(26, MF::StanceFocus, 1U, 0xDCEEFFU, 0x7FA8E0U), PK::StarGlimmer),
    Ailment(27, PK::AuraMote, 0xB8A6E8U, 0x625098U),
    Drain(28, false),
    Wind(29, 1U, true),
    Debuff(30, 0x8E7A56U, 0x4E3E28U),
    Debuff(31, 0x5A5662U, 0x2A2630U),
    Drain(32, false),
    Heal(33, 1U),
    Buff(34, MF::BuffOffense, 1U, 0xFFA45CU, 0xD64E28U),
    Buff(35, MF::BuffDefense, 1U, 0xE6CE88U, 0x9C8446U),
    Trick(36),
    Trick(37),
    Buff(38, MF::BuffOffense, 2U, 0xFF984CU, 0xC83A22U),
    Buff(39, MF::StanceFocus, 1U, 0xFFE49AU, 0xF08430U),
    Buff(40, MF::BuffMind, 1U, 0x98DCFFU, 0x5C7CE8U),
    Buff(41, MF::StanceFocus, 1U, 0xFF7A52U, 0xB02820U),
    WithSecondary(Buff(42, MF::StanceFocus, 1U, 0xDCEEFFU, 0x86B4F0U), PK::StarGlimmer),
    Buff(43, MF::WardBarrier, 2U, 0xFFF2C8U, 0xA8E0FFU, LC::ElementalGlow),
    Ailment(44, PK::AuraMote, 0x9060A8U, 0x402050U),
    MakePhys(45, MF::PhysicalStrike, 1U, 0xE8E2D0U, 0xA49880U, 0.46F, 0.65F),
});

constexpr auto kFieldSkillEntries = std::to_array<AbilityVisualProfile>({
    DragonBreath(46, LC::ElementalGlow, 1U, PK::FlameCinder, PK::Ember, 0xFFD474U, 0xE44218U,
                 -0.26F, LP::Fire),
    DragonBreath(47, LC::ElementalGlow, 1U, PK::FrostShard, PK::ShimmerGlint, 0xD8F4FFU, 0x389CF0U,
                 0.56F, LP::Frost),
    MonsterBreath(48, PK::SoundWave, 0xC4B4E8U, 0x6C5C9EU, -0.14F, PK::ImpactRing),
    Frost(49, 1U, true),
    Ailment(50, PK::LeafPetal, 0xD8C668U, 0x8A9848U),
    MonsterBreath(51, PK::VenomBubble, 0x98C054U, 0x4E682EU, 0.08F, PK::AuraMote),
    Ailment(52, PK::StatusSpiral, 0xEEDFA8U, 0xA8925EU),
    Fire(53, 2U, true, false),
    Ailment(54, PK::StatusSpiral, 0xC49AB8U, 0x70486CU),
    MakeElem(55, MF::DarkFlame, LC::ElementalGlow, 2U, PK::FlameCinder, PK::VoidWisp, 0xC86BFFU,
             0xE02848U, -0.30F, 3.4F, 0.38F, 0.30F, LP::Fire, false, false, 0.88F, AR::TargetBurst),
    Summon(56, 0xFF8C74U, 0x7A2044U, PK::FlameCinder, PK::ChrysmSparkle, LP::Fire, -0.26F),
    MakeElem(57, MF::ShadowCurse, LC::SubtleGlint, 2U, PK::VoidWisp, PK::ChrysmSparkle, 0xD8C4E0U,
             0x5E4074U, -0.18F, 3.4F, 0.34F, 0.28F, LP::Custom, false, false, 0.76F,
             AR::TargetBurst),
    MakeElem(58, MF::DispelSanctuary, LC::SubtleGlint, 2U, PK::SacredSigil, PK::LightBeam,
             0xF4F8FFU, 0xA8C8E8U, -0.22F, 3.4F, 0.26F, 0.30F, LP::Holy, false, false, 0.76F,
             AR::AreaSweep),
    Wind(59, 2U),
    Trick(60),
    Trick(61),
    Buff(62, MF::BuffSpeed, 2U, 0xA4FFD2U, 0x4CC8A8U),
    Ailment(63, PK::StatusSpiral, 0x9E84B8U, 0x382848U),
    MakeElem(64, MF::WeretigerTransform, LC::ElementalGlow, 2U, PK::ClawRend, PK::Ember, 0xFFC05AU,
             0xC83A20U, -0.26F, 3.4F, 0.42F, 0.34F, LP::Fire, false, true, 0.86F, AR::SelfOrigin),
    Trick(65),
    MakeElem(66, MF::WaterTidal, LC::SubtleGlint, 3U, PK::WaterDroplet, PK::RainSplash, 0xA8EAFFU,
             0x2A78C8U, 0.52F, 3.2F, 0.44F, 0.36F, LP::Frost, false, false, 0.76F, AR::AreaSweep),
    Frost(67, 1U, false),
    Trick(68),
    Trick(69),
});

constexpr auto kCoreSpellEntries = std::to_array<AbilityVisualProfile>({
    Heal(70, 1U),
    Heal(71, 2U),
    Heal(72, 3U),
    Heal(73, 2U),
    Heal(74, 3U),
    Cleanse(75),
    Revive(76, 2U),
    Revive(77, 3U),
    Drain(78, true),
    Drain(79, false),
    MonsterBreath(81, PK::VenomBubble, 0x9AA852U, 0x4E5A28U, 0.14F, PK::AuraMote),
    Buff(82, MF::BuffDefense, 1U, 0xE6D088U, 0xA08242U),
    Buff(83, MF::WardBarrier, 1U, 0xA8E2FFU, 0x5C98E8U),
    Buff(84, MF::BuffSpeed, 1U, 0xA6FFD4U, 0x4CC89EU),
    Buff(85, MF::BuffOffense, 1U, 0xFFB068U, 0xE05028U),
    Buff(86, MF::WardBarrier, 1U, 0xC8F0FFU, 0x7AACEEU),
    Ailment(87, PK::AuraMote, 0x929AB8U, 0x4A5268U),
    Debuff(88, 0x7CA2B8U, 0x3E586EU),
    Debuff(89, 0xB89476U, 0x6A4E38U),
    Debuff(90, 0x94A0B4U, 0x4E586CU),
    Fire(91, 1U),
    Fire(92, 2U),
    WithAnchor(Fire(93, 3U, false, true), AR::RisingColumn),
    Frost(94, 1U),
    Frost(95, 2U),
    WithAnchor(Frost(96, 3U), AR::FallingBarrage),
    MakeElem(97, MF::ThunderSpell, LC::ElementalGlow, 1U, PK::LightningBolt, PK::ArcaneSpark,
             kThunderStart, kThunderEnd, 0.05F, 5.4F, 0.58F, 0.16F, LP::Thunder, false, false,
             0.92F, AR::TargetBurst),
    MakeElem(98, MF::ThunderSpell, LC::ElementalGlow, 2U, PK::LightningBolt, PK::ArcaneSpark,
             kThunderStart, kThunderEnd, 0.10F, 5.0F, 0.62F, 0.20F, LP::Thunder, false, true, 0.92F,
             AR::FallingBarrage),
    MakeElem(99, MF::SummonUltimate, LC::RadiantUltimate, 3U, PK::LightningBolt, PK::LightBeam,
             0xFFF2A0U, 0x4880FFU, 0.12F, 4.2F, 0.54F, 0.34F, LP::Thunder, false, true, 0.92F,
             AR::FallingBarrage),
    Wind(100, 1U),
    Wind(101, 2U),
    MakeElem(102, MF::EarthSpell, LC::SubtleGlint, 2U, PK::RockDebris, PK::DesertSand, kEarthStart,
             kEarthEnd, 0.85F, 3.4F, 0.42F, 0.32F, LP::Earth, false, true, 0.72F, AR::RisingColumn),
    ScorchWind(103, 2U),
    ScorchWind(104, 3U),
    Summon(105, 0xFFF8D8U, 0x98F0C4U, PK::SacredSigil, PK::LightBeam, LP::Holy, -0.32F),
    MakeElem(106, MF::ShadowCurse, LC::SubtleGlint, 2U, PK::VoidWisp, PK::ChrysmSparkle, 0x9882B2U,
             0x322244U, 0.32F, 3.4F, 0.26F, 0.30F, LP::Custom, false, false, 0.74F,
             AR::TargetBurst),
    Ailment(107, PK::AuraMote, 0xB8B0E8U, 0x5E5898U),
    Ailment(108, PK::ChrysmSparkle, 0xE6A2D4U, 0x8A4E94U),
    Drain(109, true),
    Summon(110, 0xFFE680U, 0xD83820U, PK::FlameCinder, PK::LightBeam, LP::Fire, -0.24F),
    Fire(114, 1U, true),
    Cleanse(115),
    MakePhys(116, MF::HeavySlam, 2U, 0xFFE6A0U, 0xC8682CU, 0.46F, 0.85F),
    Heal(117, 1U),
    MakeElem(118, MF::FireSpell, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFD06EU,
             0xC83014U, 0.72F, 3.4F, 0.42F, 0.28F, LP::Fire, false, false, 0.88F, AR::TargetBurst),
    MakePhys(119, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U),
});

constexpr auto kDragonBossEntries = std::to_array<AbilityVisualProfile>({
    DragonBreath(120, LC::ElementalGlow, 1U, PK::FlameCinder, PK::Ember, 0xFFD87CU, 0xE85020U,
                 -0.24F, LP::Fire),
    DragonBreath(121, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFE088U, 0xE84418U,
                 -0.28F, LP::Fire),
    DragonBreath(122, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFD474U, 0xDC3814U,
                 -0.32F, LP::Fire),
    DragonBreath(123, LC::ElementalGlow, 2U, PK::FrostShard, PK::ShimmerGlint, 0xDCF8FFU, 0x389CF0U,
                 0.60F, LP::Frost),
    DragonBreath(124, LC::ElementalGlow, 2U, PK::ArcaneSpark, PK::ShimmerGlint, 0xFFF2A8U,
                 0x4A88FFU, 0.05F, LP::Thunder),
    DragonBreath(125, LC::RadiantUltimate, 3U, PK::HolyMote, PK::ShimmerGlint, 0xFFF8D0U, 0x8CF2B8U,
                 -0.28F, LP::Holy, true),
    MonsterBreath(126, PK::VoidWisp, 0xFF61EAU, 0x63185AU, -0.06F, PK::ChrysmSparkle),
    MakePhys(128, MF::PhysicalStrike, 1U, 0xF0D8B2U, 0xB0804CU, kDefaultPhysicalSpeed,
             kDefaultPhysicalGravity, PK::ClawRend, PK::ShimmerGlint),
    // Holocaust's beam is white at the center and 12:6:15 at the rim.
    // Venom uses the pink cloud atlas, distinct from green Venom Breath.
    MakeElem(129, MF::SummonUltimate, LC::RadiantUltimate, 3U, PK::ChrysmSparkle, PK::ArcaneSpark,
             0xCC66FFU, 0xFFFFFFU, -0.30F, 3.4F, 0.44F, 0.32F, LP::Custom, true, true, 0.84F,
             AR::OriginToTarget),
    Ailment(130, PK::VenomBubble, 0xFF99F0U, 0xA83086U),
    DragonBreath(131, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::SacredSigil, 0xFFF6C0U,
                 0xE85828U, -0.24F, LP::Dragon, true),
    MonsterBreath(132, PK::SoundWave, 0xFF604CU, 0x9C1838U, 0.04F, PK::ImpactRing),
    Fire(133, 1U, true),
    Frost(134, 1U, true),
    Thunder(135, 1U, true),
    Holy(136, 1U, true),
    Fire(137, 2U, false, true),
    MakeElem(138, MF::ElementalStrike, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFE08AU,
             0xC85424U, 0.12F, 3.6F, 0.52F, 0.30F, LP::Fire, true, true, 0.88F, AR::OriginToTarget),
    MakeElem(139, MF::ElementalStrike, LC::SubtleGlint, 1U, PK::ArcaneSpark, PK::ShimmerGlint,
             0xFFE888U, 0x88A0E8U, 0.08F, 4.4F, 0.42F, 0.24F, LP::Custom, true, false, 0.80F,
             AR::OriginToTarget),
    MakePhys(140, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U),
    MakePhys(141, MF::PhysicalStrike, 1U, 0xFFF0C2U, 0xD88A3EU, 0.44F),
    Drain(142, true),
    Thunder(143, 2U),
    Fire(144, 2U),
});

constexpr auto kLateSkillEntries = std::to_array<AbilityVisualProfile>({
    MakeElem(149, MF::VulnCurse, LC::NonLuminous, 1U, PK::RainSplash, PK::FrostShard, 0x8EC8F0U,
             0x3E6898U, 0.62F, 3.4F, 0.24F, 0.28F, LP::Custom, false, false, 0.68F,
             AR::TargetBurst),
    MakeElem(150, MF::ElementalStrike, LC::ElementalGlow, 2U, PK::ArcaneSpark, PK::FlameCinder,
             0xFFD8A0U, 0x4CA8FFU, 0.0F, 4.2F, 0.50F, 0.26F, LP::Thunder, true, false, 0.86F,
             AR::OriginToTarget),
    MakeElem(151, MF::DragonTransform, LC::RadiantUltimate, 3U, PK::ChrysmSparkle, PK::HolyMote,
             0xFFF0B4U, 0x62C8FFU, -0.26F, 3.2F, 0.46F, 0.38F, LP::Dragon, false, true, 0.90F,
             AR::SelfOrigin),
    Heal(152, 1U),
    Buff(153, MF::WardBarrier, 2U, 0xE8F6FFU, 0x80C6FFU, LC::ElementalGlow),
    MakePhys(154, MF::HeavySlam, 1U, 0xF0D298U, 0xA8763CU, 0.40F, 0.95F),
    Fire(155, 1U),
    Holy(156, 1U, true),
    Holy(157, 2U, true),
    Trick(158),
    MakeElem(159, MF::VulnCurse, LC::NonLuminous, 1U, PK::AuraMote, PK::ChrysmSparkle, 0x9078B8U,
             0x3E2E58U, 0.24F, 3.4F, 0.16F, 0.28F, LP::Custom, false, false, 0.64F,
             AR::TargetBurst),
    MakePhys(160, MF::HeavySlam, 1U, 0xE8D8B0U, 0x9C8656U, 0.42F, 1.05F),
    MakePhys(161, MF::PrecisionBlade, 2U, 0xFFF2C8U, 0xFF9844U, 0.48F, 0.85F),
    MakeElem(162, MF::RestoreAP, LC::SubtleGlint, 1U, PK::ArcaneSpark, PK::AuraMote, 0xA8E8FFU,
             0x5288F0U, -0.26F, 3.4F, 0.22F, 0.28F, LP::Custom, true, false, 0.76F,
             AR::OriginToTarget),
    Buff(163, MF::StanceFocus, 1U, 0xA8ECFFU, 0x568CE8U),
    MakePhys(164, MF::PhysicalStrike, 1U, 0xE8D8B8U, 0x9A8664U),
    MakePhys(165, MF::PhysicalStrike, 1U, 0xF2DCB8U, 0xB48A58U),
    Buff(166, MF::StanceFocus, 1U, 0xE6D8FFU, 0x8A78D8U),
    MakePhys(167, MF::PhysicalStrike, 2U, 0xFFD298U, 0xC84E2CU),
    Heal(168, 2U),
    Summon(169, 0xFFF6C8U, 0x74F2B0U, PK::HolyMote, PK::AuraMote, LP::Holy, -0.34F),
    MakePhys(170, MF::PhysicalStrike, 2U, 0xFFE298U, 0xD04628U),
    MakePhys(171, MF::PrecisionBlade, 2U, 0xD8ECFFU, 0x6C98E8U, 0.50F, 0.72F),
    Psionic(172, 1U, false),
    Debuff(173, 0xB0886CU, 0x5C4234U),
});

constexpr auto kUltimateEntries = std::to_array<AbilityVisualProfile>({
    Trick(216),
    MakeElem(217, MF::DragonTransform, LC::SubtleGlint, 1U, PK::AuraMote, PK::ShimmerGlint,
             0xD8E8FFU, 0x7FA6D8U, -0.18F, 3.6F, 0.24F, 0.28F, LP::Custom, false, false, 0.70F,
             AR::SelfOrigin),
    DragonBreath(218, LC::ElementalGlow, 2U, PK::HolyMote, PK::ChrysmSparkle, 0xFFF9B0U, 0xF58A18U,
                 -0.22F, LP::Holy),
    DragonBreath(219, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::Ember, 0xFFCE6CU, 0xD82C18U,
                 -0.26F, LP::Fire, true),
    DragonBreath(220, LC::ElementalGlow, 3U, PK::DesertSand, PK::Ember, 0xF0C878U, 0xB0682CU, 0.56F,
                 LP::Earth, true),
    DragonBreath(221, LC::RadiantUltimate, 3U, PK::DesertSand, PK::RockDebris, 0xF0C878U, 0xB0682CU,
                 0.56F, LP::Earth, true),
    MakeElem(222, MF::FireSpell, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::Ember, 0xFFE07AU,
             0xDC2C14U, 0.55F, 3.2F, 0.52F, 0.38F, LP::Fire, false, true, 0.92F, AR::RisingColumn),
    Wind(223, 3U),
    Wind(224, 3U),
    Ailment(225, PK::LeafPetal, 0xFF9AC8U, 0xA84880U),
    MakeElem(226, MF::SummonUltimate, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::LightBeam,
             0xFFF098U, 0xDC3818U, 0.65F, 3.2F, 0.52F, 0.40F, LP::Fire, false, true, 0.92F,
             AR::FallingBarrage),
});

struct MirrorRange
{
    std::uint16_t first;
    std::uint16_t last;
    std::uint16_t offset;
};

struct MirrorPair
{
    std::uint16_t dest;
    std::uint16_t source;
};

constexpr std::array<MirrorRange, 2> kSkillMirrorRanges = {
    {{174U, 183U, 104U}, {184U, 212U, 102U}}};
constexpr std::array<MirrorPair, 2> kSkillMirrorPairs = {{{215U, 115U}, {227U, 226U}}};

constexpr void Place(AbilityTable& table, const auto& entries) noexcept
{
    for (const AbilityVisualProfile& entry : entries)
    {
        table[entry.ability_id] = entry;
    }
}

constexpr void Mirror(AbilityTable& table, std::uint16_t dest, std::uint16_t source) noexcept
{
    table[dest] = table[source];
    table[dest].ability_id = dest;
}

constexpr AbilityTable BuildAbilityTable() noexcept
{
    AbilityTable t{};
    for (std::size_t i = 0; i < t.size(); ++i)
    {
        t[i] = MakePlaceholder(static_cast<std::uint16_t>(i));
    }
    Place(t, kPhysicalSkillEntries);
    Place(t, kFieldSkillEntries);
    Place(t, kCoreSpellEntries);
    Place(t, kDragonBossEntries);
    Place(t, kLateSkillEntries);
    Place(t, kUltimateEntries);
    for (const MirrorRange& range : kSkillMirrorRanges)
    {
        for (std::uint16_t skill = range.first; skill <= range.last; ++skill)
        {
            Mirror(t, skill, static_cast<std::uint16_t>(skill - range.offset));
        }
    }
    for (const MirrorPair& pair : kSkillMirrorPairs)
    {
        Mirror(t, pair.dest, pair.source);
    }
    return t;
}

constexpr std::array<AbilityVisualProfile, kMechanicAbilityCount> kAbilityProfiles =
    BuildAbilityTable();

constexpr std::array<GeneVisualProfile, kMechanicGeneCount> kGeneProfiles = {{
    {0U, LC::ElementalGlow, PK::FlameCinder, 0xFFE07AU, 0xE84418U}, // Flame
    {1U, LC::ElementalGlow, PK::FrostShard, 0xDCF8FFU, 0x389CF0U}, // Frost
    {2U, LC::ElementalGlow, PK::ArcaneSpark, 0xFFF2A8U, 0x4A88FFU}, // Thunder
    {3U, LC::NonLuminous, PK::AuraMote, 0x8E78C0U, 0x3A2C5CU}, // Shadow
    {4U, LC::ElementalGlow, PK::HolyMote, 0xFFF8D0U, 0x8CF2B8U}, // Radiance
    {5U, LC::SubtleGlint, PK::ShimmerGlint, 0xFFD288U, 0xD8682CU}, // Force
    {6U, LC::SubtleGlint, PK::AuraMote, 0xA8E0FFU, 0x5C98E0U}, // Defender
    {7U, LC::SubtleGlint, PK::ChrysmSparkle, 0xD8B0FFU, 0x6280E8U}, // Eldritch
    {8U, LC::ElementalGlow, PK::HolyMote, 0xFFEFA0U, 0x74F2B8U}, // Miracle
    {9U, LC::NonLuminous, PK::AuraMote, 0x98B854U, 0x526830U}, // Gross
    {10U, LC::NonLuminous, PK::LeafPetal, 0xB8D87AU, 0x688844U}, // Thorn
    {11U, LC::SubtleGlint, PK::ChrysmSparkle, 0xE8C8FFU, 0x6EA4E8U}, // Reverse
    {12U, LC::NonLuminous, PK::AuraMote, 0xC898E8U, 0x6A4888U}, // Mutant
    {13U, LC::SubtleGlint, PK::ChrysmSparkle, 0xC8F0FFU, 0x9A78E8U}, // Unknown
    {14U, LC::ElementalGlow, PK::ChrysmSparkle, 0xFFF0C0U, 0x74B8FFU}, // Trance
    {15U, LC::NonLuminous, PK::DesertSand, 0xC8A888U, 0x6C5642U}, // Failure
    {16U, LC::ElementalGlow, PK::AuraMote, 0x98F4D8U, 0x6C98FFU}, // Fusion
    {17U, LC::RadiantUltimate, PK::HolyMote, 0xFFF8D8U, 0xFF9C5AU}, // Infinity
}};

constexpr DragonFormVisualProfile MakeDragonForm(std::uint8_t id, LC lum, PK p, PK s, float grav,
                                                 float em, std::uint32_t cad) noexcept
{
    const platform::gfx::PigmentPair pigment = platform::gfx::ResolveDragonFormPigment(id);
    return {id, lum, p, s, pigment.start_rgb, pigment.end_rgb, grav, em, cad};
}

constexpr std::array<DragonFormVisualProfile, kMechanicDragonFormCount> kDragonFormProfiles = {{
    MakeDragonForm(0U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.14F, 0.28F, 98U),
    MakeDragonForm(1U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.18F, 0.24F, 94U),
    MakeDragonForm(2U, LC::SubtleGlint, PK::ShimmerGlint, PK::StarGlimmer, -0.14F, 0.24F, 92U),
    MakeDragonForm(3U, LC::SubtleGlint, PK::DesertSand, PK::AuraMote, -0.10F, 0.20F, 102U),
    MakeDragonForm(4U, LC::ElementalGlow, PK::HolyMote, PK::LightBeam, -0.22F, 0.42F, 82U),
    MakeDragonForm(5U, LC::ElementalGlow, PK::FlameCinder, PK::StarGlimmer, -0.18F, 0.38F, 86U),
    MakeDragonForm(6U, LC::ElementalGlow, PK::FlameCinder, PK::Ember, -0.26F, 0.40F, 84U),
    MakeDragonForm(7U, LC::SubtleGlint, PK::AuraMote, PK::DesertSand, -0.16F, 0.22F, 94U),
    MakeDragonForm(8U, LC::ElementalGlow, PK::FlameCinder, PK::LightBeam, -0.24F, 0.32F, 78U),
    MakeDragonForm(9U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.16F, 0.22F, 104U),
    MakeDragonForm(10U, LC::SubtleGlint, PK::ChrysmSparkle, PK::AuraMote, -0.16F, 0.34F, 90U),
    MakeDragonForm(11U, LC::NonLuminous, PK::AuraMote, PK::StarGlimmer, -0.12F, 0.0F, 92U),
    MakeDragonForm(12U, LC::SubtleGlint, PK::ShimmerGlint, PK::StarGlimmer, -0.14F, 0.32F, 90U),
    MakeDragonForm(13U, LC::SubtleGlint, PK::DesertSand, PK::HolyMote, -0.10F, 0.28F, 102U),
    MakeDragonForm(14U, LC::SubtleGlint, PK::ChrysmSparkle, PK::LeafPetal, -0.18F, 0.26F, 98U),
    MakeDragonForm(15U, LC::SubtleGlint, PK::AuraMote, PK::ChrysmSparkle, -0.16F, 0.30F, 92U),
    MakeDragonForm(16U, LC::SubtleGlint, PK::AuraMote, PK::ChrysmSparkle, -0.16F, 0.30F, 92U),
    MakeDragonForm(17U, LC::SubtleGlint, PK::StarGlimmer, PK::AuraMote, -0.16F, 0.22F, 92U),
    MakeDragonForm(18U, LC::SubtleGlint, PK::FlameCinder, PK::AuraMote, -0.18F, 0.32F, 90U),
    MakeDragonForm(19U, LC::SubtleGlint, PK::ArcaneSpark, PK::AuraMote, -0.16F, 0.32F, 90U),
    MakeDragonForm(20U, LC::SubtleGlint, PK::ChrysmSparkle, PK::ArcaneSpark, -0.16F, 0.32F, 90U),
    MakeDragonForm(21U, LC::SubtleGlint, PK::HolyMote, PK::AuraMote, -0.16F, 0.30F, 92U),
    MakeDragonForm(22U, LC::SubtleGlint, PK::LeafPetal, PK::HolyMote, -0.16F, 0.28F, 94U),
    MakeDragonForm(23U, LC::SubtleGlint, PK::FrostShard, PK::AuraMote, -0.12F, 0.30F, 92U),
    MakeDragonForm(24U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.14F, 0.28F, 96U),
    MakeDragonForm(25U, LC::ElementalGlow, PK::StarGlimmer, PK::ShimmerGlint, -0.22F, 0.28F, 82U),
}};

constexpr std::array<SustainedStatusVisualProfile,
                     static_cast<std::size_t>(SustainedStatusKind::Count)>
    kStatusProfiles = {{
        {SustainedStatusKind::Poison, LC::NonLuminous, PK::VenomBubble, 0x9BC44EU, 0x4E6828U,
         -0.10F, 0.035F, 0.64F, 0.68F, 0.0F, 96U},
        {SustainedStatusKind::Sleep, LC::NonLuminous, PK::AuraMote, 0xC4B8F0U, 0x6E64A8U, -0.16F,
         0.04F, 0.64F, 0.42F, 0.0F, 108U},
        {SustainedStatusKind::Paralysis, LC::NonLuminous, PK::ArcaneSpark, 0xFFE87AU, 0xB89A3CU,
         0.02F, 0.08F, 0.45F, 0.46F, 0.0F, 88U},
        {SustainedStatusKind::Confuse, LC::NonLuminous, PK::StatusSpiral, 0xE8A8D8U, 0x8C5898U,
         -0.10F, 0.07F, 0.54F, 0.42F, 0.0F, 94U},
        {SustainedStatusKind::Blind, LC::NonLuminous, PK::VoidWisp, 0x7A7488U, 0x3A3446U, 0.08F,
         0.04F, 0.58F, 0.38F, 0.0F, 110U},
        {SustainedStatusKind::Silence, LC::NonLuminous, PK::ShieldHex, 0x98A2B8U, 0x525C72U, -0.06F,
         0.04F, 0.56F, 0.38F, 0.0F, 110U},
        {SustainedStatusKind::Egg, LC::NonLuminous, PK::ShimmerGlint, 0xF0E4B8U, 0xB8A472U, -0.08F,
         0.05F, 0.52F, 0.40F, 0.0F, 112U},
        {SustainedStatusKind::WardBarrier, LC::SubtleGlint, PK::StarGlimmer, 0xB0E6FFU, 0x6CA4F0U,
         -0.12F, 0.04F, 0.62F, 0.46F, 0.24F, 92U},
        {SustainedStatusKind::StanceFocus, LC::SubtleGlint, PK::LightBeam, 0xFFE49AU, 0xF08C34U,
         -0.18F, 0.05F, 0.54F, 0.34F, 0.28F, 86U},
        {SustainedStatusKind::BuffOffense, LC::SubtleGlint, PK::StarGlimmer, 0xFFB878U, 0xD8783CU,
         -0.16F, 0.04F, 0.52F, 0.32F, 0.16F, 98U},
        {SustainedStatusKind::BuffDefense, LC::SubtleGlint, PK::ShieldHex, 0xE8D28CU, 0xA48844U,
         -0.12F, 0.04F, 0.58F, 0.42F, 0.18F, 102U},
        {SustainedStatusKind::BuffSpeed, LC::SubtleGlint, PK::StarGlimmer, 0xA6FFD4U, 0x4CC89EU,
         -0.16F, 0.08F, 0.46F, 0.42F, 0.18F, 90U},
        {SustainedStatusKind::BuffMind, LC::SubtleGlint, PK::StarGlimmer, 0x9CE0FFU, 0x6280E8U,
         -0.16F, 0.04F, 0.56F, 0.42F, 0.20F, 100U},
        {SustainedStatusKind::DebuffStat, LC::NonLuminous, PK::StatusSpiral, 0x9A8C98U, 0x524658U,
         0.20F, 0.04F, 0.56F, 0.38F, 0.0F, 108U},
        {SustainedStatusKind::VulnFireDouse, LC::NonLuminous, PK::RainSplash, 0x8EC8F0U, 0x4A6E96U,
         0.22F, 0.04F, 0.48F, 0.40F, 0.0F, 104U},
        {SustainedStatusKind::VulnHolyGloom, LC::NonLuminous, PK::VoidWisp, 0x9078B8U, 0x3E2E58U,
         0.16F, 0.04F, 0.58F, 0.40F, 0.0F, 104U},
        {SustainedStatusKind::Petrified, LC::NonLuminous, PK::RockDebris, 0xB8B4ACU, 0x5E5A54U,
         0.18F, 0.03F, 0.56F, 0.42F, 0.0F, 106U},
    }};

std::array<AbilityVisualProfile, kMechanicAbilityCount> s_ability_profiles = kAbilityProfiles;
std::array<GeneVisualProfile, kMechanicGeneCount> s_gene_profiles = kGeneProfiles;
std::array<DragonFormVisualProfile, kMechanicDragonFormCount> s_dragon_form_profiles =
    kDragonFormProfiles;
std::array<SustainedStatusVisualProfile, static_cast<std::size_t>(SustainedStatusKind::Count)>
    s_status_profiles = kStatusProfiles;

template <typename Enum, std::size_t N>
[[nodiscard]] std::optional<Enum>
ParseEnumName(std::string_view name,
              const std::array<std::pair<std::string_view, Enum>, N>& table) noexcept
{
    for (const auto& [key, val] : table)
    {
        if (key == name)
        {
            return val;
        }
    }
    return std::nullopt;
}

constexpr auto kFamilyNames = std::to_array<std::pair<std::string_view, MF>>({
    {"placeholder", MF::Placeholder},
    {"physical_strike", MF::PhysicalStrike},
    {"heavy_slam", MF::HeavySlam},
    {"precision_blade", MF::PrecisionBlade},
    {"elemental_strike", MF::ElementalStrike},
    {"fire_spell", MF::FireSpell},
    {"frost_spell", MF::FrostSpell},
    {"thunder_spell", MF::ThunderSpell},
    {"wind_spell", MF::WindSpell},
    {"earth_spell", MF::EarthSpell},
    {"water_tidal", MF::WaterTidal},
    {"dark_flame", MF::DarkFlame},
    {"shadow_curse", MF::ShadowCurse},
    {"holy_divine", MF::HolyDivine},
    {"summon_ultimate", MF::SummonUltimate},
    {"dragon_breath", MF::DragonBreath},
    {"monster_breath", MF::MonsterBreath},
    {"heal_hp", MF::HealHP},
    {"restore_ap", MF::RestoreAP},
    {"cleanse_purify", MF::CleansePurify},
    {"revive_bless", MF::ReviveBless},
    {"buff_offense", MF::BuffOffense},
    {"buff_defense", MF::BuffDefense},
    {"buff_speed", MF::BuffSpeed},
    {"buff_mind", MF::BuffMind},
    {"ward_barrier", MF::WardBarrier},
    {"stance_focus", MF::StanceFocus},
    {"dispel_sanctuary", MF::DispelSanctuary},
    {"debuff_stat", MF::DebuffStat},
    {"vuln_curse", MF::VulnCurse},
    {"drain_life", MF::DrainLife},
    {"drain_mana", MF::DrainMana},
    {"ailment_inflict", MF::AilmentInflict},
    {"tactical_trick", MF::TacticalTrick},
    {"dragon_transform", MF::DragonTransform},
    {"weretiger_transform", MF::WeretigerTransform},
});

constexpr auto kLuminanceNames = std::to_array<std::pair<std::string_view, LC>>({
    {"non_luminous", LC::NonLuminous},
    {"subtle_glint", LC::SubtleGlint},
    {"elemental_glow", LC::ElementalGlow},
    {"radiant_ultimate", LC::RadiantUltimate},
});

constexpr auto kParticleNames = std::to_array<std::pair<std::string_view, PK>>({
    {"rain", PK::Rain},
    {"rain_splash", PK::RainSplash},
    {"snow", PK::Snow},
    {"firefly", PK::Firefly},
    {"ember", PK::Ember},
    {"desert_sand", PK::DesertSand},
    {"chrysm_sparkle", PK::ChrysmSparkle},
    {"leaf_petal", PK::LeafPetal},
    {"flame_cinder", PK::FlameCinder},
    {"frost_shard", PK::FrostShard},
    {"arcane_spark", PK::ArcaneSpark},
    {"holy_mote", PK::HolyMote},
    {"aura_mote", PK::AuraMote},
    {"shimmer_glint", PK::ShimmerGlint},
    {"light_beam", PK::LightBeam},
    {"star_glimmer", PK::StarGlimmer},
    {"slash_arc", PK::SlashArc},
    {"impact_ring", PK::ImpactRing},
    {"claw_rend", PK::ClawRend},
    {"lightning_bolt", PK::LightningBolt},
    {"venom_bubble", PK::VenomBubble},
    {"void_wisp", PK::VoidWisp},
    {"rock_debris", PK::RockDebris},
    {"water_droplet", PK::WaterDroplet},
    {"sacred_sigil", PK::SacredSigil},
    {"status_spiral", PK::StatusSpiral},
    {"sound_wave", PK::SoundWave},
    {"shield_hex", PK::ShieldHex},
});

constexpr auto kImpulseNames = std::to_array<std::pair<std::string_view, LP>>({
    {"custom", LP::Custom},
    {"fire", LP::Fire},
    {"thunder", LP::Thunder},
    {"frost", LP::Frost},
    {"holy", LP::Holy},
    {"earth", LP::Earth},
    {"dragon", LP::Dragon},
    {"wind", LP::Wind},
    {"heal", LP::Heal},
});

constexpr auto kAnchorRoleNames = std::to_array<std::pair<std::string_view, AR>>({
    {"target_burst", AR::TargetBurst},
    {"origin_to_target", AR::OriginToTarget},
    {"target_to_origin_drain", AR::TargetToOriginDrain},
    {"self_origin", AR::SelfOrigin},
    {"rising_column", AR::RisingColumn},
    {"falling_barrage", AR::FallingBarrage},
    {"area_sweep", AR::AreaSweep},
});

constexpr auto kStatusNames = std::to_array<std::pair<std::string_view, SustainedStatusKind>>({
    {"poison", SustainedStatusKind::Poison},
    {"sleep", SustainedStatusKind::Sleep},
    {"paralysis", SustainedStatusKind::Paralysis},
    {"confuse", SustainedStatusKind::Confuse},
    {"blind", SustainedStatusKind::Blind},
    {"silence", SustainedStatusKind::Silence},
    {"egg", SustainedStatusKind::Egg},
    {"ward_barrier", SustainedStatusKind::WardBarrier},
    {"stance_focus", SustainedStatusKind::StanceFocus},
    {"buff_offense", SustainedStatusKind::BuffOffense},
    {"buff_defense", SustainedStatusKind::BuffDefense},
    {"buff_speed", SustainedStatusKind::BuffSpeed},
    {"buff_mind", SustainedStatusKind::BuffMind},
    {"debuff_stat", SustainedStatusKind::DebuffStat},
    {"vuln_fire_douse", SustainedStatusKind::VulnFireDouse},
    {"vuln_holy_gloom", SustainedStatusKind::VulnHolyGloom},
    {"petrified", SustainedStatusKind::Petrified},
});

template <typename Enum, std::size_t N>
void ReadEnum(const toml::table& tbl, std::string_view key,
              const std::array<std::pair<std::string_view, Enum>, N>& names, Enum& out) noexcept
{
    if (const auto str = tbl[key].value<std::string_view>())
    {
        if (const auto parsed = ParseEnumName(*str, names))
        {
            out = *parsed;
        }
    }
}

constexpr std::int64_t kMaxRgbValue = 0xFFFFFF;

void ReadRgb(const toml::table& tbl, std::string_view key, std::uint32_t& out) noexcept
{
    if (const auto val = tbl[key].value<std::int64_t>(); val && *val >= 0 && *val <= kMaxRgbValue)
    {
        out = static_cast<std::uint32_t>(*val);
    }
}

void ReadFloat(const toml::table& tbl, std::string_view key, float& out) noexcept
{
    if (const auto val = tbl[key].value<double>())
    {
        out = static_cast<float>(*val);
    }
}

void ReadU32(const toml::table& tbl, std::string_view key, std::uint32_t& out) noexcept
{
    if (const auto val = tbl[key].value<std::int64_t>(); val && *val >= 0)
    {
        out = static_cast<std::uint32_t>(*val);
    }
}

void ReadU8(const toml::table& tbl, std::string_view key, std::uint8_t& out) noexcept
{
    if (const auto val = tbl[key].value<std::int64_t>(); val && *val >= 0 && *val <= 255)
    {
        out = static_cast<std::uint8_t>(*val);
    }
}

void ReadBool(const toml::table& tbl, std::string_view key, bool& out) noexcept
{
    if (const auto val = tbl[key].value<bool>())
    {
        out = *val;
    }
}

template <typename Table, typename ResolveIndexFn, typename ApplyFn>
bool ApplyTableOverrides(const toml::array* entries, Table& table, ResolveIndexFn resolve_index,
                         ApplyFn apply_fn) noexcept
{
    if (entries == nullptr)
    {
        return false;
    }
    bool applied = false;
    for (const auto& node : *entries)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        const std::optional<std::size_t> idx = resolve_index(*tbl);
        if (!idx || *idx >= table.size())
        {
            continue;
        }
        apply_fn(*tbl, table[*idx]);
        applied = true;
    }
    return applied;
}

std::optional<std::size_t> ReadTableIdIndex(const toml::table& tbl) noexcept
{
    const auto id = tbl["id"].value<std::int64_t>();
    if (!id || *id < 0)
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>(*id);
}

bool ApplyAbilityOverrides(const toml::array* entries) noexcept
{
    return ApplyTableOverrides(entries, s_ability_profiles, ReadTableIdIndex,
                               [](const toml::table& tbl, AbilityVisualProfile& dst) noexcept
                               {
                                   ReadEnum(tbl, "family", kFamilyNames, dst.family);
                                   ReadEnum(tbl, "luminance", kLuminanceNames, dst.luminance);
                                   ReadU8(tbl, "tier", dst.tier);
                                   ReadEnum(tbl, "primary", kParticleNames, dst.primary_kind);
                                   ReadEnum(tbl, "secondary", kParticleNames, dst.secondary_kind);
                                   ReadRgb(tbl, "start_rgb", dst.start_rgb);
                                   ReadRgb(tbl, "end_rgb", dst.end_rgb);
                                   ReadFloat(tbl, "gravity", dst.gravity);
                                   ReadFloat(tbl, "drag", dst.drag);
                                   ReadFloat(tbl, "speed", dst.speed);
                                   ReadFloat(tbl, "life_sec", dst.life_sec);
                                   ReadFloat(tbl, "alpha_scale", dst.alpha_scale);
                                   ReadEnum(tbl, "impulse", kImpulseNames, dst.impulse_preset);
                                   ReadBool(tbl, "directional", dst.directional);
                                   ReadBool(tbl, "impact_wave", dst.impact_wave);
                                   ReadEnum(tbl, "anchor_role", kAnchorRoleNames, dst.anchor_role);
                               });
}

bool ApplyGeneOverrides(const toml::array* entries) noexcept
{
    return ApplyTableOverrides(entries, s_gene_profiles, ReadTableIdIndex,
                               [](const toml::table& tbl, GeneVisualProfile& dst) noexcept
                               {
                                   ReadEnum(tbl, "luminance", kLuminanceNames, dst.luminance);
                                   ReadEnum(tbl, "kind", kParticleNames, dst.kind);
                                   ReadRgb(tbl, "start_rgb", dst.start_rgb);
                                   ReadRgb(tbl, "end_rgb", dst.end_rgb);
                               });
}

bool ApplyDragonFormOverrides(const toml::array* entries) noexcept
{
    return ApplyTableOverrides(entries, s_dragon_form_profiles, ReadTableIdIndex,
                               [](const toml::table& tbl, DragonFormVisualProfile& dst) noexcept
                               {
                                   ReadEnum(tbl, "luminance", kLuminanceNames, dst.luminance);
                                   ReadEnum(tbl, "primary", kParticleNames, dst.primary_kind);
                                   ReadEnum(tbl, "secondary", kParticleNames, dst.secondary_kind);
                                   ReadRgb(tbl, "start_rgb", dst.start_rgb);
                                   ReadRgb(tbl, "end_rgb", dst.end_rgb);
                                   ReadFloat(tbl, "gravity", dst.gravity);
                                   ReadFloat(tbl, "emissive", dst.emissive);
                                   ReadU32(tbl, "cadence_ticks", dst.cadence_ticks);
                               });
}

bool ApplyStatusOverrides(const toml::array* entries) noexcept
{
    return ApplyTableOverrides(
        entries, s_status_profiles,
        [](const toml::table& tbl) noexcept -> std::optional<std::size_t>
        {
            const auto name = tbl["status"].value<std::string_view>();
            const auto parsed = name ? ParseEnumName(*name, kStatusNames) : std::nullopt;
            return parsed ? std::optional<std::size_t>(static_cast<std::size_t>(*parsed))
                          : std::nullopt;
        },
        [](const toml::table& tbl, SustainedStatusVisualProfile& dst) noexcept
        {
            ReadEnum(tbl, "luminance", kLuminanceNames, dst.luminance);
            ReadEnum(tbl, "kind", kParticleNames, dst.kind);
            ReadRgb(tbl, "start_rgb", dst.start_rgb);
            ReadRgb(tbl, "end_rgb", dst.end_rgb);
            ReadFloat(tbl, "gravity", dst.gravity);
            ReadFloat(tbl, "speed", dst.speed);
            ReadFloat(tbl, "life_sec", dst.life_sec);
            ReadFloat(tbl, "alpha_scale", dst.alpha_scale);
            ReadFloat(tbl, "emissive", dst.emissive);
            ReadU32(tbl, "cadence_ticks", dst.cadence_ticks);
        });
}

using NormPos = platform::gfx::VisualViewportCoord;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kUpAngle = -kPi * 0.5F;
constexpr float kDrainCone = 0.52F;
constexpr float kDirectionalCone = 0.85F;
constexpr float kHitCone = 1.15F;
constexpr float kCritSpeedMul = 1.25F;
constexpr float kCritSizeMul = 1.15F;
constexpr float kCritLifeMul = 1.12F;
constexpr float kHighTierSpreadX = 0.08F;
constexpr float kHighTierSpreadY = 0.06F;
constexpr float kLowTierSpreadX = 0.045F;
constexpr float kLowTierSpreadY = 0.035F;
constexpr float kProfileSizeBase = 1.10F;
constexpr float kProfileSizePerTier = 0.26F;
constexpr float kEmissiveSubtle = 0.35F;
constexpr float kEmissiveElemental = 0.68F;
constexpr float kEmissiveRadiant = 0.90F;

bool IsDrainFamily(MechanicFamily family) noexcept
{
    return family == MechanicFamily::DrainLife || family == MechanicFamily::DrainMana;
}

void ResolveBurstAnchorAndDirection(const AbilityVisualProfile& prof, const NormPos& target,
                                    const NormPos& origin, bool has_origin, bool is_hit, bool drain,
                                    NormPos& out_anchor, float& dir, float& cone) noexcept
{
    constexpr float kDownAngle = std::numbers::pi_v<float> * 0.5F;
    constexpr float kColumnCone = 0.42F;
    constexpr float kBarrageCone = 0.46F;
    constexpr float kSweepCone = 0.68F;
    constexpr float kBarrageLiftNorm = 0.06F;
    out_anchor = target;
    dir = kUpAngle;
    cone = kPi;
    if (drain || prof.anchor_role == SpellAnchorRole::TargetToOriginDrain)
    {
        dir = has_origin ? platform::gfx::ComputeVisualTrajectoryAngle(target, origin, kUpAngle)
                         : kUpAngle;
        cone = kDrainCone;
        return;
    }
    switch (prof.anchor_role)
    {
    case SpellAnchorRole::SelfOrigin:
        out_anchor = has_origin ? origin : target;
        cone = kPi;
        return;
    case SpellAnchorRole::OriginToTarget:
        if (has_origin)
        {
            dir = platform::gfx::ComputeVisualTrajectoryAngle(origin, target, kUpAngle);
            cone = kDirectionalCone;
        }
        return;
    case SpellAnchorRole::RisingColumn:
        dir = kUpAngle;
        cone = kColumnCone;
        return;
    case SpellAnchorRole::FallingBarrage:
        out_anchor.norm_y = std::max(0.02F, target.norm_y - kBarrageLiftNorm);
        dir = kDownAngle;
        cone = kBarrageCone;
        return;
    case SpellAnchorRole::AreaSweep:
        dir = has_origin ? platform::gfx::ComputeVisualTrajectoryAngle(origin, target, 0.0F) : 0.0F;
        cone = kSweepCone;
        return;
    case SpellAnchorRole::TargetToOriginDrain:
    case SpellAnchorRole::TargetBurst:
        break;
    }
    if (prof.directional && has_origin)
    {
        dir = platform::gfx::ComputeVisualTrajectoryAngle(origin, target, kUpAngle);
        cone = kDirectionalCone;
        return;
    }
    if (is_hit)
    {
        cone = kHitCone;
    }
}

struct ProfileEmitCtx
{
    std::size_t count;
    float emissive;
    float dir;
    float cone;
    bool crit;
    bool aligned;
};

platform::gfx::ParticleEmitParams MakeProfileEmit(const AbilityVisualProfile& prof,
                                                  const NormPos& target,
                                                  const ProfileEmitCtx& ctx) noexcept
{
    constexpr float kWeaponParticleSizeScale = 0.52F;
    const bool high_tier = prof.tier >= kWaveTier;
    const float family_size_scale =
        (IsVelocityAlignedFamily(prof.family) ? kWeaponParticleSizeScale : 1.0F);
    return {
        .kind = prof.primary_kind,
        .layer = platform::gfx::ParticleLayer::Effect,
        .count = std::max<std::size_t>(1U, ctx.count),
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = (high_tier ? kHighTierSpreadX : kLowTierSpreadX),
        .spread_y = (high_tier ? kHighTierSpreadY : kLowTierSpreadY),
        .speed = prof.speed * (ctx.crit ? kCritSpeedMul : 1.0F),
        .size = (kProfileSizeBase + (kProfileSizePerTier * static_cast<float>(prof.tier))) *
                (ctx.crit ? kCritSizeMul : 1.0F) * family_size_scale,
        .life_sec = prof.life_sec * (ctx.crit ? kCritLifeMul : 1.0F),
        .emissive = ctx.emissive,
        .color_rgb = prof.start_rgb,
        .end_color_rgb = prof.end_rgb,
        .alpha_scale = prof.alpha_scale,
        .dir_angle_rad = ctx.dir,
        .cone_half_angle_rad = ctx.cone,
        .gravity = prof.gravity,
        .drag = prof.drag,
        .velocity_aligned = ctx.aligned,
        .world_anchored = false,
        .animated_lifetime = true,
    };
}

// A cast can reuse a different ability's archive (Icebreath uses Firebreath).
// Choose its response by the current action and leave the archive RGB untouched.
constexpr CastResponse ElementResponse(const AbilityVisualProfile& profile) noexcept
{
    switch (profile.family)
    {
    case MF::Placeholder:
    case MF::TacticalTrick:
    case MF::PhysicalStrike:
    case MF::HeavySlam:
    case MF::PrecisionBlade:
        return {};
    case MF::SummonUltimate:
        if (profile.impulse_preset == LP::Custom)
        {
            return {PK::ChrysmSparkle, 1.18F, 168.0F, 1.18F};
        }
        break;
    case MF::DarkFlame:
        return {PK::VoidWisp, 1.16F, 132.0F, 0.83F};
    case MF::ShadowCurse:
    case MF::VulnCurse:
        return {PK::ChrysmSparkle, 0.82F, 116.0F, 0.56F};
    case MF::WaterTidal:
        return {PK::WaterDroplet, 0.94F, 145.0F, 0.48F};
    case MF::MonsterBreath:
        return {profile.primary_kind == PK::SoundWave ? PK::AuraMote : profile.primary_kind, 0.68F,
                74.0F, 0.0F};
    case MF::AilmentInflict:
        return {profile.primary_kind == PK::VenomBubble ? PK::VenomBubble : PK::AuraMote, 0.64F,
                64.0F, 0.0F};
    case MF::DrainLife:
    case MF::DrainMana:
        return {PK::ChrysmSparkle, 0.90F, 80.0F, 0.42F};
    case MF::DebuffStat:
        return {PK::AuraMote, 0.72F, 70.0F, 0.28F};
    case MF::BuffDefense:
    case MF::WardBarrier:
        return {PK::ShimmerGlint, 1.08F, 90.0F, 0.45F};
    case MF::BuffOffense:
    case MF::BuffSpeed:
    case MF::BuffMind:
    case MF::StanceFocus:
        return {PK::StarGlimmer, 1.06F, 78.0F, 0.40F};
    case MF::DispelSanctuary:
    case MF::CleansePurify:
        return {PK::ShimmerGlint, 1.12F, 134.0F, 0.68F};
    case MF::HealHP:
    case MF::RestoreAP:
        return {PK::HolyMote, 1.14F, 98.0F, 0.58F};
    case MF::ReviveBless:
        return {PK::StarGlimmer, 1.16F, 132.0F, 0.80F};
    case MF::DragonTransform:
    case MF::WeretigerTransform:
        return {PK::ChrysmSparkle, 1.18F, 152.0F, 0.92F};
    default:
        break;
    }

    // Strikes, breaths and summons inherit their actual element. Scorching
    // wind and ordinary earth share debris but have different light sources.
    switch (profile.impulse_preset)
    {
    case LP::Fire:
        return {PK::Ember, 1.22F, 160.0F, 1.28F};
    case LP::Frost:
        return {PK::FrostShard, 1.15F, 162.0F, 1.14F};
    case LP::Thunder:
        return {PK::ArcaneSpark, 1.26F, 166.0F, 1.36F};
    case LP::Holy:
        return {PK::HolyMote, 1.13F, 154.0F, 1.02F};
    case LP::Earth:
        return {PK::DesertSand, 0.93F, 132.0F, 0.66F};
    case LP::Wind:
        return {PK::LeafPetal, 0.86F, 132.0F, 0.53F};
    case LP::Dragon:
        return {PK::ChrysmSparkle, 1.24F, 174.0F, 1.32F};
    case LP::Heal:
        return {PK::HolyMote, 1.10F, 96.0F, 0.55F};
    case LP::Custom:
        return {PK::ShimmerGlint, 0.96F, 96.0F, 0.50F};
    }
    return {};
}

} // namespace

CastResponse ResolveCastResponse(const AbilityVisualProfile& profile) noexcept
{
    struct Tier
    {
        float gain;
        float reach;
        float energy;
    };

    constexpr std::array<Tier, 3> kTiers{{
        {0.88F, 0.76F, 0.65F},
        {1.00F, 1.00F, 1.00F},
        {1.14F, 1.25F, 1.18F},
    }};
    const auto& tier = kTiers[std::clamp<std::size_t>(profile.tier, 1U, kTiers.size()) - 1U];
    auto response = ElementResponse(profile);
    response.radiance_gain *= tier.gain;
    response.radius *= tier.reach;
    response.intensity *= tier.energy;
    if (profile.luminance == LC::NonLuminous)
    {
        response.intensity = 0.0F;
    }
    return response;
}

float ResolveProfileEmissive(LuminanceClass lum) noexcept
{
    switch (lum)
    {
    case LuminanceClass::NonLuminous:
        return 0.0F;
    case LuminanceClass::SubtleGlint:
        return kEmissiveSubtle;
    case LuminanceClass::ElementalGlow:
        return kEmissiveElemental;
    case LuminanceClass::RadiantUltimate:
        return kEmissiveRadiant;
    }
    return 0.0F;
}

bool IsVelocityAlignedFamily(MechanicFamily family) noexcept
{
    return family == MechanicFamily::PhysicalStrike || family == MechanicFamily::PrecisionBlade ||
           family == MechanicFamily::HeavySlam || family == MechanicFamily::ElementalStrike;
}

std::optional<platform::gfx::VisualMotifDesc> BuildContactBurst(const FeedbackEvent& ev,
                                                                int level) noexcept
{
    if (ev.screen_x == kFeedbackCoordUnset || ev.screen_y == kFeedbackCoordUnset)
    {
        return std::nullopt;
    }
    const auto flavor = static_cast<FeedbackFlavor>(ev.style & kFeedbackStyleFlavorMask);
    const auto* rule =
        std::ranges::find_if(kContacts, [&](const Contact& entry)
                             { return entry.cue == ev.cue && entry.flavor == flavor; });
    if (rule == std::end(kContacts))
    {
        return std::nullopt;
    }
    const auto target = platform::gfx::MapScreenToVisualCoord(
        static_cast<float>(ev.screen_x), static_cast<float>(ev.screen_y) + rule->offset_y);
    constexpr float kLifetime = 0.26F;
    constexpr float kRadius = 26.0F;
    auto motif = platform::gfx::MakeBurstMotif(
        target, {
                    .kind = rule->kind,
                    .count = static_cast<std::size_t>(std::clamp(level + 1, 2, 4)),
                    .origin_x = target.norm_x,
                    .origin_y = target.norm_y,
                    .spread_x = 0.018F,
                    .spread_y = 0.008F,
                    .speed = rule->speed,
                    .size = 0.82F,
                    .life_sec = kLifetime,
                    .emissive = 0.0F,
                    .color_rgb = rule->pigment.start_rgb,
                    .end_color_rgb = rule->pigment.end_rgb,
                    .alpha_scale = 0.72F,
                    .dir_angle_rad = kUpAngle,
                    .cone_half_angle_rad = 1.28F,
                    .gravity = rule->gravity,
                    .drag = 2.8F,
                    .velocity_aligned = true,
                    .world_anchored = true,
                    .animated_lifetime = true,
                });
    if (rule->peak > 0.0F)
    {
        motif.luminance = platform::gfx::VisualLuminanceTier::SubtleGlint;
        motif.custom_impulse_rgb = rule->pigment.start_rgb;
        motif.custom_impulse_radius = kRadius;
        motif.custom_impulse_peak = rule->peak;
        motif.custom_impulse_duration_sec = kLifetime;
    }
    return motif;
}

platform::gfx::VisualMotifDesc BuildAbilityBurst(const AbilityVisualProfile& prof,
                                                 const NormPos& target, const NormPos& origin,
                                                 bool has_origin, bool is_hit, bool crit_boost,
                                                 std::size_t count) noexcept
{
    const bool drain =
        IsDrainFamily(prof.family) || prof.anchor_role == SpellAnchorRole::TargetToOriginDrain;
    NormPos anchor = target;
    float dir = kUpAngle;
    float cone = kPi;
    ResolveBurstAnchorAndDirection(prof, target, origin, has_origin, is_hit, drain, anchor, dir,
                                   cone);
    const float emissive = ResolveProfileEmissive(prof.luminance);
    platform::gfx::ParticleEmitParams primary_emit =
        MakeProfileEmit(prof, anchor,
                        {count, emissive, dir, cone, crit_boost,
                         IsVelocityAlignedFamily(prof.family) || drain || crit_boost});
    if (prof.anchor_role == SpellAnchorRole::AreaSweep)
    {
        constexpr float kAreaSweepSpreadX = 0.09F;
        primary_emit.spread_x = kAreaSweepSpreadX;
    }
    return platform::gfx::MakeBurstMotif(anchor, primary_emit);
}

std::optional<platform::gfx::VisualMotifDesc>
BuildActiveSpellTrail(const FieldEnvironment& field, std::uint64_t tick, int level) noexcept
{
    constexpr std::uint64_t kSubtleTicks = 6U;
    constexpr std::uint64_t kBalancedTicks = 4U;
    constexpr std::uint64_t kStrongTicks = 2U;
    constexpr float kMoteSize = 0.39F;
    constexpr float kMoteLife = 0.21F;
    constexpr float kMoteOpacity = 0.78F;
    constexpr float kRadiusPx = 5.0F;
    constexpr float kSpreadY = 0.018F;
    constexpr float kMoteSpeed = 0.21F;
    constexpr float kMoteCone = 0.76F;
    constexpr float kMoteEmission = 0.32F;
    const auto period = level == 1 ? kSubtleTicks : level == 2 ? kBalancedTicks : kStrongTicks;
    // Inferno columns and Firebreath/Icebreath motes have their own moving
    // sources. The cached command panel position is above the caster's back.
    if (level <= 0 || !field.active_bmagic_id ||
        field.active_bmagic_id == platform::gfx::kInfernoModule ||
        field.active_bmagic_id == platform::gfx::kFirebreathModule || tick % period != 0U)
    {
        return std::nullopt;
    }
    const auto& prof = LookupAbilityVisualProfile(field.active_ability_id);
    const auto response = ResolveCastResponse(prof);
    if (response.radiance_gain <= 0.0F)
    {
        return std::nullopt;
    }
    const bool has_origin = (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U;
    const bool has_target = (field.battle_visual_flags & SceneBattleVisTargetActor) != 0U;
    const bool breath = prof.family == MF::DragonBreath || prof.family == MF::MonsterBreath;
    const bool source = breath || prof.anchor_role == AR::SelfOrigin ||
                        prof.anchor_role == AR::OriginToTarget || !has_target;
    if (source && !has_origin)
    {
        return std::nullopt;
    }
    // Breath strips already begin at the projected mouth. Barrages originate
    // above their receiver. Neither needs an invented path across the arena.
    const bool falling = prof.anchor_role == AR::FallingBarrage;
    const int lift = breath ? 0 : falling ? 2 * kAuraAnchorLiftPx : kAuraAnchorLiftPx;
    const auto anchor = platform::gfx::MapScreenToVisualCoord(
        static_cast<float>(source ? field.active_actor_x : field.target_actor_x),
        static_cast<float>((source ? field.active_actor_y : field.target_actor_y) - lift));
    if (!anchor.in_view)
    {
        return std::nullopt;
    }
    const bool drain = IsDrainFamily(prof.family);
    float dir = falling ? -kUpAngle : kUpAngle;
    if ((drain || source) && has_origin && has_target && prof.anchor_role != AR::SelfOrigin)
    {
        const auto other = platform::gfx::MapScreenToVisualCoord(
            static_cast<float>(source ? field.target_actor_x : field.active_actor_x),
            static_cast<float>(source ? field.target_actor_y : field.active_actor_y));
        dir = platform::gfx::ComputeVisualTrajectoryAngle(anchor, other, dir);
    }
    auto plume = MakeProfileEmit(prof, anchor,
                                 {static_cast<std::size_t>(level),
                                  std::min(kMoteEmission, ResolveProfileEmissive(prof.luminance)),
                                  dir, kMoteCone, false, falling || drain});
    plume.kind = response.mote;
    plume.spread_x = kRadiusPx / static_cast<float>(platform::gfx::ActiveVisualViewportWidth());
    plume.spread_y = kSpreadY;
    plume.life_sec = std::min(plume.life_sec, kMoteLife);
    plume.speed = std::min(plume.speed, kMoteSpeed);
    plume.alpha_scale *= kMoteOpacity;
    plume.size *= kMoteSize * platform::gfx::VisualIntensityScale(level);
    // Kyrie and its learned variant alternate shafts with diamond highlights
    // over the receivers. Generic holy motes lose both parts of the silhouette.
    if (prof.primary_kind == PK::SacredSigil && prof.secondary_kind == PK::LightBeam &&
        prof.family == MF::SummonUltimate)
    {
        constexpr float kShaftSize = 1.65F;
        constexpr float kSigilSize = 1.12F;
        constexpr float kColumnWidth = 12.0F;
        constexpr float kLife = 0.34F;
        const bool beam = (tick / period) % 2U == 0U;
        plume.kind = beam ? prof.secondary_kind : prof.primary_kind;
        plume.size = beam ? kShaftSize : kSigilSize;
        plume.life_sec = kLife;
        plume.spread_x =
            kColumnWidth / static_cast<float>(platform::gfx::ActiveVisualViewportWidth());
    }
    return platform::gfx::MakeBurstMotif(anchor, plume);
}

const AbilityVisualProfile& LookupAbilityVisualProfile(std::uint16_t ability_id) noexcept
{
    if (ability_id < s_ability_profiles.size())
    {
        return s_ability_profiles[ability_id];
    }
    return s_ability_profiles[0];
}

const GeneVisualProfile& LookupGeneVisualProfile(std::uint8_t gene_id) noexcept
{
    if (gene_id < s_gene_profiles.size())
    {
        return s_gene_profiles[gene_id];
    }
    return s_gene_profiles[0];
}

const DragonFormVisualProfile& LookupDragonFormVisualProfile(std::uint8_t form_id) noexcept
{
    if (form_id < s_dragon_form_profiles.size())
    {
        return s_dragon_form_profiles[form_id];
    }
    return s_dragon_form_profiles[0];
}

const SustainedStatusVisualProfile& LookupSustainedStatusProfile(SustainedStatusKind kind) noexcept
{
    const auto idx = static_cast<std::size_t>(kind);
    if (idx < s_status_profiles.size())
    {
        return s_status_profiles[idx];
    }
    return s_status_profiles[0];
}

void ResetMechanicCatalogOverrides() noexcept
{
    s_ability_profiles = kAbilityProfiles;
    s_gene_profiles = kGeneProfiles;
    s_dragon_form_profiles = kDragonFormProfiles;
    s_status_profiles = kStatusProfiles;
}

bool LoadMechanicCatalogOverrides(const std::filesystem::path& data_dir)
{
    const std::filesystem::path file_path = data_dir / "data" / "data_mechanic_catalog.toml";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file_path, ec))
    {
        return false;
    }
    const auto bytes = core::fs::ReadFileBytes(file_path);
    if (!bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const auto parsed = toml::parse(text, file_path.string());
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    ResetMechanicCatalogOverrides();
    bool applied = false;
    applied = ApplyAbilityOverrides(root["abilities"].as_array()) || applied;
    applied = ApplyGeneOverrides(root["genes"].as_array()) || applied;
    applied = ApplyDragonFormOverrides(root["dragon_forms"].as_array()) || applied;
    applied = ApplyStatusOverrides(root["statuses"].as_array()) || applied;
    return applied;
}

} // namespace runtime
