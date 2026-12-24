#include "../formulas/calc_abilities.h"
#include "../formulas/calc_rules.h"
#include "rewards.h"
#include "rewards_internal.h"
#include "runtime/scaling_constants.h"
#include "runtime/scaling_math.h"
#include "runtime/scaling_system.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
extern "C"
{
#include "game/character.h"
#include "game/game.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "audio/se.h"
#include "battle/records.h"
#include "common/util.h"
#include "match/bss_aliases.h"
#include "slus/exports.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <platform/native/types.h>
}
#include "menu/save_data.h"

void NoteEncounterTurnEnd() noexcept;

static uint64_t s_battle_hp_regen_acc[COMBATANT_COUNT] = {0};
static uint64_t s_battle_ap_regen_acc[COMBATANT_COUNT] = {0};
static int32_t s_dragon_ap_handled_round[BATTLE_PARTY_CHARACTERS_COUNT] = {-1, -1, -1};
static int32_t s_dragon_reverted_round[BATTLE_PARTY_CHARACTERS_COUNT] = {-1, -1, -1};
static int64_t s_dragon_deferred_ap_regen[BATTLE_PARTY_CHARACTERS_COUNT] = {0, 0, 0};
static constexpr uint64_t kSpellCritSeed = 0xD6E8FEB86659FD93ULL;
static constexpr uint64_t kSpellCritWeyl = 0x9E3779B97F4A7C15ULL;
static constexpr uint64_t kSpellCritMul1 = 0xBF58476D1CE4E5B9ULL;
static constexpr uint64_t kSpellCritMul2 = 0x94D049BB133111EBULL;
static constexpr unsigned kSpellCritFrameShift = 32U;
static constexpr unsigned kSpellCritActorShift = 16U;
static constexpr unsigned kSpellCritTargetShift = 8U;
static constexpr unsigned kSpellCritMixShift1 = 30U;
static constexpr unsigned kSpellCritMixShift2 = 27U;
static constexpr unsigned kSpellCritMixShift3 = 31U;
static constexpr uint32_t kPartyFirstSeBank = 3U;
static constexpr uint32_t kPartyCastSeIndex = 5U;

struct PrerolledSpellCrit
{
    bool valid = false;
    bool is_crit = false;
    int round = -1;
    int actor = -1;
    int ability_id = -1;
};

static uint64_t s_spell_crit_rng = kSpellCritSeed;
static uint64_t s_spell_crit_seq = 0U;
static bool s_last_hit_spell_crit = false;
static PrerolledSpellCrit s_prerolled_spell_crit{};
static int s_battle_regen_sign = 0;

void ClearPrerolledSpellCrit() noexcept
{
    s_prerolled_spell_crit = {};
}

static void ResetDragonTurnTracking() noexcept
{
    for (int i = 0; i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        s_dragon_ap_handled_round[i] = -1;
        s_dragon_reverted_round[i] = -1;
        s_dragon_deferred_ap_regen[i] = 0;
    }
}

void ResetCombatScalingRuntime()
{
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    ResetDragonTurnTracking();
    s_battle_regen_sign = 0;
    s_spell_crit_rng = kSpellCritSeed;
    s_spell_crit_seq = 0U;
    s_last_hit_spell_crit = false;
    ClearPrerolledSpellCrit();
}

void ResetCombatBattleRegen() noexcept
{
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    ResetDragonTurnTracking();
    s_battle_regen_sign = 0;
}

bool IsPartySlot(int slot)
{
    return slot >= 0 && slot < BATTLE_PARTY_CHARACTERS_COUNT;
}

bool IsValidCombatant(int slot)
{
    return slot >= 0 && slot < COMBATANT_COUNT;
}

const Stats* BattlerStatsFor(int slot)
{
    if (IsPartySlot(slot))
    {
        return &g_Game.members[slot].chr.stats;
    }
    if (slot >= BATTLE_PARTY_CHARACTERS_COUNT && slot < COMBATANT_COUNT)
    {
        return &g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT].stats;
    }
    return nullptr;
}

sc::CombatantSnapshot SnapshotCombatant(int slot) noexcept
{
    sc::CombatantSnapshot snap{};
    if (!IsValidCombatant(slot))
    {
        return snap;
    }
    if (IsPartySlot(slot))
    {
        const Character& chr = g_Game.members[slot].chr;
        snap.level = chr.level;
        snap.hp = chr.hp;
        snap.max_hp = chr.stats.max_hp;
        snap.ap = chr.ap;
        snap.max_ap = chr.stats.max_ap;
        snap.power = chr.stats.power;
        snap.defense = chr.stats.defense;
        snap.agility = chr.stats.agility;
        snap.intelligence = chr.stats.intelligence;
        snap.is_party = true;
        return snap;
    }
    const EnemyBattler& enemy = g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT];
    snap.level = enemy.level;
    snap.hp = enemy.hp;
    snap.max_hp = enemy.stats.max_hp;
    snap.ap = enemy.ap;
    snap.max_ap = enemy.stats.max_ap;
    snap.power = enemy.stats.power;
    snap.defense = enemy.stats.defense;
    snap.agility = enemy.stats.agility;
    snap.intelligence = enemy.stats.intelligence;
    snap.is_party = false;
    return snap;
}

int64_t FindPartyMaxHpByCharId(int character_id) noexcept
{
    for (const auto& member : g_Game.members)
    {
        if (member.chr.character_id == static_cast<u8>(character_id) && member.chr.stats.max_hp > 0)
        {
            return member.chr.stats.max_hp;
        }
    }
    const int slot = CharacterSlotFromID(character_id);
    if (slot >= 0 && slot < CHAR_INDEX_COUNT && g_SaveData.characters[slot].stats.max_hp > 0)
    {
        return g_SaveData.characters[slot].stats.max_hp;
    }
    if (g_Game.current != nullptr && g_Game.current->chr.stats.max_hp > 0)
    {
        return g_Game.current->chr.stats.max_hp;
    }
    return 0;
}

sc::ScaleCurve ActiveScaleCurve() noexcept
{
    return static_cast<sc::ScaleCurve>(
        std::clamp<int32_t>(s_options.scaling_curve, 0, sc::kMaxScaleCurve));
}

int32_t ExtraPlayerEdgePct() noexcept
{
    return s_options.rng_mode == kRngModeLucky ? kLuckyExtraEdgePct : 0;
}

bool OverdriveScalingActive() noexcept
{
    return s_options.overdrive_scaling != 0U;
}

int32_t ComebackBonusForSlot(int slot)
{
    if (!IsPartySlot(slot))
    {
        return 0;
    }
    return sc::EvalComebackBonusPct(g_Game.members[slot].chr.hp,
                                    g_Game.members[slot].chr.stats.max_hp, true, ActiveScaleCurve(),
                                    OverdriveScalingActive());
}

int32_t EffectiveMagicScaling()
{
    return s_options.magic_int_scaling;
}

std::int32_t CombatantLevelFor(int slot) noexcept
{
    if (!IsValidCombatant(slot))
    {
        return 0;
    }
    if (IsPartySlot(slot))
    {
        return static_cast<std::int32_t>(g_Game.members[slot].chr.level);
    }
    const int enemy_slot = slot - BATTLE_PARTY_CHARACTERS_COUNT;
    return s_enemy_effective_level[enemy_slot] > 0 ? s_enemy_effective_level[enemy_slot]
                                                   : s_enemy_native_level[enemy_slot];
}

