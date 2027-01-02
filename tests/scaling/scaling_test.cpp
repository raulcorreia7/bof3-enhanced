#include "engine/scaling/config.h"
#include "engine/scaling/constants.h"
#include "engine/scaling/director.h"
#include "engine/scaling/formulas.h"
#include "engine/scaling/plan.h"
#include "engine/scaling/toml_codec.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <limits>
#include <string>
#include <vector>

namespace sc = scaling;

namespace
{
struct ScopedScalingReset
{
    ScopedScalingReset() noexcept
    {
        sc::ResetActiveScalingConfig();
        sc::ResetEnemyScalingOverrides();
    }

    ~ScopedScalingReset() noexcept
    {
        sc::ResetActiveScalingConfig();
        sc::ResetEnemyScalingOverrides();
    }
};
} // namespace

TEST_CASE("scaling math invariants, overflow guards, and C0 growth knees")
{
    const ScopedScalingReset guard;
    static_assert(sc::kEnemyHpCap == 32767 && sc::kEnemyApCap == 32767);
    static_assert(sc::kEnemyHpSentinel == 65535 && sc::kEnemyApSentinel == 65535);

    // SafeScale handles 0, negative, NaN, +Inf, -Inf, and huge values without UB.
    CHECK(sc::SafeScale(0, 2.0, 1, 9999) == 0);
    CHECK(sc::SafeScale(-10, 2.0, 1, 9999) == -10);
    CHECK(sc::SafeScale(100, std::numeric_limits<double>::quiet_NaN(), 1, 9999) == 1);
    CHECK(sc::SafeScale(100, std::numeric_limits<double>::infinity(), 1, 9999) == 9999);
    CHECK(sc::SafeScale(100, -std::numeric_limits<double>::infinity(), 1, 9999) == 1);
    CHECK(sc::SafeScale(std::numeric_limits<std::int64_t>::max(), 10.0, 1, 32767) == 32767);

    // C0 continuity of EffectiveGrowthLevel at both default and custom knees.
    sc::ScalingConfig cfg = sc::DefaultScalingConfig();
    cfg.enemy_reference.linear_max_level = 30.0;
    cfg.enemy_reference.mid_slope = 0.40;
    cfg.enemy_reference.post_slope = 0.18;
    const double knee1_lo = cfg.EffectiveGrowthLevel(30.0);
    const double knee1_hi = cfg.EffectiveGrowthLevel(30.0001);
    CHECK(std::abs(knee1_hi - knee1_lo) < 1e-3);
    const double knee2_lo = cfg.EffectiveGrowthLevel(99.0);
    const double knee2_hi = cfg.EffectiveGrowthLevel(99.0001);
    CHECK(std::abs(knee2_hi - knee2_lo) < 1e-3);
    CHECK(cfg.EffectiveGrowthLevel(150.0) > cfg.EffectiveGrowthLevel(99.0));

    // Infinite HP/AP sentinels and ScriptedEvent tier are never mutated.
    CHECK(sc::ScaleEnemyStat({
              .value = sc::kEnemyHpSentinel,
              .kind = sc::EnemyStatKind::Hp,
              .base_level = 5,
              .effective_level = 99,
              .world_tier = 20,
              .curve = sc::ScaleCurve::Overdrive,
              .at_sentinel = true,
          }) == sc::kEnemyHpSentinel);
    CHECK(sc::ScaleEnemyStat({
              .value = 500,
              .kind = sc::EnemyStatKind::Hp,
              .base_level = 5,
              .effective_level = 99,
              .world_tier = 20,
              .curve = sc::ScaleCurve::Challenge,
              .tier = sc::EnemyEncounterTier::ScriptedEvent,
          }) == 500);
}

TEST_CASE("dragon tier 0..20 monotonicity, roman numerals, and post-game pressure")
{
    const ScopedScalingReset guard;
    CHECK(sc::FormatDragonTierRoman(0).empty());
    CHECK(sc::FormatDragonTierRoman(1) == "I");
    CHECK(sc::FormatDragonTierRoman(10) == "X");
    CHECK(sc::FormatDragonTierRoman(15) == "XV");
    CHECK(sc::FormatDragonTierRoman(20) == "XX");
    CHECK(sc::FormatDragonTierRoman(21).empty());

    sc::WorldTierProfile prev = sc::EvalWorldTierProfile(0, 50, 255);
    CHECK(prev.hp_mult == doctest::Approx(1.0));
    CHECK(prev.party_offense_mult == doctest::Approx(1.0));
    CHECK(prev.party_defense_mult == doctest::Approx(1.0));
    for (int t = 1; t <= sc::kWorldTierMax; ++t)
    {
        const sc::WorldTierProfile cur = sc::EvalWorldTierProfile(t, 50, 255);
        CHECK(cur.hp_mult > prev.hp_mult);
        CHECK(cur.core_mult > prev.core_mult);
        CHECK(cur.def_mult > prev.def_mult);
        CHECK(cur.ability_mult > prev.ability_mult);
        CHECK(cur.exp_mult > prev.exp_mult);
        CHECK(cur.zenny_mult > prev.zenny_mult);
        CHECK(cur.party_offense_mult > prev.party_offense_mult);
        CHECK(cur.party_defense_mult > prev.party_defense_mult);
        CHECK(cur.party_heal_mult > prev.party_heal_mult);
        CHECK(cur.party_ap_cost_mult < prev.party_ap_cost_mult);
        // Net threat grows with tier: party_defense < ability and party_offense > def.
        CHECK(cur.party_defense_mult < cur.ability_mult);
        CHECK(cur.party_offense_mult > cur.def_mult);
        prev = cur;
    }

    // Post-game (>99) adds smooth logarithmic pressure when max_level > 99.
    const sc::WorldTierProfile lv99 = sc::EvalWorldTierProfile(10, 99, 255);
    const sc::WorldTierProfile lv200 = sc::EvalWorldTierProfile(10, 200, 255);
    CHECK(lv200.hp_mult > lv99.hp_mult);
    CHECK(lv200.ability_mult > lv99.ability_mult);
}

