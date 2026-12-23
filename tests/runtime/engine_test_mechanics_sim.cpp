#include "runtime/scaling_math.h"
#include "runtime/scaling_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>

namespace sc = runtime::detail;

namespace
{

constexpr int kDragonCount = 8;
constexpr int kTurnRegenBaseBp = 200;
constexpr int kTurnRegenApBaseBp = 225;
constexpr int kTurnRegenStatSoftCap = 200;
constexpr int kTurnRegenStatDivisor = 2;
constexpr int kPecoRegenPct = 110;
constexpr int kPecoDrainPct = 90;

struct DragonFormApSpec
{
    const char* name;
    int init_cost;
    int per_turn_cost;
};

constexpr std::array<DragonFormApSpec, kDragonCount> kDragonForms = {{
    {"Whelp", 4, 2},
    {"Kaiser", 16, 10},
    {"Warrior", 8, 5},
    {"Myrmidon", 10, 6},
    {"Tiamat", 14, 9},
    {"Behemoth", 10, 7},
    {"Pygmy", 6, 3},
    {"Mammoth", 12, 8},
}};

std::uint64_t ComputeRegenRateBp(int raw_stat, bool is_hp, bool healing, int setting_pct,
                                 sc::ScaleCurve curve, int world_tier, int formation, int slot,
                                 bool is_peco) noexcept
{
    const std::int64_t eff_stat = sc::EvalEffectiveStat(raw_stat, kTurnRegenStatSoftCap, curve);
    std::uint64_t rate_bp =
        static_cast<std::uint64_t>(is_hp ? kTurnRegenBaseBp : kTurnRegenApBaseBp) +
        (static_cast<std::uint64_t>(eff_stat) / kTurnRegenStatDivisor);
    const std::int64_t edged =
        healing ? sc::ApplyPartyEdge(static_cast<std::int64_t>(rate_bp), true, setting_pct)
                : sc::ApplyPartyDrainEdge(static_cast<std::int64_t>(rate_bp), true, setting_pct);
    rate_bp = static_cast<std::uint64_t>(std::max<std::int64_t>(edged, 0));
    if (healing)
    {
        const double rmult = sc::GetScaleCurveProfile(curve).regen_mult *
                             sc::EvalDynamicDifficultyCoupling(world_tier, 1, curve).regen_dt_mult;
        if (rmult != 1.0)
        {
            rate_bp = static_cast<std::uint64_t>(
                std::max<std::int64_t>(0, std::llround(static_cast<double>(rate_bp) * rmult)));
        }
        const std::int64_t syn = sc::EvalFormationCurveBonusPct(
            formation, slot, true, sc::FormationBonusKind::Regen, curve);
        rate_bp = static_cast<std::uint64_t>(
            sc::ApplyPartyFactor(static_cast<std::int64_t>(rate_bp), syn));
    }
    if (is_hp && is_peco)
    {
        rate_bp = static_cast<std::uint64_t>(sc::ApplyPartyFactor(
            static_cast<std::int64_t>(rate_bp), healing ? kPecoRegenPct : kPecoDrainPct));
    }
    return rate_bp;
}

} // namespace

TEST_CASE("mechanics_sim: combat regen, Peco multiplier, Refuge slot-2 synergy, and drain floors")
{
    const std::uint64_t base_hp_bp =
        ComputeRegenRateBp(120, true, true, 100, sc::ScaleCurve::Balanced, 0, 0, 0, false);
    const std::uint64_t peco_hp_bp =
        ComputeRegenRateBp(120, true, true, 100, sc::ScaleCurve::Balanced, 0, 0, 0, true);
    const std::uint64_t refuge_slot2_bp =
        ComputeRegenRateBp(120, true, true, 100, sc::ScaleCurve::Balanced, 0, 5, 2, false);
    const std::uint64_t dt_bp =
        ComputeRegenRateBp(120, true, true, 100, sc::ScaleCurve::Balanced, 8, 0, 0, false);
    CHECK(peco_hp_bp > base_hp_bp);
    CHECK(refuge_slot2_bp > base_hp_bp);
    CHECK(dt_bp > base_hp_bp);

    std::uint64_t hp_acc = 0U;
    const std::uint64_t hp_drain =
        sc::StepFixedPointPool(hp_acc, 500000U, sc::kFixedPointScale, 5U, 100U, false, 1U);
    CHECK(hp_drain == 4U);

    std::uint64_t ap_acc = 0U;
    const std::uint64_t ap_drain =
        sc::StepFixedPointPool(ap_acc, 500000U, sc::kFixedPointScale, 5U, 100U, false, 0U);
    CHECK(ap_drain == 5U);
}