struct HitHookContext
{
    int attacker = 0;
    int defender = 0;
    bool modern_rng = false;
    bool lucky_rng = false;
    bool scaling_active = false;
};

std::int64_t EvalEvadeHookValue(std::int64_t value, const HitHookContext& ctx,
                                const Stats* atk_stats, const Stats* def_stats) noexcept
{
    const std::int64_t atk_agi =
        atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->agility) : 0;
    const std::int64_t def_agi =
        def_stats != nullptr ? static_cast<std::int64_t>(def_stats->agility) : 0;
    const std::int64_t atk_acc =
        atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->accuracy) : sc::kPercent;
    const std::int64_t evade_pct = sc::EvalPhysicalEvadeChancePct({
        .raw_evasion = value >= 0 ? (value + 1) : 0,
        .atk_agi = atk_agi,
        .def_agi = def_agi,
        .atk_accuracy = atk_acc,
        .is_party_defender = IsPartySlot(ctx.defender),
        .modern_rng = ctx.modern_rng,
        .lucky_rng = ctx.lucky_rng,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
    });
    return evade_pct <= 0 ? -1 : (evade_pct - 1);
}

std::int64_t EvalStatusHookValue(std::int64_t value, const HitHookContext& ctx,
                                 const Stats* atk_stats, const Stats* def_stats) noexcept
{
    const std::int64_t atk_int =
        atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->intelligence) : 0;
    const std::int64_t def_int =
        def_stats != nullptr ? static_cast<std::int64_t>(def_stats->intelligence) : 0;
    return sc::EvalStatusAbilityHitChancePct({
        .base_hit_pct = value,
        .atk_int = atk_int,
        .def_int = def_int,
        .resistance_pct = value <= 0 ? 0 : sc::kPercent,
        .same_side_helpful = false,
        .is_party_caster = IsPartySlot(ctx.attacker),
        .modern_rng = ctx.modern_rng,
        .lucky_rng = ctx.lucky_rng,
        .curve = ActiveScaleCurve(),
    });
}

static std::int64_t EvalPhysicalHitHookValue(std::int64_t value, const HitHookContext& ctx,
                                             const Stats* atk_stats, const Stats* def_stats)
{
    return sc::EvalPhysicalHitChancePct({
        .raw_accuracy = value,
        .atk_agi = atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->agility) : 0,
        .def_agi = def_stats != nullptr ? static_cast<std::int64_t>(def_stats->agility) : 0,
        .def_evasion = def_stats != nullptr ? static_cast<std::int64_t>(def_stats->evasion) : 0,
        .atk_level = CombatantLevelFor(ctx.attacker),
        .def_level = CombatantLevelFor(ctx.defender),
        .is_party_attacker = IsPartySlot(ctx.attacker),
        .modern_rng = ctx.modern_rng,
        .lucky_rng = ctx.lucky_rng,
        .curve = ActiveScaleCurve(),
    });
}

static std::int64_t EvalStatChangeDeltaHookValue(std::int64_t value, const HitHookContext& ctx,
                                                 const Stats* atk_stats, const Stats* def_stats)
{
    const sc::EnemyEncounterTier target_tier = IsPartySlot(ctx.defender)
                                                   ? sc::EnemyEncounterTier::Normal
                                                   : ClassifyEnemyTierForSlot(ctx.defender);
    return sc::EvalStatChangeDelta({
        .delta = value,
        .atk_int = atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->intelligence) : 0,
        .def_int = def_stats != nullptr ? static_cast<std::int64_t>(def_stats->intelligence) : 0,
        .is_party_caster = IsPartySlot(ctx.attacker),
        .is_boss_target = sc::IsBossEncounterTier(target_tier),
        .overdrive_scaling = OverdriveScalingActive(),
        .scaling_active = ctx.scaling_active,
        .tier = target_tier,
        .curve = ActiveScaleCurve(),
        .world_tier = EffectiveWorldTier(),
    });
}

std::int64_t HandleHitChanceHook(std::int64_t value, va_list context)
{
    const int attacker = va_arg(context, int);
    const int defender = va_arg(context, int);
    const auto mode = static_cast<sc::HitChanceMode>(va_arg(context, int));
    const HitHookContext ctx{
        .attacker = attacker,
        .defender = defender,
        .modern_rng = s_options.rng_mode == kRngModeModern,
        .lucky_rng = s_options.rng_mode == kRngModeLucky,
        .scaling_active = s_options.monster_level_scaling > sc::kAreaScalingOff ||
                          EffectiveWorldTier() != sc::kWorldTierNeutral ||
                          s_options.skill_pwr_scaling != 0 || s_options.magic_int_scaling != 0 ||
                          s_options.healing_int_scaling != 0,
    };
    if (!ctx.modern_rng && !ctx.lucky_rng && !ctx.scaling_active)
    {
        return value;
    }
    const Stats* const atk_stats = BattlerStatsFor(attacker);
    const Stats* const def_stats = BattlerStatsFor(defender);
    switch (mode)
    {
    case sc::HitChanceMode::PhysicalOnEnemy:
        return EvalPhysicalHitHookValue(value, ctx, atk_stats, def_stats);
    case sc::HitChanceMode::EvadeOnParty:
        return EvalEvadeHookValue(value, ctx, atk_stats, def_stats);
    case sc::HitChanceMode::Revive:
        return sc::EvalReviveHitChancePct({
            .raw_hit_pct = value,
            .is_party_target = IsPartySlot(defender),
            .modern_rng = ctx.modern_rng,
            .lucky_rng = ctx.lucky_rng,
            .scaling_active = ctx.scaling_active,
            .curve = ActiveScaleCurve(),
        });
    case sc::HitChanceMode::StatusOrAbility:
        return EvalStatusHookValue(value, ctx, atk_stats, def_stats);
    case sc::HitChanceMode::StatChangeDelta:
        return EvalStatChangeDeltaHookValue(value, ctx, atk_stats, def_stats);
    default:
        return value;
    }
}

static double FormationSynergyMult(int actor, int target, sc::FormationBonusKind kind) noexcept
{
    const bool is_def = kind == sc::FormationBonusKind::Defense;
    const int slot = is_def ? target : actor;
    if (!IsPartySlot(slot))
    {
        return 1.0;
    }
    const int64_t pct = sc::EvalFormationCurveBonusPct(static_cast<int>(g_SaveData.party.formation),
                                                       slot, true, kind, ActiveScaleCurve());
    return static_cast<double>(pct) / static_cast<double>(sc::kPercent);
}

static int64_t ApplyFormationSynergy(int64_t value, int actor, int target,
                                     sc::FormationBonusKind kind) noexcept
{
    if (value <= 0)
    {
        return value;
    }
    const double mult = FormationSynergyMult(actor, target, kind);
    return mult == 1.0 ? value : sc::EvalCurveFactor(value, mult, sc::kDamageCapUncapped);
}

int64_t HandleElementResistanceHook(int64_t value, va_list context)
{
    const int battler = va_arg(context, int);
    const auto element_mask = static_cast<uint16_t>(va_arg(context, int));
    const bool is_party = IsPartySlot(battler);
    const bool is_boss = !is_party && sc::IsBossEncounterTier(ClassifyEnemyTierForSlot(battler));
    return sc::ScaleElementResistanceRate(value, element_mask, is_party, is_boss,
                                          ActiveScaleCurve());
}