TEST_CASE("low-level enemy upscaling archetype preservation and breath HP sync")
{
    const ScopedScalingReset guard;
    // Upscaling Lv 1 Eye Goo vs Lv 1 Goblin to Lv 50 preserves relative toughness archetype.
    const std::int64_t goo_hp = sc::ScaleEnemyStat({
        .value = 12,
        .kind = sc::EnemyStatKind::Hp,
        .base_level = 1,
        .effective_level = 50,
        .curve = sc::ScaleCurve::Balanced,
    });
    const std::int64_t gob_hp = sc::ScaleEnemyStat({
        .value = 24,
        .kind = sc::EnemyStatKind::Hp,
        .base_level = 1,
        .effective_level = 50,
        .curve = sc::ScaleCurve::Balanced,
    });
    CHECK(goo_hp > 400);
    CHECK(gob_hp > goo_hp);

    // Breath HP normalization stays locked to EvalEnemyStatLevelMult even when modded.
    sc::ScalingConfig modded = sc::DefaultScalingConfig();
    modded.enemy_tiers[0].hp = 2.00;
    const double hp_lvl_mult_def = sc::EvalEnemyStatLevelMult(100, sc::EnemyStatKind::Hp, 5, 50,
                                                              sc::EnemyEncounterTier::Normal);
    const double hp_lvl_mult_mod = sc::EvalEnemyStatLevelMult(
        100, sc::EnemyStatKind::Hp, 5, 50, sc::EnemyEncounterTier::Normal, &modded);
    CHECK(hp_lvl_mult_mod > hp_lvl_mult_def);

    const sc::CombatStatBlock atk{.max_hp = 5000, .power = 150, .intelligence = 100, .level = 50};
    const sc::CombatStatBlock def{.max_hp = 1200, .defense = 100, .intelligence = 100, .level = 50};
    const std::int64_t breath_def = sc::ScaleAbilityDamage({
        .value = 1000,
        .category = sc::AbilityScaleCategory::Breath,
        .attacker = atk,
        .defender = def,
        .enemy_base_level = 5,
        .enemy_effective_level = 50,
        .is_party = false,
        .curve = sc::ScaleCurve::Balanced,
    });
    const std::int64_t breath_mod = sc::ScaleAbilityDamage({
        .value = 1000,
        .category = sc::AbilityScaleCategory::Breath,
        .attacker = atk,
        .defender = def,
        .enemy_base_level = 5,
        .enemy_effective_level = 50,
        .is_party = false,
        .curve = sc::ScaleCurve::Balanced,
        .config = &modded,
    });
    CHECK(breath_mod < breath_def);
}

TEST_CASE("combat axes: ability, heal/triage/undead, items, hit/status/debuff, crit, economy")
{
    const ScopedScalingReset guard;
    const sc::CombatStatBlock mage{.max_hp = 900, .power = 80, .intelligence = 240, .level = 45};
    const sc::CombatStatBlock foe{.max_hp = 2000, .defense = 90, .intelligence = 80, .level = 45};

    // Party magic scales up; absorbed element returns unmodified base.
    const sc::AbilityScaleRequest magic_req{
        .value = 200,
        .category = sc::AbilityScaleCategory::MagicAttack,
        .attacker = mage,
        .defender = foe,
        .magic_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    };
    CHECK(sc::ScaleAbilityDamage(magic_req) > 200);
    CHECK(sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan(magic_req, true)) ==
          200);

    // Healing preserves sign (undead damage) and triage boosts low-HP ally heals.
    const std::int64_t full_hp_heal = sc::ScaleHealAmount({
        .value = 200,
        .caster_int = 220,
        .target_hp = 850,
        .target_max_hp = 900,
        .healing_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    });
    const std::int64_t low_hp_heal = sc::ScaleHealAmount({
        .value = 200,
        .caster_int = 220,
        .target_hp = 80,
        .target_max_hp = 900,
        .healing_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    });
    const std::int64_t undead_dmg = sc::ScaleHealAmount({
        .value = -200,
        .caster_int = 220,
        .target_hp = 500,
        .target_max_hp = 1000,
        .healing_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    });
    CHECK(low_hp_heal > full_hp_heal);
    CHECK(undead_dmg < -200);

    // Weapon effect vs consumable item distinction + absorbed item neutrality.
    const std::int64_t cons_dmg = sc::ScaleItemEffect({
        .value = 150,
        .kind = sc::ItemEffectKind::Damage,
        .source = sc::ItemUseSource::Consumable,
        .user_int = 180,
        .user_pwr = 180,
        .defender_int = 80,
        .magic_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Challenge,
    });
    const std::int64_t weap_dmg = sc::ScaleItemEffect({
        .value = 150,
        .kind = sc::ItemEffectKind::Damage,
        .source = sc::ItemUseSource::WeaponEffect,
        .user_int = 180,
        .user_pwr = 180,
        .defender_int = 80,
        .magic_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Challenge,
    });
    CHECK(weap_dmg > cons_dmg);

    // Status immunities (0% resistance) stay strictly 0%; boss debuffs respect boss cap.
    CHECK(sc::EvalStatusAbilityHitChancePct({
              .base_hit_pct = 90,
              .atk_int = 400,
              .def_int = 10,
              .resistance_pct = 0,
              .is_party_caster = true,
              .lucky_rng = true,
              .curve = sc::ScaleCurve::Overdrive,
          }) == 0);
    const std::int64_t boss_debuff = sc::EvalStatChangeDelta({
        .delta = -35,
        .atk_int = 300,
        .def_int = 50,
        .is_party_caster = true,
        .is_boss_target = true,
        .scaling_active = true,
        .curve = sc::ScaleCurve::Overdrive,
    });
    CHECK(boss_debuff >= sc::kDebuffCapBoss);
    CHECK(boss_debuff < 0);

    // Spell crit chance bounded and damage applies crit multiplier.
    const std::int32_t crit_pct = sc::EvalSpellCritChancePct({
        .base_pct = 5,
        .caster_int = 250,
        .target_int = 80,
        .caster_phys_crit = 12,
        .is_party = true,
        .curve = sc::ScaleCurve::Overdrive,
        .rng_bonus_pct = 2,
    });
    CHECK(crit_pct > 5);
    CHECK(crit_pct <= sc::kSpellCritMaxNonGuaranteedPct);
    CHECK(sc::ApplySpellCritDamage(200, sc::kDamageCapUncapped, 190) == 380);

    // Economy, reward, hazard, regen, PRD/learn/steal/escape, and harmonic speed.
    CHECK(sc::ScaleEconomyPrice(
              {.kind = sc::EconomyKind::ApCost, .value = 20, .percent = 100, .curve_mult = 0.5}) ==
          10);
    CHECK(sc::ScaleHazardDamage({.value = 40,
                                 .max_hp = 4000,
                                 .enemy_scaling_active = true,
                                 .is_party = true,
                                 .edge_setting_pct = 100}) > 40);
    CHECK(sc::EvalPityThreshold(10, 256, 5, 20, 10) == 110);
    CHECK(sc::EvalPityThreshold(10, 256, 10, 20, 10) == 256);
    CHECK(sc::ApplyLearnRatePercent(16, 200) == 8);
    int accum = 0;
    int sum = 0;
    for (int i = 0; i < 8; ++i)
    {
        sum += sc::SelectHarmonicSpeedIndex(4, 150, accum, 1, 5);
    }
    CHECK(sum > 32);
}