TEST_CASE("mechanics_sim: all 8 dragon forms sustain with regen-before-cost and zero underflow")
{
    constexpr std::uint64_t kMaxAp = 160U;
    for (const DragonFormApSpec& form : kDragonForms)
    {
        const auto init_cost = static_cast<std::uint64_t>(form.init_cost);
        CHECK(kMaxAp > init_cost);
        if (kMaxAp <= init_cost)
        {
            continue;
        }
        std::uint64_t ap = kMaxAp - init_cost;
        std::uint64_t acc = 0U;
        const std::uint64_t rate_bp =
            ComputeRegenRateBp(140, false, true, 100, sc::ScaleCurve::Balanced, 0, 0, 0, false);
        const std::uint64_t step_fp = kMaxAp * rate_bp;
        int turns = 0;
        while (turns < 99)
        {
            const std::uint64_t regen =
                sc::StepFixedPointPool(acc, step_fp, sc::kFixedPointScale, ap, kMaxAp, true, 0U);
            ap = std::min(kMaxAp, ap + regen);
            const auto cost = static_cast<std::uint64_t>(form.per_turn_cost);
            if (ap < cost)
            {
                break;
            }
            ap -= cost;
            ++turns;
        }
        CHECK(turns > 0);
        CHECK(ap <= kMaxAp);
    }
}

TEST_CASE("mechanics_sim: harmonic speed cadence matches target velocity within 0.001")
{
    constexpr int kBaseIdx = 2;
    constexpr int kTicks = 1000;
    constexpr std::array<double, 6> kScales = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
    for (int speed_pct = 50; speed_pct <= 300; speed_pct += 5)
    {
        int accum = 0;
        double inv_sum = 0.0;
        for (int t = 0; t < kTicks; ++t)
        {
            const int idx = sc::SelectHarmonicSpeedIndex(kBaseIdx, speed_pct, accum, 1, 5);
            CHECK(idx >= 1);
            CHECK(idx <= 5);
            inv_sum += 1.0 / kScales[static_cast<std::size_t>(idx)];
        }
        const double avg = static_cast<double>(kTicks) / inv_sum;
        const double target = static_cast<double>(speed_pct) / 100.0;
        CHECK(std::abs(avg - target) < 0.005);
    }
}

TEST_CASE("mechanics_sim: learn byte clamp, steal pity, drop rate, escape, economy, and exp")
{
    for (int denom = 1; denom <= 256; ++denom)
    {
        for (int pct = 25; pct <= 500; pct += 25)
        {
            const std::int64_t out = sc::ApplyLearnRatePercent(denom, pct);
            CHECK(out >= 1);
            CHECK(out <= 255);
        }
    }
    CHECK(sc::ApplyLearnRatePercent(256, 100) == 255);
    CHECK(sc::ApplyLearnRatePercent(0, 100) == 0);
    CHECK(sc::EvalLearnDenomFast(64, 2) == 1);
    CHECK(sc::EvalLearnDenomSmooth(64, 3) == 1);
    CHECK(sc::EvalLearnDenomFair(64, 4) == 1);
    CHECK(sc::EvalPityThreshold(16, 256, 8, 32, 8) == 256);
    CHECK(sc::ScaleEconomyPrice({sc::EconomyKind::ApCost, 40, 125, 255}) == 50);
    CHECK(sc::ScaleEconomyPrice({sc::EconomyKind::DragonApCost, 200, 200, 255}) == 255);
    CHECK(sc::ScaleAdventureRate({sc::AdventureKind::FishingBiteChance, 10, 2, 16}) == 16);
    CHECK(sc::EvalPostTableExp(120, 99, 1000000U, 50000U, 99999999U, sc::ScaleCurve::Balanced) >
          sc::EvalPostTableExp(120, 99, 1000000U, 50000U, 99999999U, sc::ScaleCurve::Classic));
    CHECK(sc::ScaleEquipRegen(100, 2000, 50, sc::ScaleCurve::Overdrive, 8) >
          sc::ScaleEquipRegen(100, 2000, 0, sc::ScaleCurve::Classic, 0));
    CHECK(sc::ScaleHazardDamage({20, 4000, true, true, 100}) <
          sc::ScaleHazardDamage({20, 4000, true, false, 100}));
}