struct EnemyScalingMeta
{
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = sc::kWorldTierNeutral;
    bool is_boss = false;
    sc::EnemyEncounterTier tier = sc::EnemyEncounterTier::Normal;
    int boss_scaling_mode = sc::kBossScalingNative;
    int party_avg_level = 0;
    int max_level = sc::kMaxLevelRetail;
};

static EnemyScalingMeta PopulateEnemyScalingMeta(int actor) noexcept
{
    const std::optional<ScaledEnemyLevel> enemy = QueryScaledEnemy(actor);
    const sc::EnemyEncounterTier tier = ClassifyCombatantTier(actor);
    return EnemyScalingMeta{
        .enemy_base_level = enemy.has_value() ? enemy->base_level : 0,
        .enemy_effective_level = enemy.has_value() ? enemy->effective_level : 0,
        .world_tier = EffectiveWorldTier(),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    };
}

static sc::ScalingPlan BuildDamageHookPlan(int64_t value, int attacker, int defender)
{
    const sc::CombatantSnapshot atk = SnapshotCombatant(attacker);
    const sc::CombatantSnapshot def = (defender != attacker && IsValidCombatant(defender))
                                          ? SnapshotCombatant(defender)
                                          : sc::CombatantSnapshot{};
    const EnemyScalingMeta meta = PopulateEnemyScalingMeta(attacker);
    return sc::ScalingSystem::BuildAbilityPlan({
        .value = value,
        .category = sc::AbilityScaleCategory::PhysicalAttack,
        .attacker = atk.ToStatBlock(),
        .defender = def.ToStatBlock(),
        .skill_pwr_scaling = s_options.skill_pwr_scaling,
        .enemy_base_level = meta.enemy_base_level,
        .enemy_effective_level = meta.enemy_effective_level,
        .world_tier = meta.world_tier,
        .is_party = atk.is_party,
        .is_boss = meta.is_boss,
        .tier = meta.tier,
        .boss_scaling_mode = meta.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(attacker),
        .party_avg_level = meta.party_avg_level,
        .max_level = meta.max_level,
    });
}

int64_t HandleDamageHook(int64_t value, va_list context)
{
    const int attacker = va_arg(context, int);
    const int defender = va_arg(context, int);
    (void)va_arg(context, int);
    if (s_active_action.kind != CombatActionKind::None || value <= 0 || !IsValidCombatant(attacker))
    {
        return value;
    }
    sc::ScalingPlan plan = s_options.skill_pwr_scaling != 0
                               ? BuildDamageHookPlan(value, attacker, defender)
                               : sc::ScalingPlan{
                                     .base_value = value,
                                     .outcome = sc::OutcomeKind::Damage,
                                     .is_party = IsPartySlot(attacker),
                                     .enemy_stats_scaled = !IsPartySlot(attacker),
                                     .min_floor = 1,
                                     .max_ceiling = sc::kDamageCapUncapped,
                                 };
    const double off_mult =
        FormationSynergyMult(attacker, defender, sc::FormationBonusKind::Offense);
    const double def_mult =
        FormationSynergyMult(attacker, defender, sc::FormationBonusKind::Defense);
    if (off_mult != 1.0 || def_mult != 1.0)
    {
        plan = plan.WithFormation(off_mult * def_mult);
    }
    return sc::ScalingSystem::ResolveOnce(plan);
}

static sc::AbilityStatAxis ToAbilityStatAxis(uint8_t calc_source) noexcept
{
    switch (calc_source)
    {
    case CALC_SOURCE_MAX_HP:
        return sc::AbilityStatAxis::MaxHp;
    case CALC_SOURCE_MAX_AP:
        return sc::AbilityStatAxis::MaxAp;
    case CALC_SOURCE_POWER:
        return sc::AbilityStatAxis::Power;
    case CALC_SOURCE_DEFENSE:
        return sc::AbilityStatAxis::Defense;
    case CALC_SOURCE_AGILITY:
        return sc::AbilityStatAxis::Agility;
    case CALC_SOURCE_INTELLIGENCE:
        return sc::AbilityStatAxis::Intelligence;
    case CALC_SOURCE_LEVEL:
        return sc::AbilityStatAxis::Level;
    default:
        return sc::AbilityStatAxis::None;
    }
}

static sc::AbilityScaleCategory ToAbilityScaleCategory(int category) noexcept
{
    switch (category)
    {
    case CALC_VALUE_PHYSICAL_ATTACK:
        return sc::AbilityScaleCategory::PhysicalAttack;
    case CALC_VALUE_HYBRID_PHYSICAL:
        return sc::AbilityScaleCategory::HybridPhysical;
    case CALC_VALUE_MAGIC_ATTACK:
        return sc::AbilityScaleCategory::MagicAttack;
    case CALC_VALUE_DRAGON:
        return sc::AbilityScaleCategory::Dragon;
    case CALC_VALUE_BREATH:
        return sc::AbilityScaleCategory::Breath;
    case CALC_VALUE_DRAIN_HP:
        return sc::AbilityScaleCategory::DrainHp;
    case CALC_VALUE_DRAIN_AP:
        return sc::AbilityScaleCategory::DrainAp;
    case CALC_VALUE_HEAL:
        return sc::AbilityScaleCategory::Heal;
    case CALC_VALUE_REVIVE:
        return sc::AbilityScaleCategory::Revive;
    case CALC_VALUE_PERCENT_HP:
        return sc::AbilityScaleCategory::PercentHp;
    case CALC_VALUE_INSTANT_DEATH:
        return sc::AbilityScaleCategory::InstantDeath;
    case CALC_VALUE_STATUS:
        return sc::AbilityScaleCategory::Status;
    case CALC_VALUE_STAT_CHANGE:
        return sc::AbilityScaleCategory::StatChange;
    case CALC_VALUE_CLEANSE:
        return sc::AbilityScaleCategory::Cleanse;
    case CALC_VALUE_UTILITY:
    default:
        return sc::AbilityScaleCategory::Utility;
    }
}

static bool LookupAbilityInfo(int ability_id, CalcAbilityInfo& out) noexcept
{
    if (s_ability_info_fn != nullptr)
    {
        return s_ability_info_fn(ability_id, &out);
    }
    if (s_ability_category_fn != nullptr)
    {
        const int category = s_ability_category_fn(ability_id);
        if (category >= 0)
        {
            out = CalcAbilityInfo{
                .category = static_cast<uint8_t>(category),
                .flags = 0U,
                .primary_stat = CALC_SOURCE_NONE,
                .secondary_stat = CALC_SOURCE_NONE,
            };
            return true;
        }
    }
    if (s_ability_magic_fn != nullptr)
    {
        const bool is_magic = s_ability_magic_fn(ability_id) != 0;
        out = CalcAbilityInfo{
            .category = static_cast<uint8_t>(is_magic ? CALC_VALUE_MAGIC_ATTACK
                                                      : CALC_VALUE_PHYSICAL_ATTACK),
            .flags = 0U,
            .primary_stat =
                static_cast<uint8_t>(is_magic ? CALC_SOURCE_INTELLIGENCE : CALC_SOURCE_POWER),
            .secondary_stat = CALC_SOURCE_NONE,
        };
        return true;
    }
    return false;
}