TEST_CASE("DragonApTurnState and DragonTrialDirectorState FSMs")
{
    const ScopedScalingReset guard;
    sc::DragonApTurnState ap_state{};
    const auto res_net = ap_state.ResolveUpkeep(1, 50, 10, -14);
    CHECK(res_net.upkeep_cost == 0);
    // Same-round idempotency preserves upkeep_cost and deferred_regen.
    const auto res_idemp = ap_state.ResolveUpkeep(1, 50, 10, -2);
    CHECK(res_idemp.upkeep_cost == 0);
    const auto regen = ap_state.ConsumeRegenHook(1, false, 0);
    CHECK(regen.handled);
    CHECK(regen.value == -4);

    // Revert is never masked by positive regen.
    const auto res_revert = ap_state.ResolveUpkeep(2, 4, 5, -10);
    CHECK(res_revert.upkeep_cost == 5);
    CHECK(res_revert.clear_regen_acc);
    const auto after_revert = ap_state.ConsumeRegenHook(2, false, 0);
    CHECK(after_revert.handled);
    CHECK(after_revert.clear_regen_acc);
    CHECK(after_revert.value == 0);

    // Negative regen (drain) clamps to post-upkeep AP and never forces premature revert.
    const auto res_drain = ap_state.ResolveUpkeep(3, 10, 8, 5);
    CHECK(res_drain.upkeep_cost == 10);
    CHECK(!res_drain.clear_regen_acc);
    const auto after_drain = ap_state.ConsumeRegenHook(3, false, 0);
    CHECK(after_drain.handled);
    CHECK(!after_drain.clear_regen_acc);
    CHECK(after_drain.value == 0);

    // Free dragon upkeep (0) with negative drain never reverts at low or zero AP.
    const auto res_free_drain = ap_state.ResolveUpkeep(4, 2, 0, 5);
    CHECK(res_free_drain.upkeep_cost == 2);
    CHECK(!res_free_drain.clear_regen_acc);
    const auto res_free_zero = ap_state.ResolveUpkeep(5, 0, 0, 5);
    CHECK(res_free_zero.upkeep_cost == 0);
    CHECK(!res_free_zero.clear_regen_acc);

    // Partial positive offset and exact cancellation leave zero deferred regen.
    const auto res_partial = ap_state.ResolveUpkeep(6, 50, 10, -4);
    CHECK(res_partial.upkeep_cost == 6);
    CHECK(ap_state.ConsumeRegenHook(6, false, 0).value == 0);
    const auto res_exact = ap_state.ResolveUpkeep(7, 50, 10, -10);
    CHECK(res_exact.upkeep_cost == 0);
    CHECK(ap_state.ConsumeRegenHook(7, false, 0).value == 0);

    // FormReverted (mid-turn KO revert) suppresses regen on that round without caching 0 upkeep
    // if the battler re-transforms in a scripted fight on the same round number.
    ap_state.OnReverted(8);
    CHECK(!ap_state.HasResolvedRound(8));
    const auto form_rev = ap_state.ConsumeRegenHook(8, false, 0);
    CHECK(form_rev.handled);
    CHECK(form_rev.clear_regen_acc);
    CHECK(form_rev.value == 0);
    const auto res_after_form_rev = ap_state.ResolveUpkeep(8, 30, 10, 0);
    CHECK(res_after_form_rev.upkeep_cost == 10);

    sc::DragonTrialDirectorState dir{};
    dir.baseline_tier = 2;
    dir.active_tier = 2;
    const sc::DirectorBattleSample stomp{.turns = 1, .avg_party_hp_pct = 98, .ko_count = 0};
    for (int i = 0; i < 6; ++i)
    {
        sc::StepDragonTrialDirector(dir, sc::kDirectorStandard, stomp);
    }
    CHECK(dir.active_tier > 2);
    const int peak_tier = dir.active_tier;
    const sc::DirectorBattleSample wipe{
        .turns = 12, .avg_party_hp_pct = 5, .ko_count = 3, .party_wiped = true};
    for (int i = 0; i < 4; ++i)
    {
        sc::StepDragonTrialDirector(dir, sc::kDirectorStandard, wipe);
    }
    CHECK(dir.active_tier < peak_tier);

    // Linear-JRPG mechanics: clean story-boss milestone escalates, Camp/Inn rest relaxes elevated
    // tier toward baseline (never below), wipe bypasses cooldown immediately, AP attrition eases
    // pressure, dungeon chain increments until rest, and chapter change decays drift.
    sc::DragonTrialDirectorState jrpg{};
    jrpg.baseline_tier = 2;
    jrpg.active_tier = 2;
    const sc::DirectorBattleSample boss_clean{
        .turns = 8, .avg_party_hp_pct = 80, .avg_party_ap_pct = 60, .ko_count = 0, .is_boss = true};
    sc::StepDragonTrialDirector(jrpg, sc::kDirectorStandard, boss_clean);
    CHECK(jrpg.dungeon_chain == 1);
    CHECK(jrpg.tension >= 45);
    sc::StepDragonTrialDirector(jrpg, sc::kDirectorStandard, stomp);
    CHECK(jrpg.active_tier == 3);
    CHECK(jrpg.cooldown_battles == sc::kDirectorCooldownBattles);

    // Wipe bypasses cooldown immediately so a boss wall never stalls behind cooldown.
    sc::StepDragonTrialDirector(jrpg, sc::kDirectorStandard, wipe);
    CHECK(jrpg.active_tier == 2);
    CHECK(jrpg.dungeon_chain == 0);

    // Camp/Inn rest relaxes elevated active_tier by rest_relax_steps toward baseline, clamped at
    // baseline.
    jrpg.active_tier = 4;
    jrpg.dungeon_chain = 5;
    jrpg.tension = 30;
    sc::OnDirectorPartyRest(jrpg, sc::kDirectorStandard);
    CHECK(jrpg.active_tier == 3);
    CHECK(jrpg.dungeon_chain == 0);
    CHECK(jrpg.tension == 0);
    jrpg.active_tier = 2;
    sc::OnDirectorPartyRest(jrpg, sc::kDirectorStandard);
    CHECK(jrpg.active_tier == 2);

    // Low-AP + mid-HP corridor attrition yields negative strain delta.
    const sc::DirectorBattleSample ap_drain{
        .turns = 6, .avg_party_hp_pct = 55, .avg_party_ap_pct = 15, .ko_count = 0};
    CHECK(sc::EvalDirectorBattleDelta(ap_drain) < 0);

    // Grueling boss win (high turns, no KO, healthy HP) must keep negative delta instead of
    // inverting into a boss_clean escalation.
    sc::DragonTrialDirectorState grueling_boss{};
    grueling_boss.baseline_tier = 2;
    grueling_boss.active_tier = 2;
    const sc::DirectorBattleSample boss_grueling{.turns = 20,
                                                 .avg_party_hp_pct = 75,
                                                 .avg_party_ap_pct = 50,
                                                 .ko_count = 0,
                                                 .is_boss = true};
    sc::StepDragonTrialDirector(grueling_boss, sc::kDirectorStandard, boss_grueling);
    CHECK(grueling_boss.tension < 0);

    // EnterDirectorShift must not pass min > max to std::clamp when baseline exceeds max_tier.
    sc::ScalingConfig tight_cfg = sc::DefaultScalingConfig();
    tight_cfg.dragon_tier.max_tier = 2;
    sc::DragonTrialDirectorState clamped{};
    clamped.baseline_tier = 10;
    clamped.active_tier = 10;
    sc::EnterDirectorShift(clamped, sc::kDirectorStandard, -1, sc::DirectorPhase::Relief,
                           &tight_cfg);
    CHECK(clamped.active_tier >= sc::kWorldTierMin);
    CHECK(clamped.active_tier <= sc::kWorldTierMax);

    // Chapter change clears streaks/tension and pulls drift 1 step toward baseline.
    jrpg.active_tier = 5;
    jrpg.tension = 40;
    sc::OnDirectorChapterChange(jrpg, sc::kDirectorStandard);
    CHECK(jrpg.active_tier == 4);
    CHECK(jrpg.tension == 0);
    CHECK(jrpg.phase == sc::DirectorPhase::Calibrating);
}

