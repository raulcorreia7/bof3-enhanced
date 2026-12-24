#pragma once

#include "scaling_constants.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace runtime::detail
{
// Core ABI and neutral sentinel constants shared by the scaling subsystem.
inline constexpr int kBattleStatCap = 32767; // Battle_ScaleStat / s16
inline constexpr int kDamageCapUncapped = 32767; // BattleTurn.hp_change / s16

// Forward declarations for domain request types defined in scaling_math.h.
struct AbilityScaleRequest;
struct EnemyStatScaleRequest;
struct HealScaleRequest;
struct ItemScaleRequest;
struct RewardScaleRequest;
struct EconomyScaleRequest;

enum class ScaleCurve : std::uint8_t
{
    Classic = 0,
    Balanced = 1,
    Dynamic = 2,
    Tactical = 3,
    Overdrive = 4,
    GlassCannon = 5,
    ArcaneSurge = 6,
    IronVanguard = 7,
    ChaosTrial = 8,
};

// Orthogonal outcome and enemy-domain classification (prevents double-scaling and misrouted heals).
enum class OutcomeKind : std::uint8_t
{
    Damage = 0,
    Heal = 1,
    AbsorbedElement = 2,
    RestoreAp = 3,
    Economy = 4,
    Reward = 5,
    Stat = 6,
    Regen = 7,
    Hazard = 8,
};

enum class ScalingDomain : std::uint16_t
{
    None = 0U,
    BaseTier = static_cast<std::uint16_t>(1U << 0U),
    BossPressure = static_cast<std::uint16_t>(1U << 1U),
    StatAxis = static_cast<std::uint16_t>(1U << 2U),
    CurveEdge = static_cast<std::uint16_t>(1U << 3U),
    Formation = static_cast<std::uint16_t>(1U << 4U),
    Elemental = static_cast<std::uint16_t>(1U << 5U),
    Triage = static_cast<std::uint16_t>(1U << 6U),
    Crit = static_cast<std::uint16_t>(1U << 7U),
    EconomyCurve = static_cast<std::uint16_t>(1U << 8U),
    DifficultyBonus = static_cast<std::uint16_t>(1U << 9U),
};

enum class EnemyScalingDomain : std::uint8_t
{
    BaseStatHp = 0,
    BaseStatCombat = 1,
    AbilityOutput = 2,
    HealOutput = 3,
    Economy = 4,
    Reward = 5,
};

// Flat data-oriented scaling context passed explicitly (zero hidden globals).
struct ScalingContext
{
    ScaleCurve curve = ScaleCurve::Classic;
    int world_tier = kWorldTierNeutral;
    int boss_scaling_mode = kBossScalingNative;
    bool overdrive_scaling = false;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    int formation = 0;
    std::int32_t magic_int_scaling = 0;
    std::int32_t skill_pwr_scaling = 0;
    std::int32_t healing_int_scaling = 0;
    int monster_level_scaling = kAreaScalingOff;
};

// Flat value-type deferred scaling plan: compose orthogonal multipliers once, then ResolveOnce().
// Zero virtual dispatch, zero heap allocations, zero hidden global state.
struct ScalingPlan
{
    std::int64_t base_value = 0;
    OutcomeKind outcome = OutcomeKind::Damage;
    bool is_party = false;
    bool enemy_stats_scaled = false;
    double base_tier_mult = 1.0;
    double boss_pressure_mult = 1.0;
    double stat_ratio_mult = 1.0;
    double curve_edge_mult = 1.0;
    double formation_mult = 1.0;
    double elemental_mult = 1.0;
    double triage_mult = 1.0;
    double crit_mult = 1.0;
    double economy_curve_mult = 1.0;
    double difficulty_bonus_mult = 1.0;
    std::int64_t flat_bonus = 0;
    std::int64_t min_floor = 1;
    std::int64_t max_ceiling = kDamageCapUncapped;
    std::uint16_t applied_domains = 0U;

    [[nodiscard]] constexpr bool HasDomain(ScalingDomain domain) const noexcept
    {
        return (applied_domains & static_cast<std::uint16_t>(domain)) != 0U;
    }

    constexpr void MarkDomain(ScalingDomain domain) noexcept
    {
        applied_domains =
            static_cast<std::uint16_t>(applied_domains | static_cast<std::uint16_t>(domain));
    }

    constexpr ScalingPlan& ApplySlot(ScalingDomain domain, double& slot, double mult) noexcept
    {
        if (!HasDomain(domain) && mult >= 0.0)
        {
            slot = mult;
            MarkDomain(domain);
        }
        return *this;
    }

    [[nodiscard]] constexpr ScalingPlan WithBaseTier(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome != OutcomeKind::AbsorbedElement && !next.enemy_stats_scaled)
        {
            next.ApplySlot(ScalingDomain::BaseTier, next.base_tier_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithBossPressure(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome != OutcomeKind::AbsorbedElement && !next.enemy_stats_scaled)
        {
            next.ApplySlot(ScalingDomain::BossPressure, next.boss_pressure_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithStatAxis(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome != OutcomeKind::AbsorbedElement)
        {
            next.ApplySlot(ScalingDomain::StatAxis, next.stat_ratio_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithCurveEdge(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome != OutcomeKind::AbsorbedElement)
        {
            next.ApplySlot(ScalingDomain::CurveEdge, next.curve_edge_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithFormation(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome != OutcomeKind::AbsorbedElement)
        {
            next.ApplySlot(ScalingDomain::Formation, next.formation_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithElemental(double mult) const noexcept
    {
        ScalingPlan next = *this;
        next.ApplySlot(ScalingDomain::Elemental, next.elemental_mult, mult);
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithTriage(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.is_party && next.outcome == OutcomeKind::Heal)
        {
            next.ApplySlot(ScalingDomain::Triage, next.triage_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithCrit(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome == OutcomeKind::Damage)
        {
            next.ApplySlot(ScalingDomain::Crit, next.crit_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithEconomyCurve(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome == OutcomeKind::Economy)
        {
            next.ApplySlot(ScalingDomain::EconomyCurve, next.economy_curve_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithDifficultyBonus(double mult) const noexcept
    {
        ScalingPlan next = *this;
        if (next.outcome == OutcomeKind::Reward)
        {
            next.ApplySlot(ScalingDomain::DifficultyBonus, next.difficulty_bonus_mult, mult);
        }
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithFlatBonus(std::int64_t bonus) const noexcept
    {
        ScalingPlan next = *this;
        next.flat_bonus = bonus;
        return next;
    }

    [[nodiscard]] constexpr ScalingPlan WithClamp(std::int64_t floor_val,
                                                  std::int64_t ceil_val) const noexcept
    {
        ScalingPlan next = *this;
        next.min_floor = floor_val;
        next.max_ceiling = ceil_val;
        return next;
    }
};

// Stateless id Tech-style subsystem facade for deferred plan construction and single-pass resolve.
struct ScalingSystem
{
    [[nodiscard]] static constexpr bool ShouldRouteToHeal(OutcomeKind outcome) noexcept
    {
        return outcome == OutcomeKind::Heal || outcome == OutcomeKind::RestoreAp;
    }

    [[nodiscard]] static constexpr std::int64_t AbsClamped(std::int64_t value,
                                                           std::int64_t ceiling) noexcept
    {
        if (value >= 0)
        {
            return value;
        }
        return value == std::numeric_limits<std::int64_t>::min() ? ceiling : -value;
    }

    [[nodiscard]] static constexpr std::int64_t
    ClampResult(std::int64_t value, std::int64_t floor_val, std::int64_t ceiling) noexcept
    {
        const std::int64_t limit = ceiling > 0 ? ceiling : kDamageCapUncapped;
        return std::clamp<std::int64_t>(value, floor_val, limit);
    }

    [[nodiscard]] static std::int64_t ResolveOnce(const ScalingPlan& plan) noexcept;

    // Domain plan builders (defined inline in scaling_math.h once request structs are complete).
    [[nodiscard]] static ScalingPlan BuildEconomyPlan(const EconomyScaleRequest& req) noexcept;
    [[nodiscard]] static ScalingPlan BuildAbilityPlan(const AbilityScaleRequest& req,
                                                      bool absorbed_element = false) noexcept;
    [[nodiscard]] static ScalingPlan BuildHealPlan(const HealScaleRequest& req,
                                                   bool restore_ap = false) noexcept;
    [[nodiscard]] static ScalingPlan BuildItemPlan(const ItemScaleRequest& req,
                                                   bool absorbed_element = false) noexcept;
    [[nodiscard]] static ScalingPlan BuildRewardPlan(const RewardScaleRequest& req) noexcept;
    [[nodiscard]] static ScalingPlan BuildEnemyStatPlan(const EnemyStatScaleRequest& req) noexcept;
};

[[nodiscard]] inline std::int64_t ScalingSystem::ResolveOnce(const ScalingPlan& plan) noexcept
{
    if (plan.base_value == 0 && plan.flat_bonus == 0)
    {
        return 0;
    }
    const bool negative = plan.base_value < 0;
    const std::int64_t ceiling = plan.max_ceiling > 0 ? plan.max_ceiling : kDamageCapUncapped;
    const auto abs_base = static_cast<double>(AbsClamped(plan.base_value, ceiling));
    const bool immune = (plan.stat_ratio_mult == 0.0) || (plan.curve_edge_mult == 0.0) ||
                        (plan.formation_mult == 0.0) || (plan.elemental_mult == 0.0) ||
                        (plan.triage_mult == 0.0);
    constexpr double kMinCombatModFloor = 0.25;
    const double combat_raw = 1.0 + (plan.stat_ratio_mult - 1.0) + (plan.curve_edge_mult - 1.0) +
                              (plan.formation_mult - 1.0) + (plan.elemental_mult - 1.0) +
                              (plan.triage_mult - 1.0);
    const bool is_combat = plan.outcome == OutcomeKind::Damage ||
                           plan.outcome == OutcomeKind::Heal ||
                           plan.outcome == OutcomeKind::RestoreAp;
    const double combat_mult =
        immune ? 0.0
               : (is_combat ? std::max(kMinCombatModFloor, combat_raw) : std::max(0.0, combat_raw));
    const double macro_mult = plan.base_tier_mult * plan.boss_pressure_mult *
                              plan.difficulty_bonus_mult * plan.economy_curve_mult;
    const double product = (abs_base * macro_mult * combat_mult * plan.crit_mult) +
                           static_cast<double>(plan.flat_bonus);
    if (!std::isfinite(product) || product <= 0.0)
    {
        return 0;
    }
    if (product >= static_cast<double>(ceiling))
    {
        return negative ? -ceiling : ceiling;
    }
    const std::int64_t rounded = ClampResult(std::llround(product), plan.min_floor, ceiling);
    return negative ? -rounded : rounded;
}

} // namespace runtime::detail