static sc::HealScaleRequest MakeHealRequest(int64_t value, int caster, int target,
                                            bool allow_triage = true) noexcept
{
    const sc::CombatantSnapshot atk = SnapshotCombatant(caster);
    const sc::CombatantSnapshot def = SnapshotCombatant(target);
    const EnemyScalingMeta meta = PopulateEnemyScalingMeta(caster);
    return sc::HealScaleRequest{
        .value = value,
        .caster_int = atk.intelligence,
        .target_hp = def.hp,
        .target_max_hp = def.max_hp,
        .healing_int_scaling = s_options.healing_int_scaling,
        .enemy_base_level = meta.enemy_base_level,
        .enemy_effective_level = meta.enemy_effective_level,
        .world_tier = meta.world_tier,
        .is_party = atk.is_party,
        .is_boss = meta.is_boss,
        .tier = meta.tier,
        .boss_scaling_mode = meta.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(caster),
        .party_avg_level = meta.party_avg_level,
        .max_level = meta.max_level,
        .allow_triage = allow_triage,
    };
}

static sc::ItemUseSource ToItemUseSource(int category) noexcept
{
    switch (category)
    {
    case ITEM_CATEGORY_WEAPON:
        return sc::ItemUseSource::WeaponEffect;
    case ITEM_CATEGORY_ARMOR:
        return sc::ItemUseSource::ArmorEffect;
    case ITEM_CATEGORY_ACCESSORY:
        return sc::ItemUseSource::AccessoryEffect;
    case ITEM_CATEGORY_ITEM:
    default:
        return sc::ItemUseSource::Consumable;
    }
}

static sc::ItemScaleRequest MakeItemRequest(int64_t value, sc::ItemEffectKind kind, int actor,
                                            int target) noexcept
{
    const sc::CombatantSnapshot atk = SnapshotCombatant(actor);
    const sc::CombatantSnapshot def = SnapshotCombatant(target);
    const EnemyScalingMeta meta = PopulateEnemyScalingMeta(actor);
    return sc::ItemScaleRequest{
        .value = value,
        .kind = kind,
        .source = ToItemUseSource(s_active_action.item_category),
        .user_int = atk.intelligence,
        .user_pwr = atk.power,
        .defender_int = def.intelligence,
        .target_hp = kind == sc::ItemEffectKind::HealHp ? def.hp : 0,
        .target_max_pool = kind == sc::ItemEffectKind::RestoreAp ? def.max_ap : def.max_hp,
        .magic_int_scaling = EffectiveMagicScaling(),
        .healing_int_scaling = s_options.healing_int_scaling,
        .enemy_base_level = meta.enemy_base_level,
        .enemy_effective_level = meta.enemy_effective_level,
        .world_tier = meta.world_tier,
        .is_party = atk.is_party,
        .is_boss = meta.is_boss,
        .tier = meta.tier,
        .boss_scaling_mode = meta.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
        .party_avg_level = meta.party_avg_level,
        .max_level = meta.max_level,
    };
}

static bool IsOffensiveItemAction() noexcept
{
    if (s_active_action.item_category != ITEM_CATEGORY_ITEM)
    {
        // Equipment-use actions (weapon/armor/accessory effects) invoke elemental spells,
        // so negative same-team HP deltas indicate elemental absorption rather than healing.
        return s_active_action.item_category == ITEM_CATEGORY_WEAPON ||
               s_active_action.item_category == ITEM_CATEGORY_ARMOR ||
               s_active_action.item_category == ITEM_CATEGORY_ACCESSORY;
    }
    if (s_active_action.id < 0 || s_active_action.id >= ITEM_COUNT)
    {
        return false;
    }
    return (g_Items[s_active_action.id].flags & ITEM_TARGET_ENEMY_DEFAULT) != 0U;
}

static bool IsGuaranteedFullHeal(int64_t value, int target) noexcept
{
    if (value >= 0)
    {
        return false;
    }
    const sc::CombatantSnapshot def = SnapshotCombatant(target);
    return def.max_hp > 0 && (-value) >= def.max_hp;
}

static int64_t ApplyItemHitHpScaling(int64_t value, int actor, int target) noexcept
{
    if (s_active_action.HasHealScaled(target))
    {
        return value;
    }
    if (value < 0)
    {
        const bool same_team = IsPartySlot(actor) == IsPartySlot(target);
        const bool absorbed = !same_team || IsOffensiveItemAction();
        if (!absorbed && IsGuaranteedFullHeal(value, target))
        {
            return value;
        }
        return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan(
            MakeItemRequest(value, sc::ItemEffectKind::HealHp, actor, target), absorbed));
    }
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan(
        MakeItemRequest(value, sc::ItemEffectKind::Damage, actor, target)));
}

bool Rewards_ConsumeLastSpellCrit(void)
{
    const bool was_crit = s_last_hit_spell_crit;
    s_last_hit_spell_crit = false;
    return was_crit;
}

static bool IsSpellCritEligible(sc::AbilityScaleCategory category,
                                sc::AbilityStatAxis primary_axis) noexcept
{
    return category == sc::AbilityScaleCategory::MagicAttack ||
           category == sc::AbilityScaleCategory::Dragon ||
           category == sc::AbilityScaleCategory::Breath ||
           (category == sc::AbilityScaleCategory::DrainHp &&
            primary_axis != sc::AbilityStatAxis::Power);
}

static int32_t SpellCritRngBonusPct() noexcept
{
    if (s_options.rng_mode == kRngModeLucky)
    {
        return sc::kSpellCritLuckyBonus;
    }
    if (s_options.rng_mode == kRngModeModern)
    {
        return sc::kSpellCritSmoothBonus;
    }
    return 0;
}

static uint64_t NextSpellCritRoll(int actor, int target) noexcept
{
    uint64_t z = s_spell_crit_rng + kSpellCritWeyl +
                 (static_cast<uint64_t>(g_FrameCount) << kSpellCritFrameShift) +
                 (static_cast<uint64_t>(static_cast<uint32_t>(actor)) << kSpellCritActorShift) +
                 (static_cast<uint64_t>(static_cast<uint32_t>(target)) << kSpellCritTargetShift) +
                 static_cast<uint64_t>(static_cast<uint32_t>(s_active_action.id)) +
                 (++s_spell_crit_seq);
    s_spell_crit_rng = z;
    z = (z ^ (z >> kSpellCritMixShift1)) * kSpellCritMul1;
    z = (z ^ (z >> kSpellCritMixShift2)) * kSpellCritMul2;
    z = z ^ (z >> kSpellCritMixShift3);
    return z % static_cast<uint64_t>(sc::kPercent);
}