TEST_CASE("scaling_toml codec: lossless round-trip, strict validation, and zero bypasses")
{
    const ScopedScalingReset guard;

    // 1. Round-trip completeness: Parse(Serialize(DefaultScalingConfig())) ==
    // DefaultScalingConfig().
    const sc::ScalingConfig defaults = sc::DefaultScalingConfig();
    const std::string dumped = sc::SerializeScalingConfigTOML(defaults);
    sc::ParsedScalingBundle roundtrip{};
    std::string err;
    CHECK_MESSAGE(sc::ParseScalingConfigTOML(dumped, defaults, roundtrip, &err), err);
    CHECK(roundtrip.config == defaults);

    // 2. Strict rejection of unknown/misspelled keys, unknown sections, and out-of-range values.
    err.clear();
    CHECK(!sc::ValidateScalingConfigTOML("[unknown_section]\nfoo = 1\n", &err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!sc::ValidateScalingConfigTOML("[dragon_tier]\nhp_bas = 1.1\n", &err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!sc::ValidateScalingConfigTOML("[curves.balanced]\nno_such_knob = 2.0\n", &err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!sc::ValidateScalingConfigTOML("[dragon_tier]\nhp_base = 99.0\n", &err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!sc::ValidateScalingConfigTOML("[[enemies]]\nhp_mult = 2.0\n", &err));
    CHECK(!err.empty());

    // 3. Proof that EVERY formerly-bypassed knob takes live effect through the evaluators.
    const std::string_view full_mod = R"(
[curves.balanced]
ap_cost_mult = 0.50
dragon_ap_mult = 0.50
item_effect_mult = 2.0
weapon_effect_mult = 2.5
regen_mult = 2.0
weakness_mult = 1.50
formation_synergy_pct = 25
spell_crit_dmg_pct = 250
player_growth_pct = 150

[director.standard]
max_drift = 1
escalate_tension = 30
stomp_threshold = 1

[enemy_reference]
mid_slope = 0.80

[combat]
dt_debuff_per_tier = 0.10

[[enemies]]
all = true
hp_mult = 1.5
level_offset = 3

[[enemies]]
family = "dragon"
hp_mult = 2.0

[[enemies]]
id = 42
power_mult = 1.5

[[enemies]]
encounter_id = 77
exp_mult = 3.0
)";
    sc::ParsedScalingBundle parsed{};
    CHECK_MESSAGE(sc::ParseScalingConfigTOML(full_mod, defaults, parsed, &err), err);
    sc::ApplyParsedScalingBundle(parsed, true);

    const sc::ScalingConfig& active = sc::ActiveScalingConfig();
    CHECK(active.Curve(sc::ScaleCurve::Balanced).ap_cost_mult == doctest::Approx(0.50));
    CHECK(active.Curve(sc::ScaleCurve::Balanced).dragon_ap_mult == doctest::Approx(0.50));
    CHECK(active.SpellCritDamagePct(true, sc::ScaleCurve::Balanced) == 250);

    // item_effect_mult & weapon_effect_mult
    const sc::ItemScaleRequest item_req{
        .value = 100,
        .kind = sc::ItemEffectKind::Damage,
        .source = sc::ItemUseSource::Consumable,
        .user_int = 100,
        .defender_int = 100,
        .magic_int_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    };
    sc::ItemScaleRequest item_def = item_req;
    item_def.config = &defaults;
    CHECK(sc::ScaleItemEffect(item_req) > sc::ScaleItemEffect(item_def));
    sc::ItemScaleRequest weap_req = item_req;
    weap_req.source = sc::ItemUseSource::WeaponEffect;
    CHECK(sc::ScaleItemEffect(weap_req) > sc::ScaleItemEffect(item_req));

    // regen_mult, weakness_mult, formation_synergy_pct, player_growth_pct
    CHECK(sc::ScaleEquipRegen(20, 800, 0, sc::ScaleCurve::Balanced) >
          sc::ScaleEquipRegen(20, 800, 0, sc::ScaleCurve::Balanced, 0, &defaults));
    CHECK(sc::EvalElementalPropertyScalePct(150, true, false, false, sc::ScaleCurve::Balanced) >
          sc::EvalElementalPropertyScalePct(150, true, false, false, sc::ScaleCurve::Balanced,
                                            &defaults));
    CHECK(sc::EvalFormationCurveBonusPct(static_cast<int>(sc::BattleFormationId::Attack), 0, true,
                                         sc::FormationBonusKind::Offense,
                                         sc::ScaleCurve::Balanced) == 125);
    CHECK(sc::ScalePlayerLevelUpGain(10, sc::ScaleCurve::Balanced) >
          sc::ScalePlayerLevelUpGain(10, sc::ScaleCurve::Balanced, 0, &defaults));

    // director.standard.max_drift = 1 caps escalation to baseline + 1.
    sc::DragonTrialDirectorState dir{.baseline_tier = 2, .active_tier = 2};
    const sc::DirectorBattleSample stomp{.turns = 1, .avg_party_hp_pct = 99, .ko_count = 0};
    for (int i = 0; i < 12; ++i)
    {
        sc::StepDragonTrialDirector(dir, sc::kDirectorStandard, stomp);
    }
    CHECK(dir.active_tier == 3);

    // enemy_reference.mid_slope & combat.dt_debuff_per_tier
    CHECK(sc::EvalLevelRatio(80, 40, 1.0) > sc::EvalLevelRatio(80, 40, 1.0, &defaults));
    const sc::StatChangeScaleRequest debuff_req{
        .delta = -20,
        .atk_int = 100,
        .def_int = 100,
        .is_party_caster = true,
        .scaling_active = true,
        .curve = sc::ScaleCurve::Balanced,
        .world_tier = 10,
    };
    sc::StatChangeScaleRequest debuff_def = debuff_req;
    debuff_def.config = &defaults;
    CHECK(sc::EvalStatChangeDelta(debuff_req) < sc::EvalStatChangeDelta(debuff_def));

    // 4-scope [[enemies]] composition: global -> family -> id -> encounter_id + level_offset.
    const sc::EnemyScalingOverride ovr =
        sc::ResolveEnemyScalingOverride(42, 77, sc::EnemyFamily::Dragon);
    CHECK(ovr.active);
    CHECK(ovr.hp_mult == doctest::Approx(3.0));
    CHECK(ovr.power_mult == doctest::Approx(1.5));
    CHECK(ovr.exp_mult == doctest::Approx(3.0));
    CHECK(ovr.level_offset == 3);
}

TEST_CASE("EvalTurnRegenRateBp and EvalTurnRegenPerRound: party, Peco, enemy anti-sponge, TOML")
{
    const ScopedScalingReset guard;

    // Zero battle_regen_percent yields strictly 0 per-round regen.
    CHECK(sc::EvalTurnRegenPerRound(
              2000,
              {.raw_stat = 120, .battle_regen_percent = 0, .is_party = true, .is_hp = true}) == 0);

    // Party healing vs drain, Peco 110% heal / 90% drain bonus, and Refuge formation boost.
    const sc::TurnRegenRequest party_heal{
        .raw_stat = 120,
        .battle_regen_percent = 100,
        .is_party = true,
        .is_hp = true,
        .healing = true,
        .is_peco = false,
        .curve = sc::ScaleCurve::Balanced,
        .world_tier = 2,
    };
    sc::TurnRegenRequest peco_heal = party_heal;
    peco_heal.is_peco = true;
    sc::TurnRegenRequest refuge_heal = party_heal;
    refuge_heal.formation_mult_pct = 112;
    CHECK(sc::EvalTurnRegenRateBp(peco_heal) > sc::EvalTurnRegenRateBp(party_heal));
    CHECK(sc::EvalTurnRegenRateBp(refuge_heal) > sc::EvalTurnRegenRateBp(party_heal));
    CHECK(sc::EvalTurnRegenPerRound(1500, party_heal) > 0);

    sc::TurnRegenRequest party_drain = party_heal;
    party_drain.healing = false;
    sc::TurnRegenRequest peco_drain = party_drain;
    peco_drain.is_peco = true;
    CHECK(sc::EvalTurnRegenRateBp(peco_drain) < sc::EvalTurnRegenRateBp(party_drain));
    CHECK(sc::EvalTurnRegenPerRound(1500, party_drain) < 0);

    // Enemy anti-sponge: normal enemy < party, boss enemy < normal enemy.
    const sc::TurnRegenRequest normal_enemy{
        .raw_stat = 120,
        .battle_regen_percent = 100,
        .is_party = false,
        .is_hp = true,
        .healing = true,
        .is_boss = false,
        .curve = sc::ScaleCurve::Balanced,
    };
    sc::TurnRegenRequest boss_enemy = normal_enemy;
    boss_enemy.is_boss = true;
    const std::uint64_t party_bp = sc::EvalTurnRegenRateBp(party_heal);
    const std::uint64_t normal_bp = sc::EvalTurnRegenRateBp(normal_enemy);
    const std::uint64_t boss_bp = sc::EvalTurnRegenRateBp(boss_enemy);
    CHECK(normal_bp < party_bp);
    CHECK(boss_bp < normal_bp);
    CHECK(sc::EvalTurnRegenPerRound(10000, boss_enemy) <
          sc::EvalTurnRegenPerRound(10000, normal_enemy));

    // TOML round-trip of enemy_turn_regen_normal_factor and enemy_turn_regen_boss_factor.
    const std::string_view regen_toml = R"(
[combat]
enemy_turn_regen_normal_factor = 0.50
enemy_turn_regen_boss_factor = 0.12
)";
    sc::ParsedScalingBundle parsed{};
    std::string err;
    CHECK_MESSAGE(sc::ParseScalingConfigTOML(regen_toml, sc::DefaultScalingConfig(), parsed, &err),
                  err);
    CHECK(parsed.config.combat.enemy_turn_regen_normal_factor == doctest::Approx(0.50));
    CHECK(parsed.config.combat.enemy_turn_regen_boss_factor == doctest::Approx(0.12));
    sc::TurnRegenRequest boss_custom = boss_enemy;
    boss_custom.config = &parsed.config;
    CHECK(sc::EvalTurnRegenRateBp(boss_custom) < boss_bp);

    const std::string dumped = sc::SerializeScalingConfigTOML(parsed.config);
    sc::ParsedScalingBundle roundtrip{};
    CHECK_MESSAGE(sc::ParseScalingConfigTOML(dumped, sc::DefaultScalingConfig(), roundtrip, &err),
                  err);
    CHECK(roundtrip.config == parsed.config);
}

TEST_CASE("unified asymptotic physical and INT/spell crit scaling and catch-up")
{
    const ScopedScalingReset guard;

    // Guaranteed 100% crit stays strictly 100%.
    CHECK(sc::EvalPhysicalCritChancePct({.raw_chance = 100, .atk_agi = 50, .is_party = true}) ==
          100);
    CHECK(sc::EvalSpellCritChancePct({.base_pct = 100, .caster_int = 50, .is_party = true}) == 100);

    // Extreme AGI/INT/DT non-guaranteed crits stay strictly <= 40% (no "always crit" spam).
    const std::int32_t extreme_phys = sc::EvalPhysicalCritChancePct({
        .raw_chance = 25,
        .atk_agi = 999,
        .def_agi = 10,
        .crit_agi_scaling = 300,
        .is_party = true,
        .curve = sc::ScaleCurve::Overdrive,
        .world_tier = 20,
        .rng_bonus_pct = 3,
    });
    const std::int32_t extreme_spell = sc::EvalSpellCritChancePct({
        .base_pct = 20,
        .caster_int = 999,
        .target_int = 10,
        .caster_phys_crit = 15,
        .is_party = true,
        .curve = sc::ScaleCurve::Overdrive,
        .rng_bonus_pct = 18,
    });
    CHECK(extreme_phys <= 40);
    CHECK(extreme_phys >= 26);
    CHECK(extreme_spell <= 40);
    CHECK(extreme_spell >= 26);

    // Monotonic scaling with AGI, INT, and Dragon Tier.
    const std::int32_t phys_lo = sc::EvalPhysicalCritChancePct({
        .raw_chance = 8,
        .atk_agi = 40,
        .def_agi = 40,
        .crit_agi_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Dynamic,
        .world_tier = 0,
    });
    const std::int32_t phys_hi = sc::EvalPhysicalCritChancePct({
        .raw_chance = 8,
        .atk_agi = 220,
        .def_agi = 80,
        .crit_agi_scaling = 100,
        .is_party = true,
        .curve = sc::ScaleCurve::Dynamic,
        .world_tier = 10,
    });
    CHECK(phys_hi > phys_lo);

    const std::int32_t spell_lo = sc::EvalSpellCritChancePct({
        .base_pct = 5,
        .caster_int = 40,
        .target_int = 40,
        .caster_phys_crit = 5,
        .is_party = true,
        .curve = sc::ScaleCurve::Dynamic,
        .rng_bonus_pct = 0,
    });
    const std::int32_t spell_hi = sc::EvalSpellCritChancePct({
        .base_pct = 5,
        .caster_int = 220,
        .target_int = 80,
        .caster_phys_crit = 8,
        .is_party = true,
        .curve = sc::ScaleCurve::Dynamic,
        .rng_bonus_pct = sc::EvalWorldTierProfile(10).party_crit_bonus_pct,
    });
    CHECK(spell_hi > spell_lo);

    // Mid/late-game INT/spell crit catches up within <= 5% of physical crit.
    CHECK(std::abs(phys_hi - spell_hi) <= 5);

    // TOML round-trip of crit_soft_knee_pct and max_non_guaranteed_crit_pct.
    const std::string_view crit_toml = R"(
[combat]
crit_soft_knee_pct = 18
max_non_guaranteed_crit_pct = 35
)";
    sc::ParsedScalingBundle parsed{};
    std::string err;
    CHECK_MESSAGE(sc::ParseScalingConfigTOML(crit_toml, sc::DefaultScalingConfig(), parsed, &err),
                  err);
    CHECK(parsed.config.combat.crit_soft_knee_pct == 18);
    CHECK(parsed.config.combat.max_non_guaranteed_crit_pct == 35);
    const std::int32_t capped = sc::EvalPhysicalCritChancePct({
        .raw_chance = 25,
        .atk_agi = 999,
        .def_agi = 10,
        .crit_agi_scaling = 300,
        .is_party = true,
        .curve = sc::ScaleCurve::Overdrive,
        .world_tier = 20,
        .rng_bonus_pct = 3,
        .config = &parsed.config,
    });
    CHECK(capped <= 35);
    const std::string dumped_crit = sc::SerializeScalingConfigTOML(parsed.config);
    sc::ParsedScalingBundle rt_crit{};
    CHECK_MESSAGE(
        sc::ParseScalingConfigTOML(dumped_crit, sc::DefaultScalingConfig(), rt_crit, &err), err);
    CHECK(rt_crit.config == parsed.config);
}

TEST_CASE("INT vs Physical rebalance caps, half-k, and spell crit multipliers")
{
    const ScopedScalingReset guard;
    static_assert(sc::kSkillPwrHalfK == 190.0);
    static_assert(sc::kMagicIntHalfK == 250.0);

    constexpr std::array<double, 5> kExpectedSkillCaps = {28.0, 36.0, 48.0, 52.0, 78.0};
    constexpr std::array<double, 5> kExpectedMagicCaps = {26.0, 23.0, 30.0, 32.0, 50.0};
    constexpr std::array<std::int64_t, 5> kExpectedSpellCritDmg = {150, 145, 150, 155, 165};

    for (std::size_t i = 0U; i < sc::kScaleCurveProfiles.size(); ++i)
    {
        const auto& prof = sc::kScaleCurveProfiles[i];
        CHECK(prof.skill_cap_pct == doctest::Approx(kExpectedSkillCaps[i]));
        CHECK(prof.magic_cap_pct == doctest::Approx(kExpectedMagicCaps[i]));
        CHECK(prof.skill_cap_pct > prof.magic_cap_pct);
        CHECK(prof.spell_crit_dmg_pct == kExpectedSpellCritDmg[i]);
    }

    // Physical fighters (high PWR/AGI, modest INT) are strongly incentivized to use physical
    // attacks/skills over magic across all modern curves.
    const sc::CombatStatBlock fighter{.max_hp = 1400,
                                      .power = 260,
                                      .defense = 140,
                                      .agility = 120,
                                      .intelligence = 120,
                                      .level = 55};
    const sc::CombatStatBlock target{.max_hp = 2000,
                                     .power = 100,
                                     .defense = 110,
                                     .agility = 80,
                                     .intelligence = 110,
                                     .level = 55};
    for (const auto curve : {sc::ScaleCurve::Balanced, sc::ScaleCurve::Dynamic,
                             sc::ScaleCurve::Challenge, sc::ScaleCurve::Overdrive})
    {
        const std::int64_t phys_dmg = sc::ScaleAbilityDamage({
            .value = 1000,
            .category = sc::AbilityScaleCategory::PhysicalAttack,
            .attacker = fighter,
            .defender = target,
            .skill_pwr_scaling = 100,
            .is_party = true,
            .curve = curve,
        });
        const std::int64_t magic_dmg = sc::ScaleAbilityDamage({
            .value = 1000,
            .category = sc::AbilityScaleCategory::MagicAttack,
            .attacker = fighter,
            .defender = target,
            .magic_int_scaling = 100,
            .is_party = true,
            .curve = curve,
        });
        CHECK(phys_dmg > magic_dmg + 120);
    }
}

TEST_CASE("dynamic randomized enemy pack chances and reinforcements per Dragon Tier")
{
    const ScopedScalingReset guard;

    // Adaptive spawn chances grow monotonically from DT 0 to DT 20 without ever saturating slots
    // 3..7 to 16/16.
    auto prev = sc::ComputeEncounterSpawnChances(0, 0, 0, 30, 0, sc::kEnemyPackAdaptive);
    CHECK(prev == sc::kRetailEncounterSpawnChances);
    for (int wt = 1; wt <= sc::kWorldTierMax; ++wt)
    {
        const auto cur = sc::ComputeEncounterSpawnChances(0, 0, 0, 30, wt, sc::kEnemyPackAdaptive);
        CHECK(cur[0] == 16U);
        CHECK(cur[1] == 16U);
        CHECK(cur[2] == 16U);
        for (std::size_t slot = 3U; slot < sc::kEncounterSlotCount; ++slot)
        {
            CHECK(cur[slot] >= prev[slot]);
            CHECK(cur[slot] < 16U);
        }
        prev = cur;
    }

    // Off and Adaptive+DT0 always roll 0 reinforcements.
    for (std::uint64_t seed = 0U; seed < 16U; ++seed)
    {
        CHECK(sc::RollDynamicReinforcementCount(0, 0, 0, 30, 20, sc::kEnemyPackOff, seed) == 0);
        CHECK(sc::RollDynamicReinforcementCount(0, 0, 0, 30, 0, sc::kEnemyPackAdaptive, seed) == 0);
    }

    // Deterministic for identical seed, varied across seeds (never always maxed), and higher mean
    // at DT 20 than DT 1.
    int sum_dt1 = 0;
    int sum_dt20 = 0;
    for (const int wt : {5, 10, 15, 20})
    {
        std::array<int, 4> counts{};
        for (std::uint64_t seed = 0U; seed < 100U; ++seed)
        {
            const int r1 =
                sc::RollDynamicReinforcementCount(0, 0, 0, 30, wt, sc::kEnemyPackAdaptive, seed);
            const int r2 =
                sc::RollDynamicReinforcementCount(0, 0, 0, 30, wt, sc::kEnemyPackAdaptive, seed);
            CHECK(r1 == r2);
            CHECK(r1 >= 0);
            CHECK(r1 <= 3);
            if (r1 >= 0 && r1 <= 3)
            {
                ++counts[static_cast<std::size_t>(r1)];
            }
            if (wt == 20)
            {
                sum_dt20 += r1;
            }
        }
        int distinct = 0;
        for (int c : counts)
        {
            if (c > 0)
            {
                ++distinct;
            }
        }
        CHECK(distinct >= 3);
    }
    for (std::uint64_t seed = 0U; seed < 100U; ++seed)
    {
        sum_dt1 += sc::RollDynamicReinforcementCount(0, 0, 0, 30, 1, sc::kEnemyPackAdaptive, seed);
    }
    CHECK(sum_dt20 > sum_dt1);
}

TEST_CASE("EvalEffectivePartyLevel: outlier safety, monotonicity, and modded party sizes")
{
    // Empty, invalid, solo, uniform, and balanced spread preserve expected baselines.
    CHECK(sc::EvalEffectivePartyLevel({}) == 1);
    const std::array<int, 2> zero_neg = {0, -5};
    CHECK(sc::EvalEffectivePartyLevel(zero_neg) == 1);
    const std::array<int, 1> solo = {42};
    CHECK(sc::EvalEffectivePartyLevel(solo) == 42);
    const std::array<int, 3> uniform = {30, 30, 30};
    CHECK(sc::EvalEffectivePartyLevel(uniform) == 30);
    const std::array<int, 3> balanced = {10, 20, 30};
    CHECK(sc::EvalEffectivePartyLevel(balanced) == 20);

    // One overleveled carry + two underleveled allies never spikes enemies into one-shot range.
    const std::array<int, 3> carry_50 = {50, 10, 10};
    CHECK(sc::EvalEffectivePartyLevel(carry_50) >= 10);
    CHECK(sc::EvalEffectivePartyLevel(carry_50) <= 15);
    const std::array<int, 3> carry_99 = {99, 10, 10};
    CHECK(sc::EvalEffectivePartyLevel(carry_99) >= 10);
    CHECK(sc::EvalEffectivePartyLevel(carry_99) <= 15);
    const std::array<int, 3> carry_lv1 = {80, 1, 1};
    CHECK(sc::EvalEffectivePartyLevel(carry_lv1) >= 1);
    CHECK(sc::EvalEffectivePartyLevel(carry_lv1) <= 6);
    const std::array<int, 3> carry_255 = {255, 15, 15};
    CHECK(sc::EvalEffectivePartyLevel(carry_255) >= 15);
    CHECK(sc::EvalEffectivePartyLevel(carry_255) <= 21);

    // Two-member carry and two-high + one-low recruit.
    const std::array<int, 2> duo_carry = {10, 50};
    CHECK(sc::EvalEffectivePartyLevel(duo_carry) >= 10);
    CHECK(sc::EvalEffectivePartyLevel(duo_carry) <= 16);
    const std::array<int, 3> two_high_one_low = {10, 50, 50};
    const int two_high_eff = sc::EvalEffectivePartyLevel(two_high_one_low);
    CHECK(two_high_eff >= 35);
    CHECK(two_high_eff <= 40);

    // Modded 4/5/6-member parties and >64-member zero-alloc binary-search path.
    const std::array<int, 4> mod4 = {99, 12, 14, 15};
    CHECK(sc::EvalEffectivePartyLevel(mod4) <= 18);
    const std::array<int, 5> mod5 = {99, 99, 15, 15, 15};
    CHECK(sc::EvalEffectivePartyLevel(mod5) <= 21);
    const std::array<int, 6> mod6 = {10, 12, 14, 16, 80, 99};
    CHECK(sc::EvalEffectivePartyLevel(mod6) <= 19);
    std::vector<int> mod70(65U, 15);
    mod70.insert(mod70.end(), 5U, 99);
    CHECK(sc::EvalEffectivePartyLevel(mod70) >= 15);
    CHECK(sc::EvalEffectivePartyLevel(mod70) <= 18);

    // Monotonicity: raising any member's level never lowers the effective party level.
    int prev = 0;
    for (int mid = 10; mid <= 50; ++mid)
    {
        const std::array<int, 3> p = {10, mid, 50};
        const int cur = sc::EvalEffectivePartyLevel(p);
        CHECK(cur >= prev);
        prev = cur;
    }
    prev = 0;
    for (int hi = 10; hi <= 255; hi += 5)
    {
        const std::array<int, 3> p = {10, 10, hi};
        const int cur = sc::EvalEffectivePartyLevel(p);
        CHECK(cur >= prev);
        prev = cur;
    }
}
