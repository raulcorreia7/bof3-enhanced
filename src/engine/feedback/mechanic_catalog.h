#pragma once

#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/weather_particles.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace runtime
{

inline constexpr std::size_t kMechanicAbilityCount = 228U;
inline constexpr std::size_t kMechanicGeneCount = 18U;
inline constexpr std::size_t kMechanicDragonFormCount = 26U;

enum class MechanicFamily : std::uint8_t
{
    Placeholder = 0,
    PhysicalStrike,
    HeavySlam,
    PrecisionBlade,
    ElementalStrike,
    FireSpell,
    FrostSpell,
    ThunderSpell,
    WindSpell,
    EarthSpell,
    WaterTidal,
    DarkFlame,
    ShadowCurse,
    HolyDivine,
    SummonUltimate,
    DragonBreath,
    MonsterBreath,
    HealHP,
    RestoreAP,
    CleansePurify,
    ReviveBless,
    BuffOffense,
    BuffDefense,
    BuffSpeed,
    BuffMind,
    WardBarrier,
    StanceFocus,
    DispelSanctuary,
    DebuffStat,
    VulnCurse,
    DrainLife,
    DrainMana,
    AilmentInflict,
    TacticalTrick,
    DragonTransform,
    WeretigerTransform,
};

enum class LuminanceClass : std::uint8_t
{
    NonLuminous = 0,
    SubtleGlint = 1,
    ElementalGlow = 2,
    RadiantUltimate = 3,
};

enum class SpellAnchorRole : std::uint8_t
{
    TargetBurst = 0,
    OriginToTarget,
    TargetToOriginDrain,
    SelfOrigin,
    RisingColumn,
    FallingBarrage,
    AreaSweep,
};

enum class SustainedStatusKind : std::uint8_t
{
    Poison = 0,
    Sleep,
    Paralysis,
    Confuse,
    Blind,
    Silence,
    Egg,
    WardBarrier,
    StanceFocus,
    BuffOffense,
    BuffDefense,
    BuffSpeed,
    BuffMind,
    DebuffStat,
    VulnFireDouse,
    VulnHolyGloom,
    Petrified,
    Count,
};

struct AbilityVisualProfile
{
    std::uint16_t ability_id = 0U;
    MechanicFamily family = MechanicFamily::Placeholder;
    LuminanceClass luminance = LuminanceClass::NonLuminous;
    std::uint8_t tier = 1U;
    platform::gfx::ParticleKind primary_kind = platform::gfx::ParticleKind::ShimmerGlint;
    platform::gfx::ParticleKind secondary_kind = platform::gfx::ParticleKind::Ember;
    std::uint32_t start_rgb = 0xFFFFFFU;
    std::uint32_t end_rgb = 0xFFFFFFU;
    float gravity = 0.0F;
    float drag = 3.6F;
    float speed = 0.34F;
    float life_sec = 0.36F;
    float alpha_scale = 0.85F;
    platform::gfx::LightImpulsePreset impulse_preset = platform::gfx::LightImpulsePreset::Custom;
    bool directional = false;
    bool impact_wave = false;
    SpellAnchorRole anchor_role = SpellAnchorRole::TargetBurst;
};

struct GeneVisualProfile
{
    std::uint8_t gene_id = 0U;
    LuminanceClass luminance = LuminanceClass::NonLuminous;
    platform::gfx::ParticleKind kind = platform::gfx::ParticleKind::ShimmerGlint;
    std::uint32_t start_rgb = 0xFFFFFFU;
    std::uint32_t end_rgb = 0xFFFFFFU;
};

struct DragonFormVisualProfile
{
    std::uint8_t form_id = 0U;
    LuminanceClass luminance = LuminanceClass::SubtleGlint;
    platform::gfx::ParticleKind primary_kind = platform::gfx::ParticleKind::AuraMote;
    platform::gfx::ParticleKind secondary_kind = platform::gfx::ParticleKind::ShimmerGlint;
    std::uint32_t start_rgb = 0xFFFFFFU;
    std::uint32_t end_rgb = 0xFFFFFFU;
    float gravity = -0.14F;
    float emissive = 0.32F;
    std::uint32_t cadence_ticks = 92U;
};

struct SustainedStatusVisualProfile
{
    SustainedStatusKind status = SustainedStatusKind::Poison;
    LuminanceClass luminance = LuminanceClass::NonLuminous;
    platform::gfx::ParticleKind kind = platform::gfx::ParticleKind::AuraMote;
    std::uint32_t start_rgb = 0xFFFFFFU;
    std::uint32_t end_rgb = 0xFFFFFFU;
    float gravity = -0.12F;
    float speed = 0.05F;
    float life_sec = 0.90F;
    float alpha_scale = 0.44F;
    float emissive = 0.0F;
    std::uint32_t cadence_ticks = 96U;
};

[[nodiscard]] const AbilityVisualProfile&
LookupAbilityVisualProfile(std::uint16_t ability_id) noexcept;
[[nodiscard]] const GeneVisualProfile& LookupGeneVisualProfile(std::uint8_t gene_id) noexcept;
[[nodiscard]] const DragonFormVisualProfile&
LookupDragonFormVisualProfile(std::uint8_t form_id) noexcept;
[[nodiscard]] const SustainedStatusVisualProfile&
LookupSustainedStatusProfile(SustainedStatusKind kind) noexcept;

void ResetMechanicCatalogOverrides() noexcept;
bool LoadMechanicCatalogOverrides(const std::filesystem::path& data_dir);

} // namespace runtime