static bool RollSpellCritForPair(int actor, int target, int ability_id,
                                 const sc::CombatantSnapshot& atk,
                                 const sc::CombatantSnapshot& def) noexcept
{
    const Stats* const atk_stats = BattlerStatsFor(actor);
    const int32_t caster_phys_crit =
        atk_stats != nullptr ? static_cast<int32_t>(atk_stats->critical_chance) : 0;
    const int32_t chance = sc::EvalSpellCritChancePct({
        .base_pct = s_options.spell_crit_percent,
        .caster_int = atk.intelligence,
        .target_int = def.intelligence,
        .caster_phys_crit = caster_phys_crit,
        .is_party = atk.is_party,
        .curve = ActiveScaleCurve(),
        .rng_bonus_pct = SpellCritRngBonusPct(),
        .overdrive_scaling = OverdriveScalingActive(),
    });
    if (chance >= sc::kPercent)
    {
        return true;
    }
    if (chance <= 0)
    {
        return false;
    }
    const int saved_id = s_active_action.id;
    s_active_action.id = ability_id;
    const uint64_t roll = NextSpellCritRoll(actor, target);
    s_active_action.id = saved_id;
    return std::cmp_less(roll, chance);
}

static int ResolvePrerollTarget(int actor) noexcept
{
    const int raw_target = static_cast<int>(g_Battle.target);
    if (IsValidCombatant(raw_target) && IsPartySlot(raw_target) != IsPartySlot(actor))
    {
        return raw_target;
    }
    for (int slot = BATTLE_PARTY_CHARACTERS_COUNT; slot < COMBATANT_COUNT; ++slot)
    {
        if (ENEMY_COMBATANT(slot).type != GAME_NONE && ENEMY_COMBATANT(slot).hp > 0)
        {
            return slot;
        }
    }
    return BATTLE_PARTY_CHARACTERS_COUNT;
}

static double EvalSpellCritMult(sc::AbilityScaleCategory category, sc::AbilityStatAxis primary_axis,
                                int actor, int target, const sc::CombatantSnapshot& atk,
                                const sc::CombatantSnapshot& def) noexcept
{
    if (s_options.spell_crit_percent <= 0 || !IsSpellCritEligible(category, primary_axis))
    {
        return 1.0;
    }
    const int round = static_cast<int>(g_Battle.round);
    const bool use_prerolled = s_prerolled_spell_crit.valid &&
                               s_prerolled_spell_crit.round == round &&
                               s_prerolled_spell_crit.actor == actor &&
                               s_prerolled_spell_crit.ability_id == s_active_action.id;
    const bool is_crit = use_prerolled
                             ? s_prerolled_spell_crit.is_crit
                             : RollSpellCritForPair(actor, target, s_active_action.id, atk, def);
    if (is_crit)
    {
        s_last_hit_spell_crit = true;
        if (!s_active_action.spell_crit_visual_triggered)
        {
            s_active_action.spell_crit_visual_triggered = true;
            if (s_spell_crit_flash_fn != nullptr)
            {
                s_spell_crit_flash_fn(actor);
            }
        }
        return static_cast<double>(
                   sc::GetScaleCurveProfile(ActiveScaleCurve()).spell_crit_dmg_pct) /
               static_cast<double>(sc::kPercent);
    }
    return 1.0;
}

static int64_t ResolveNegativeAbilityHit(const CalcAbilityInfo& info, int64_t value, int actor,
                                         int target, bool is_party) noexcept
{
    const bool is_heal_ability = (info.flags & ABILITY_FLAG_HEAL) != 0U ||
                                 info.category == CALC_VALUE_HEAL ||
                                 info.category == CALC_VALUE_REVIVE;
    if (!is_heal_ability)
    {
        return sc::ScalingSystem::ResolveOnce(
            sc::ScalingSystem::BuildAbilityPlan({.value = value, .is_party = is_party}, true));
    }
    if (s_active_action.HasHealScaled(target))
    {
        return value;
    }
    if (IsPartySlot(actor) == IsPartySlot(target) && IsGuaranteedFullHeal(value, target))
    {
        return value;
    }
    const bool allow_triage = IsPartySlot(actor) && IsPartySlot(target);
    const int64_t mag = sc::ScalingSystem::AbsClamped(value, sc::kDamageCapUncapped);
    const int64_t scaled = sc::ScalingSystem::ResolveOnce(
        sc::ScalingSystem::BuildHealPlan(MakeHealRequest(mag, actor, target, allow_triage)));
    return -scaled;
}

static sc::ScalingPlan AttachAbilityModifiers(sc::ScalingPlan plan,
                                              sc::AbilityScaleCategory category,
                                              sc::AbilityStatAxis primary_axis, int actor,
                                              int target, const sc::CombatantSnapshot& atk,
                                              const sc::CombatantSnapshot& def) noexcept
{
    const bool is_magic = category == sc::AbilityScaleCategory::MagicAttack ||
                          category == sc::AbilityScaleCategory::Dragon;
    const double off_mult = FormationSynergyMult(
        actor, target, is_magic ? sc::FormationBonusKind::Magic : sc::FormationBonusKind::Offense);
    const double def_mult = FormationSynergyMult(actor, target, sc::FormationBonusKind::Defense);
    if (off_mult != 1.0 || def_mult != 1.0)
    {
        plan = plan.WithFormation(off_mult * def_mult);
    }
    const bool is_dragon = category == sc::AbilityScaleCategory::Dragon ||
                           category == sc::AbilityScaleCategory::Breath;
    if (is_dragon && atk.is_party)
    {
        const int64_t prop_pct =
            sc::EvalElementalPropertyScalePct(sc::kPercent, true, false, true, ActiveScaleCurve());
        if (prop_pct != sc::kPercent)
        {
            plan = plan.WithElemental(static_cast<double>(prop_pct) /
                                      static_cast<double>(sc::kPercent));
        }
    }
    const double crit_mult = EvalSpellCritMult(category, primary_axis, actor, target, atk, def);
    return crit_mult != 1.0 ? plan.WithCrit(crit_mult) : plan;
}

static int64_t ApplyAbilityHitHpScaling(int64_t value, int actor, int target) noexcept
{
    if (s_active_action.HasHealScaled(target))
    {
        return value;
    }
    CalcAbilityInfo info{};
    if (!LookupAbilityInfo(s_active_action.id, info))
    {
        info.category = CALC_VALUE_MAGIC_ATTACK;
    }
    const sc::CombatantSnapshot atk = SnapshotCombatant(actor);
    if (value < 0)
    {
        return ResolveNegativeAbilityHit(info, value, actor, target, atk.is_party);
    }
    const sc::AbilityScaleCategory category = ToAbilityScaleCategory(info.category);
    const sc::AbilityStatAxis primary_axis = ToAbilityStatAxis(info.primary_stat);
    const sc::CombatantSnapshot def = (target != actor && IsValidCombatant(target))
                                          ? SnapshotCombatant(target)
                                          : sc::CombatantSnapshot{};
    const EnemyScalingMeta meta = PopulateEnemyScalingMeta(actor);
    const sc::ScalingPlan base = sc::ScalingSystem::BuildAbilityPlan({
        .value = value,
        .category = category,
        .attacker = atk.ToStatBlock(),
        .defender = def.ToStatBlock(),
        .primary_axis = primary_axis,
        .secondary_axis = ToAbilityStatAxis(info.secondary_stat),
        .magic_int_scaling = EffectiveMagicScaling(),
        .skill_pwr_scaling = s_options.skill_pwr_scaling,
        .enemy_base_level = meta.enemy_base_level,
        .enemy_effective_level = meta.enemy_effective_level,
        .world_tier = meta.world_tier,
        .is_party = atk.is_party,
        .is_boss = meta.is_boss,
        .tier = meta.tier,
        .boss_scaling_mode = meta.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
        .party_avg_level = meta.party_avg_level,
        .max_level = meta.max_level,
    });
    return sc::ScalingSystem::ResolveOnce(
        AttachAbilityModifiers(base, category, primary_axis, actor, target, atk, def));
}

int64_t HandleHitHpHook(int64_t value, va_list context)
{
    s_last_hit_spell_crit = false;
    const int target = va_arg(context, int);
    const int actor = s_active_action.actor;
    if (value == 0 || s_active_action.kind == CombatActionKind::None || !IsValidCombatant(actor) ||
        !IsValidCombatant(target))
    {
        return value;
    }
    return s_active_action.kind == CombatActionKind::Item
               ? ApplyItemHitHpScaling(value, actor, target)
               : ApplyAbilityHitHpScaling(value, actor, target);
}

int64_t HandleHitApHook(int64_t value, va_list context)
{
    const int target = va_arg(context, int);
    const int actor = s_active_action.actor;
    if (value == 0 || s_active_action.kind == CombatActionKind::None || !IsValidCombatant(actor) ||
        !IsValidCombatant(target))
    {
        return value;
    }
    if (value < 0)
    {
        if (s_active_action.kind == CombatActionKind::Item)
        {
            return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan(
                MakeItemRequest(value, sc::ItemEffectKind::RestoreAp, actor, target)));
        }
        return sc::ScalingSystem::ResolveOnce(
            sc::ScalingSystem::BuildHealPlan(MakeHealRequest(value, actor, target), true));
    }
    const sc::CombatantSnapshot atk = SnapshotCombatant(actor);
    const sc::CombatantSnapshot def = (target != actor && IsValidCombatant(target))
                                          ? SnapshotCombatant(target)
                                          : sc::CombatantSnapshot{};
    const EnemyScalingMeta meta = PopulateEnemyScalingMeta(actor);
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
        .value = value,
        .category = sc::AbilityScaleCategory::DrainAp,
        .attacker = atk.ToStatBlock(),
        .defender = def.ToStatBlock(),
        .magic_int_scaling = EffectiveMagicScaling(),
        .enemy_base_level = meta.enemy_base_level,
        .enemy_effective_level = meta.enemy_effective_level,
        .world_tier = meta.world_tier,
        .is_party = atk.is_party,
        .is_boss = meta.is_boss,
        .tier = meta.tier,
        .boss_scaling_mode = meta.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
        .party_avg_level = meta.party_avg_level,
        .max_level = meta.max_level,
    }));
}

int64_t HandleHealAmountHook(int64_t value, va_list context)
{
    const int battler_index = va_arg(context, int);
    (void)va_arg(context, int);
    const int caster = s_active_action.actor;
    if (value == 0 || !IsValidCombatant(battler_index) || !IsValidCombatant(caster))
    {
        return value;
    }
    s_active_action.MarkHealScaled(battler_index);
    const bool allow_triage = (value > 0) && IsPartySlot(caster) && IsPartySlot(battler_index);
    sc::ScalingPlan plan = sc::ScalingSystem::BuildHealPlan(
        MakeHealRequest(value, caster, battler_index, allow_triage));
    const double form_mult =
        FormationSynergyMult(caster, battler_index, sc::FormationBonusKind::Heal);
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return sc::ScalingSystem::ResolveOnce(plan);
}

static double EvalCritOpposedMult(int slot)
{
    const int defender = (s_active_action.actor == slot && IsValidCombatant(s_active_action.target))
                             ? s_active_action.target
                             : static_cast<int>(g_Battle.target);
    const Stats* atk_stats = BattlerStatsFor(slot);
    const Stats* def_stats =
        (defender != slot && IsValidCombatant(defender)) ? BattlerStatsFor(defender) : nullptr;
    if (atk_stats == nullptr || def_stats == nullptr)
    {
        return 1.0;
    }
    return static_cast<double>(sc::EvalOpposedFactorPct(atk_stats->agility, def_stats->agility,
                                                        s_options.crit_agi_scaling,
                                                        ActiveScaleCurve())) /
           static_cast<double>(sc::kPercent);
}

static int64_t EvalCritFlatBonus(int slot, int is_reprisal)
{
    if (!IsPartySlot(slot))
    {
        return 0;
    }
    int64_t bonus = 0;
    if (is_reprisal != 0)
    {
        bonus += sc::GetScaleCurveProfile(ActiveScaleCurve()).reprisal_bias_pct;
    }
    if (s_options.rng_mode == kRngModeLucky)
    {
        bonus += kCritLuckyBonus;
    }
    else if (s_options.rng_mode == kRngModeModern)
    {
        bonus += kCritSmoothBonus;
    }
    return bonus;
}

static bool ApplyAdditiveCritAgi(int slot, int is_reprisal, int64_t& chance)
{
    if (const Stats* stats = BattlerStatsFor(slot); stats != nullptr)
    {
        const double max_bonus_pct = sc::GetScaleCurveProfile(ActiveScaleCurve()).crit_cap_pct;
        const int64_t delta = sc::EvalBoundedStatBonusDelta(
            stats->agility, sc::kCritAgiSoftCap, max_bonus_pct, sc::kCritAgiHalfK,
            s_options.crit_agi_scaling, ActiveScaleCurve(), OverdriveScalingActive());
        chance = s_options.crit_agi_scaling > 0 ? (chance + delta) : (chance - delta);
        if (chance <= 0)
        {
            return false;
        }
        if (IsPartySlot(slot) && s_options.crit_agi_scaling > 0)
        {
            constexpr int32_t kCritPartyEdgeDivisor = 5;
            constexpr int32_t kCritMaxPartyEdgePct = 2;
            chance +=
                std::min(sc::PartyEdgePercent(s_options.crit_agi_scaling) / kCritPartyEdgeDivisor,
                         kCritMaxPartyEdgePct);
        }
    }
    if (is_reprisal == 0)
    {
        constexpr int64_t kCritOpposedDivisor = 5;
        constexpr int64_t kCritOpposedMaxShift = 3;
        const int64_t opposed_pct =
            std::llround(EvalCritOpposedMult(slot) * static_cast<double>(sc::kPercent));
        chance += std::clamp((opposed_pct - sc::kPercent) / kCritOpposedDivisor,
                             -kCritOpposedMaxShift, kCritOpposedMaxShift);
    }
    return true;
}

int64_t HandleCritChanceHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    const int is_reprisal = va_arg(context, int);
    if (value <= 0 || !IsValidCombatant(slot))
    {
        return value <= 0 ? 0 : value;
    }
    int64_t chance = value;
    if (s_options.crit_agi_scaling != 0 && !ApplyAdditiveCritAgi(slot, is_reprisal, chance))
    {
        return 0;
    }
    chance += EvalCritFlatBonus(slot, is_reprisal);
    return std::clamp<int64_t>(chance, 0, sc::kPercent);
}

int64_t HandleTurnSpeedHook(int64_t value, va_list context)
{
    const int index = va_arg(context, int);
    if (s_options.turn_speed_scaling == 0 || value <= 0 || !IsValidCombatant(index))
    {
        return value;
    }
    const Stats* stats = BattlerStatsFor(index);
    if (stats == nullptr)
    {
        return value;
    }
    const double spd_cap = sc::GetScaleCurveProfile(ActiveScaleCurve()).turn_speed_cap_pct;
    const int64_t bonus_pct = sc::EvalBoundedStatBonusPct(
        stats->agility, sc::kTurnSpeedAgiSoftCap, spd_cap, sc::kTurnSpeedHalfK,
        s_options.turn_speed_scaling, IsPartySlot(index), ActiveScaleCurve(), ExtraPlayerEdgePct(),
        0, OverdriveScalingActive());
    const sc::ScalingPlan plan =
        sc::ScalingPlan{
            .base_value = value,
            .outcome = sc::OutcomeKind::Stat,
            .is_party = IsPartySlot(index),
            .min_floor = 1,
            .max_ceiling = sc::kBattleStatCap,
        }
            .WithStatAxis(static_cast<double>(bonus_pct) / static_cast<double>(sc::kPercent));
    return sc::ScalingSystem::ResolveOnce(plan);
}

static void SyncBattleRegenSign(int sign)
{
    if (sign != s_battle_regen_sign)
    {
        memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
        memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
        s_battle_regen_sign = sign;
    }
}

struct CombatPoolState
{
    uint64_t hp = 0U;
    uint64_t current = 0U;
    uint64_t max_val = 0U;
    uint64_t sentinel = 0U;
    uint64_t drain_floor = 0U;
};

static CombatPoolState CombatPoolCurrentAndMax(int slot, bool is_party, bool is_hp,
                                               const Stats& stats)
{
    const uint64_t hp = is_party ? g_Game.members[slot].chr.hp
                                 : g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT].hp;
    const uint64_t ap = is_party ? g_Game.members[slot].chr.ap
                                 : g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT].ap;
    return CombatPoolState{
        .hp = hp,
        .current = is_hp ? hp : ap,
        .max_val = is_hp ? stats.max_hp : stats.max_ap,
        .sentinel = static_cast<uint64_t>(is_hp ? sc::kEnemyHpSentinel : sc::kEnemyApSentinel),
        .drain_floor = is_hp ? 1U : 0U,
    };
}

static uint64_t ComputeCombatRegenRateBp(int slot, bool is_party, bool is_hp, bool healing,
                                         const Stats& stats)
{
    const int64_t raw_stat = is_hp ? stats.defense : stats.intelligence;
    const int64_t eff_stat =
        sc::EvalEffectiveStat(raw_stat, kTurnRegenStatSoftCap, ActiveScaleCurve());
    uint64_t rate_bp = (is_hp ? kTurnRegenBaseBp : kTurnRegenApBaseBp) +
                       (static_cast<uint64_t>(eff_stat) / kTurnRegenStatDivisor);
    if (!is_party)
    {
        return rate_bp;
    }
    const int64_t edged = healing ? sc::ApplyPartyEdge(static_cast<int64_t>(rate_bp), true,
                                                       s_options.battle_regen_percent)
                                  : sc::ApplyPartyDrainEdge(static_cast<int64_t>(rate_bp), true,
                                                            s_options.battle_regen_percent);
    rate_bp = static_cast<uint64_t>(std::max<int64_t>(edged, 0));
    if (healing)
    {
        const double rmult =
            sc::GetScaleCurveProfile(ActiveScaleCurve()).regen_mult *
            sc::EvalDynamicDifficultyCoupling(EffectiveWorldTier(), 1, ActiveScaleCurve())
                .regen_dt_mult;
        if (rmult != 1.0)
        {
            rate_bp = static_cast<uint64_t>(
                std::max<int64_t>(0, std::llround(static_cast<double>(rate_bp) * rmult)));
        }
        rate_bp = static_cast<uint64_t>(ApplyFormationSynergy(static_cast<int64_t>(rate_bp), slot,
                                                              slot, sc::FormationBonusKind::Regen));
    }
    if (is_hp && g_Game.members[slot].chr.character_id == CHAR_ID_PECO)
    {
        const int64_t peco_factor = healing ? kPecoRegenPercent : kPecoDrainPercent;
        rate_bp =
            static_cast<uint64_t>(sc::ApplyPartyFactor(static_cast<int64_t>(rate_bp), peco_factor));
    }
    return rate_bp;
}

static uint64_t ComputeRegenPerRoundFp(uint64_t max_val, uint64_t rate_bp, uint64_t mag) noexcept
{
    if (max_val == 0U || rate_bp == 0U || mag == 0U)
    {
        return 0U;
    }
    constexpr uint64_t kSatFp = std::numeric_limits<uint64_t>::max() / sc::kPercent;
    if (max_val > std::numeric_limits<uint64_t>::max() / rate_bp)
    {
        return kSatFp;
    }
    const uint64_t base_fp = max_val * rate_bp;
    if (base_fp > std::numeric_limits<uint64_t>::max() / mag)
    {
        return kSatFp;
    }
    return (base_fp * mag) / sc::kPercent;
}

static int64_t ApplyCombatRegenDelta(const CombatPoolState& pool, uint64_t amount, bool healing,
                                     int64_t value) noexcept
{
    if (healing)
    {
        if (pool.current >= pool.max_val)
        {
            return value;
        }
        const uint64_t room = pool.max_val - pool.current;
        const auto clamped = static_cast<int64_t>(std::min(amount, room));
        /* Negative turn hp_change/ap_change represents healing in Battle_ApplyTurnDamage. */
        return value - clamped;
    }
    const uint64_t max_drain_u =
        pool.current > pool.drain_floor ? (pool.current - pool.drain_floor) : 0U;
    const auto clamped = static_cast<int64_t>(std::min(amount, max_drain_u));
    const auto max_drain = static_cast<int64_t>(max_drain_u);
    return std::min(value + clamped, max_drain);
}

enum class CombatPool : uint8_t
{
    Hp,
    Ap,
};

static int64_t ComputeRegenDelta(int slot, bool is_party, CombatPool pool_kind,
                                 int64_t value) noexcept
{
    const bool is_hp = pool_kind == CombatPool::Hp;
    if ((g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0U)
    {
        return value;
    }
    if (is_party &&
        ((g_Game.members[slot].chr.status & STATUS_KO) != 0U || g_Game.members[slot].chr.hp == 0U))
    {
        return value;
    }
    const bool healing = s_options.battle_regen_percent > 0;
    SyncBattleRegenSign(healing ? 1 : -1);
    const Stats* stats = BattlerStatsFor(slot);
    if (stats == nullptr)
    {
        return value;
    }
    const CombatPoolState pool = CombatPoolCurrentAndMax(slot, is_party, is_hp, *stats);
    uint64_t& acc = is_hp ? s_battle_hp_regen_acc[slot] : s_battle_ap_regen_acc[slot];
    if (pool.hp == 0U || pool.max_val == 0U || pool.max_val >= pool.sentinel)
    {
        acc = 0U;
        return value;
    }
    const uint64_t rate_bp = ComputeCombatRegenRateBp(slot, is_party, is_hp, healing, *stats);
    const auto mag =
        static_cast<uint64_t>(std::abs(static_cast<int64_t>(s_options.battle_regen_percent)));
    const uint64_t per_round_fp = ComputeRegenPerRoundFp(pool.max_val, rate_bp, mag);
    const uint64_t amount =
        sc::StepFixedPointPool(acc, per_round_fp, sc::kFixedPointScale, pool.current, pool.max_val,
                               healing, pool.drain_floor);
    return ApplyCombatRegenDelta(pool, amount, healing, value);
}

void HandleFormChangeEvent(va_list context) noexcept
{
    const int slot = va_arg(context, int);
    if (IsPartySlot(slot) &&
        (g_Game.members[slot].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) != 0U)
    {
        s_dragon_reverted_round[slot] = static_cast<int32_t>(g_Battle.round);
        s_dragon_deferred_ap_regen[slot] = 0;
        s_battle_ap_regen_acc[slot] = 0U;
    }
}

int64_t ResolveDragonTurnApCost(int slot, int64_t base_upkeep) noexcept
{
    if (g_GameMode != GAME_MODE_BATTLE || s_options.battle_regen_percent == 0 ||
        !IsPartySlot(slot) ||
        (g_Game.members[slot].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) == 0U)
    {
        return base_upkeep;
    }
    const auto round = static_cast<int32_t>(g_Battle.round);
    s_dragon_ap_handled_round[slot] = round;
    s_dragon_deferred_ap_regen[slot] = 0;
    const int64_t ap_delta = ComputeRegenDelta(slot, true, CombatPool::Ap, 0);
    const int64_t cur_ap = g_Game.members[slot].chr.ap;
    if (ap_delta > 0)
    {
        const int64_t effective = base_upkeep + ap_delta;
        if (cur_ap < effective)
        {
            s_dragon_reverted_round[slot] = round;
            s_battle_ap_regen_acc[slot] = 0U;
        }
        return effective;
    }
    if (ap_delta < 0)
    {
        if (cur_ap < base_upkeep)
        {
            s_dragon_reverted_round[slot] = round;
            s_battle_ap_regen_acc[slot] = 0U;
            return base_upkeep;
        }
        const int64_t net = base_upkeep + ap_delta;
        if (net > 0)
        {
            return net;
        }
        s_dragon_deferred_ap_regen[slot] = net;
        return 0;
    }
    return base_upkeep;
}

static int64_t ApplyCombatRegen(int slot, CombatPool pool_kind, int64_t value)
{
    const bool is_hp = pool_kind == CombatPool::Hp;
    if (s_options.battle_regen_percent == 0 || !IsValidCombatant(slot))
    {
        return value;
    }
    const bool is_party = IsPartySlot(slot);
    if (!is_hp && is_party)
    {
        const auto round = static_cast<int32_t>(g_Battle.round);
        const bool mid_revert =
            g_Game.members[slot].header.mode == 6 && g_Game.members[slot].header.step == 4;
        if (mid_revert || s_dragon_reverted_round[slot] == round)
        {
            s_battle_ap_regen_acc[slot] = 0U;
            return value;
        }
        if (s_dragon_ap_handled_round[slot] == round)
        {
            const int64_t deferred = s_dragon_deferred_ap_regen[slot];
            s_dragon_deferred_ap_regen[slot] = 0;
            return value + deferred;
        }
    }
    return ComputeRegenDelta(slot, is_party, pool_kind, value);
}

int64_t HandleTurnRegenHpHook(int64_t value, va_list context)
{
    return ApplyCombatRegen(va_arg(context, int), CombatPool::Hp, value);
}

int64_t HandleTurnRegenApHook(int64_t value, va_list context)
{
    return ApplyCombatRegen(va_arg(context, int), CombatPool::Ap, value);
}

void HandleTurnBoundaryEvent(va_list context, bool is_turn_end)
{
    (void)context;
    if (is_turn_end)
    {
        NoteEncounterTurnEnd();
    }
    ClearActiveCombatAction();
}

static bool MatchesPartyCastSe(int se_id, int actor) noexcept
{
    if (!IsPartySlot(actor))
    {
        return false;
    }
    const uint8_t bank_slot = g_Game.members[actor].script_section.value;
    if (bank_slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return false;
    }
    const int expected_cast_se =
        static_cast<int>(EMI_SE_ID(kPartyFirstSeBank + bank_slot, kPartyCastSeIndex));
    return se_id == expected_cast_se;
}

static bool IsEligiblePrerollCast(int ability_id) noexcept
{
    CalcAbilityInfo info{};
    if (!LookupAbilityInfo(ability_id, info))
    {
        return false;
    }
    return IsSpellCritEligible(ToAbilityScaleCategory(info.category),
                               ToAbilityStatAxis(info.primary_stat));
}

void HandleBattleSePlayEvent(va_list context)
{
    const int se_id = va_arg(context, int);
    if (g_GameMode != GAME_MODE_BATTLE || g_Battle.action_type != BATTLE_ACTION_ABILITY ||
        s_options.spell_crit_percent <= 0)
    {
        return;
    }
    const int actor = static_cast<int>(g_Battle.active_battler);
    const int ability_id = static_cast<int>(g_Battle.action_id);
    const int round = static_cast<int>(g_Battle.round);
    if (!MatchesPartyCastSe(se_id, actor) || ability_id <= 0)
    {
        return;
    }
    if (s_prerolled_spell_crit.valid && s_prerolled_spell_crit.round == round &&
        s_prerolled_spell_crit.actor == actor && s_prerolled_spell_crit.ability_id == ability_id)
    {
        return;
    }
    if (!IsEligiblePrerollCast(ability_id))
    {
        return;
    }
    const int target = ResolvePrerollTarget(actor);
    const bool is_crit = RollSpellCritForPair(actor, target, ability_id, SnapshotCombatant(actor),
                                              SnapshotCombatant(target));
    s_prerolled_spell_crit = PrerolledSpellCrit{
        .valid = true,
        .is_crit = is_crit,
        .round = round,
        .actor = actor,
        .ability_id = ability_id,
    };
    if (is_crit && s_spell_crit_voice_fn != nullptr)
    {
        s_spell_crit_voice_fn(actor);
    }
}

void HandleAbilityUseEvent(va_list context)
{
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    const int ability_id = va_arg(context, int);
    if (IsValidCombatant(attacker) && ability_id > 0)
    {
        const bool keep_preroll = s_prerolled_spell_crit.valid &&
                                  std::cmp_equal(s_prerolled_spell_crit.round, g_Battle.round) &&
                                  s_prerolled_spell_crit.actor == attacker &&
                                  s_prerolled_spell_crit.ability_id == ability_id;
        if (!keep_preroll)
        {
            ClearPrerolledSpellCrit();
        }
        s_active_action = ActiveCombatAction{
            .kind = CombatActionKind::Ability,
            .actor = attacker,
            .target = target,
            .id = ability_id,
            .item_category = 0,
            .heal_scaled_target_mask = 0U,
        };
    }
    else
    {
        ClearActiveCombatAction();
    }
}

void HandleItemUseEvent(va_list context)
{
    const int actor = va_arg(context, int);
    const int target = va_arg(context, int);
    const int category = va_arg(context, int);
    const int item_id = va_arg(context, int);
    if (IsValidCombatant(actor))
    {
        s_active_action = ActiveCombatAction{
            .kind = CombatActionKind::Item,
            .actor = actor,
            .target = target,
            .id = item_id,
            .item_category = category,
            .heal_scaled_target_mask = 0U,
        };
    }
    else
    {
        ClearActiveCombatAction();
    }
}
