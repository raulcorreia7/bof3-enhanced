#include "enemy_action_director.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#ifdef BOF3_PORT
  #include "../hooks.h"
  #include "../port.h"
  #include "rewards_internal.h"
extern "C"
{
  #include "game/ability.h"
  #include "game/enemy.h"
  #include "game/game.h"
  #include "game/state.h"

  #include "battle/records.h"
}
#endif

namespace bof3
{
namespace
{

constexpr uint8_t kTargetFlagAll = 1U << 4;
constexpr uint8_t kTargetFlagOpponent = 1U << 5;
constexpr uint8_t kTargetFlagSelect = 1U << 6;
constexpr uint8_t kTargetFlagBothSides = 1U << 7;
constexpr uint16_t kTraitFlagAffectsStats = 1U << 12; // ABILITY_AFFECTS_STATS at offset 0x11
constexpr uint8_t kAbilityTypeHeal = 0U;
constexpr uint8_t kAbilityTypeAssist = 1U;
constexpr uint8_t kAbilityTypeSkill = 3U;

constexpr int kPercent = 100;
constexpr int kHealAllyThresholdPct = 60;
constexpr int kDefendWoundedThresholdPct = 55;
constexpr int kMaxOffenseDebt = 16;

constexpr int kBaseScoreHeal = 1000;
constexpr int kHealRepeatPenalty = 350;
constexpr int kBaseScoreBuff = 500;
constexpr int kBaseScoreDebuff = 480;
constexpr int kSupportCategoryRepeatPenalty = 180;
constexpr int kSupportDuplicateSkillPenalty = 450;
constexpr int kOffenseDebtWeight = 100;
constexpr int kAoeAvailableBonus = 25;
constexpr int kDefendWoundedBase = 200;
constexpr int kDefendWoundedSlope = 3;
constexpr int kDefendJustAttackedBonus = 120;

constexpr int kAutoSmallPackMax = 5;
constexpr int kAutoSmallAttackers = 3;
constexpr int kAutoSmallAoe = 1;
constexpr int kAutoSmallSupport = 1;
constexpr int kAutoSmallDefend = 1;
constexpr int kAutoLargeAttackers = 3;
constexpr int kAutoLargeAoe = 1;
constexpr int kAutoLargeSupport = 2;
constexpr int kAutoLargeDefend = 2;

constexpr int kTacticalAttackers = 2;
constexpr int kTacticalAoe = 1;
constexpr int kTacticalSupport = 2;
constexpr int kTacticalDefend = 2;

constexpr int kAggressiveAttackers = 3;
constexpr int kAggressiveAoe = 1;
constexpr int kAggressiveSupport = 2;
constexpr int kAggressiveDefend = 1;

constexpr int ComputeHpPct(uint16_t hp, uint16_t max_hp) noexcept
{
    if (max_hp == 0U)
    {
        return kPercent;
    }
    return std::clamp(static_cast<int>((static_cast<uint32_t>(hp) * kPercent) / max_hp), 0,
                      kPercent);
}

constexpr bool IsEligibleForTickets(const EnemySnapshot& enemy) noexcept
{
    return enemy.active && enemy.alive && !enemy.confused && !enemy.charging;
}

constexpr bool IsSupportCategory(EnemySkillCategory category) noexcept
{
    return category == EnemySkillCategory::Heal || category == EnemySkillCategory::Buff ||
           category == EnemySkillCategory::Debuff;
}

constexpr int FindBestSkillOfCategory(const EnemySnapshot& enemy,
                                      EnemySkillCategory category) noexcept
{
    for (int i = 0; i < kMaxEnemySkills; ++i)
    {
        const EnemySkillInfo& skill = enemy.skills[static_cast<std::size_t>(i)];
        if (skill.usable && skill.id != 0U && skill.category == category)
        {
            return i;
        }
    }
    return -1;
}

struct SupportChoice
{
    int score = -1;
    uint8_t skill_id = 0U;
    EnemySkillCategory category = EnemySkillCategory::Unknown;
};

SupportChoice EvaluateSupportChoice(const EnemySnapshot& enemy, bool any_ally_wounded,
                                    int worst_ally_hp_pct, int heals_used, int buffs_used,
                                    int debuffs_used,
                                    const std::array<bool, 256>& used_skills) noexcept
{
    SupportChoice best{};
    if (!enemy.can_ability)
    {
        return best;
    }
    for (const EnemySkillInfo& skill : enemy.skills)
    {
        if (!skill.usable || skill.id == 0U || !IsSupportCategory(skill.category))
        {
            continue;
        }
        int score = -1;
        switch (skill.category)
        {
        case EnemySkillCategory::Heal:
            if (any_ally_wounded)
            {
                const int severity =
                    std::clamp(kHealAllyThresholdPct - worst_ally_hp_pct, 0, kHealAllyThresholdPct);
                score = kBaseScoreHeal + severity * 4 - heals_used * kHealRepeatPenalty;
            }
            break;
        case EnemySkillCategory::Buff:
            score = kBaseScoreBuff - buffs_used * kSupportCategoryRepeatPenalty;
            if (used_skills[skill.id])
            {
                score -= kSupportDuplicateSkillPenalty;
            }
            break;
        case EnemySkillCategory::Debuff:
            score = kBaseScoreDebuff - debuffs_used * kSupportCategoryRepeatPenalty;
            if (used_skills[skill.id])
            {
                score -= kSupportDuplicateSkillPenalty;
            }
            break;
        default:
            break;
        }
        if (score > best.score)
        {
            best.score = score;
            best.skill_id = skill.id;
            best.category = skill.category;
        }
    }
    return best;
}

int CountRole(const std::array<EnemyActionIntent, kMaxEnemySlots>& intents,
              EnemyTicketRole role) noexcept
{
    int count = 0;
    for (const EnemyActionIntent& intent : intents)
    {
        if (intent.role == role)
        {
            ++count;
        }
    }
    return count;
}

EnemyTicketConfig NormalizeConfig(const EnemyTicketConfig& in) noexcept
{
    EnemyTicketConfig out = in;
    const auto mode_val = static_cast<int>(out.mode);
    if (mode_val < static_cast<int>(EnemyTicketMode::Off) ||
        mode_val > static_cast<int>(EnemyTicketMode::Custom))
    {
        out.mode = EnemyTicketMode::Auto;
    }
    out.max_attackers =
        std::clamp(out.max_attackers, kEnemyTicketAttackersMin, kEnemyTicketAttackersMax);
    out.max_aoe = std::clamp(out.max_aoe, kEnemyTicketAoeMin, kEnemyTicketAoeMax);
    out.max_support = std::clamp(out.max_support, kEnemyTicketSupportMin, kEnemyTicketSupportMax);
    out.max_defend = std::clamp(out.max_defend, kEnemyTicketDefendMin, kEnemyTicketDefendMax);
    return out;
}

} // namespace

EnemySkillCategory ClassifyEnemySkill(uint8_t targeting_flags, uint8_t type, uint8_t power,
                                      uint16_t trait_mask) noexcept
{
    const bool is_all = (targeting_flags & kTargetFlagAll) != 0U;
    const bool is_opponent = (targeting_flags & kTargetFlagOpponent) != 0U;
    const bool is_select = (targeting_flags & kTargetFlagSelect) != 0U;
    const uint8_t base_type = static_cast<uint8_t>(type & 0x03U);

    if (base_type == kAbilityTypeHeal)
    {
        return EnemySkillCategory::Heal;
    }
    if (base_type == kAbilityTypeAssist)
    {
        return is_opponent ? EnemySkillCategory::Debuff : EnemySkillCategory::Buff;
    }
    if (is_opponent)
    {
        if (is_all)
        {
            return EnemySkillCategory::OffensiveAoE;
        }
        if (power == 0U && (trait_mask & kTraitFlagAffectsStats) != 0U)
        {
            return EnemySkillCategory::Debuff;
        }
        return EnemySkillCategory::OffensiveSingle;
    }
    if (power == 0U && (trait_mask & kTraitFlagAffectsStats) != 0U)
    {
        return EnemySkillCategory::Buff;
    }
    if (!is_select && !is_all && base_type == kAbilityTypeSkill)
    {
        return EnemySkillCategory::Buff;
    }
    return EnemySkillCategory::OffensiveSingle;
}

void EnemyActionDirector::Reset() noexcept
{
    last_planned_round_ = -1;
    round_active_ = false;
    intents_.fill({});
    last_role_.fill(EnemyTicketRole::Bypass);
    rounds_since_offense_.fill(0);
    party_hits_this_round_.fill(0);
}

void EnemyActionDirector::Configure(const EnemyTicketConfig& config) noexcept
{
    config_ = NormalizeConfig(config);
    if (config_.mode == EnemyTicketMode::Off)
    {
        round_active_ = false;
        intents_.fill({});
    }
}

EnemyTicketBudget EnemyActionDirector::ResolveBudget(const EnemyTicketConfig& config,
                                                     int living_enemies) noexcept
{
    switch (config.mode)
    {
    case EnemyTicketMode::Off:
        return {};
    case EnemyTicketMode::Auto:
        if (living_enemies <= kAutoSmallPackMax)
        {
            return {
                .max_attackers = kAutoSmallAttackers,
                .max_aoe = kAutoSmallAoe,
                .max_support = kAutoSmallSupport,
                .max_defend = kAutoSmallDefend,
            };
        }
        return {
            .max_attackers = kAutoLargeAttackers,
            .max_aoe = kAutoLargeAoe,
            .max_support = kAutoLargeSupport,
            .max_defend = kAutoLargeDefend,
        };
    case EnemyTicketMode::Tactical:
        return {
            .max_attackers = kTacticalAttackers,
            .max_aoe = kTacticalAoe,
            .max_support = kTacticalSupport,
            .max_defend = kTacticalDefend,
        };
    case EnemyTicketMode::Aggressive:
        return {
            .max_attackers = kAggressiveAttackers,
            .max_aoe = kAggressiveAoe,
            .max_support = kAggressiveSupport,
            .max_defend = kAggressiveDefend,
        };
    case EnemyTicketMode::Custom:
        return {
            .max_attackers = std::clamp(config.max_attackers, kEnemyTicketAttackersMin,
                                        kEnemyTicketAttackersMax),
            .max_aoe = std::clamp(config.max_aoe, kEnemyTicketAoeMin, kEnemyTicketAoeMax),
            .max_support =
                std::clamp(config.max_support, kEnemyTicketSupportMin, kEnemyTicketSupportMax),
            .max_defend =
                std::clamp(config.max_defend, kEnemyTicketDefendMin, kEnemyTicketDefendMax),
        };
    }
    return {};
}

bool EnemyActionDirector::PlanRoundIfNeeded(const RoundPlanContext& ctx) noexcept
{
    int living_enemies = 0;
    for (const EnemySnapshot& enemy : ctx.enemies)
    {
        if (enemy.active && enemy.alive)
        {
            ++living_enemies;
        }
    }

    if (config_.mode == EnemyTicketMode::Off || ctx.is_vanilla || ctx.is_scripted || ctx.is_boss ||
        living_enemies <= kRetailEnemyCap)
    {
        round_active_ = false;
        intents_.fill({});
        party_hits_this_round_.fill(0);
        last_planned_round_ = ctx.round_number;
        return false;
    }

    if (last_planned_round_ == ctx.round_number)
    {
        return round_active_;
    }

    // Advance offense debt from the previous planned round before scoring this round.
    if (last_planned_round_ >= 0)
    {
        for (int i = 0; i < kMaxEnemySlots; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const EnemySnapshot& enemy = ctx.enemies[idx];
            if (!enemy.active || !enemy.alive)
            {
                rounds_since_offense_[idx] = 0;
                continue;
            }
            if (last_role_[idx] == EnemyTicketRole::Attack)
            {
                rounds_since_offense_[idx] = 0;
            }
            else if (last_role_[idx] != EnemyTicketRole::Bypass)
            {
                rounds_since_offense_[idx] =
                    std::min(rounds_since_offense_[idx] + 1, kMaxOffenseDebt);
            }
        }
    }

    intents_.fill({});
    party_hits_this_round_.fill(0);
    last_planned_round_ = ctx.round_number;
    round_active_ = true;

    const EnemyTicketBudget budget = ResolveBudget(config_, living_enemies);
    std::array<bool, kMaxEnemySlots> assigned{};
    std::array<bool, 256> used_support_skills{};

    bool any_ally_wounded = false;
    int worst_ally_hp_pct = kPercent;
    for (const EnemySnapshot& enemy : ctx.enemies)
    {
        if (!enemy.active || !enemy.alive)
        {
            continue;
        }
        const int hp_pct = ComputeHpPct(enemy.hp, enemy.max_hp);
        if (hp_pct < kHealAllyThresholdPct)
        {
            any_ally_wounded = true;
        }
        worst_ally_hp_pct = std::min(worst_ally_hp_pct, hp_pct);
    }

    // 1. Support tickets: prioritize healers when any ally < 60% HP, and unique buffs/debuffs.
    int support_assigned = 0;
    int heals_used = 0;
    int buffs_used = 0;
    int debuffs_used = 0;
    while (support_assigned < budget.max_support)
    {
        int best_slot = -1;
        SupportChoice best_choice{};
        for (int i = 0; i < kMaxEnemySlots; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            if (assigned[idx] || !IsEligibleForTickets(ctx.enemies[idx]))
            {
                continue;
            }
            const SupportChoice candidate =
                EvaluateSupportChoice(ctx.enemies[idx], any_ally_wounded, worst_ally_hp_pct,
                                      heals_used, buffs_used, debuffs_used, used_support_skills);
            if (candidate.score > best_choice.score)
            {
                best_choice = candidate;
                best_slot = i;
            }
        }
        if (best_slot < 0 || best_choice.score <= 0)
        {
            break;
        }
        const auto idx = static_cast<std::size_t>(best_slot);
        assigned[idx] = true;
        used_support_skills[best_choice.skill_id] = true;
        if (best_choice.category == EnemySkillCategory::Heal)
        {
            ++heals_used;
        }
        else if (best_choice.category == EnemySkillCategory::Buff)
        {
            ++buffs_used;
        }
        else if (best_choice.category == EnemySkillCategory::Debuff)
        {
            ++debuffs_used;
        }
        intents_[idx] = {
            .kind = EnemyActionKind::Ability,
            .role = EnemyTicketRole::Support,
            .skill_id = best_choice.skill_id,
            .is_aoe = false,
            .is_support = true,
            .is_offensive_single = false,
            .set_defending_flag = false,
        };
        ++support_assigned;
    }

    // 2. Attack tickets: favor offense debt (rotation), HP%, retail choice_ai, and AoE cap.
    int attackers_assigned = 0;
    int aoe_used = 0;
    while (attackers_assigned < budget.max_attackers)
    {
        int best_slot = -1;
        int best_score = -1;
        for (int i = 0; i < kMaxEnemySlots; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const EnemySnapshot& enemy = ctx.enemies[idx];
            if (assigned[idx] || !IsEligibleForTickets(enemy))
            {
                continue;
            }
            const int hp_pct = ComputeHpPct(enemy.hp, enemy.max_hp);
            const bool has_aoe =
                enemy.can_ability &&
                FindBestSkillOfCategory(enemy, EnemySkillCategory::OffensiveAoE) >= 0;
            const int score = rounds_since_offense_[idx] * kOffenseDebtWeight + hp_pct +
                              static_cast<int>(enemy.choice_ai & 0x0FU) * 2 +
                              ((has_aoe && aoe_used < budget.max_aoe) ? kAoeAvailableBonus : 0);
            if (score > best_score)
            {
                best_score = score;
                best_slot = i;
            }
        }
        if (best_slot < 0)
        {
            break;
        }
        const auto idx = static_cast<std::size_t>(best_slot);
        const EnemySnapshot& enemy = ctx.enemies[idx];
        assigned[idx] = true;

        EnemyActionIntent intent{
            .kind = EnemyActionKind::Attack,
            .role = EnemyTicketRole::Attack,
            .skill_id = 0U,
            .is_aoe = false,
            .is_support = false,
            .is_offensive_single = true,
            .set_defending_flag = false,
        };
        if (enemy.can_ability)
        {
            const int aoe_idx = FindBestSkillOfCategory(enemy, EnemySkillCategory::OffensiveAoE);
            const int single_idx =
                FindBestSkillOfCategory(enemy, EnemySkillCategory::OffensiveSingle);
            if (aoe_idx >= 0 && aoe_used < budget.max_aoe)
            {
                intent.kind = EnemyActionKind::Ability;
                intent.skill_id = enemy.skills[static_cast<std::size_t>(aoe_idx)].id;
                intent.is_aoe = true;
                intent.is_offensive_single = false;
                ++aoe_used;
            }
            else if (single_idx >= 0)
            {
                intent.kind = EnemyActionKind::Ability;
                intent.skill_id = enemy.skills[static_cast<std::size_t>(single_idx)].id;
                intent.is_aoe = false;
                intent.is_offensive_single = true;
            }
        }
        intents_[idx] = intent;
        ++attackers_assigned;
    }

    // 3. Defend tickets: favor wounded enemies (< 55% HP) or those who just attacked.
    int defend_assigned = 0;
    while (defend_assigned < budget.max_defend)
    {
        int best_slot = -1;
        int best_score = -1;
        for (int i = 0; i < kMaxEnemySlots; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const EnemySnapshot& enemy = ctx.enemies[idx];
            if (assigned[idx] || !IsEligibleForTickets(enemy) || !enemy.can_defend)
            {
                continue;
            }
            const int hp_pct = ComputeHpPct(enemy.hp, enemy.max_hp);
            int score = kPercent - hp_pct;
            if (hp_pct < kDefendWoundedThresholdPct)
            {
                score += kDefendWoundedBase +
                         (kDefendWoundedThresholdPct - hp_pct) * kDefendWoundedSlope;
            }
            if (rounds_since_offense_[idx] == 0)
            {
                score += kDefendJustAttackedBonus;
            }
            if (score > best_score)
            {
                best_score = score;
                best_slot = i;
            }
        }
        if (best_slot < 0)
        {
            break;
        }
        const auto idx = static_cast<std::size_t>(best_slot);
        assigned[idx] = true;
        intents_[idx] = {
            .kind = EnemyActionKind::Defend,
            .role = EnemyTicketRole::Defend,
            .skill_id = 0U,
            .is_aoe = false,
            .is_support = false,
            .is_offensive_single = false,
            .set_defending_flag = true,
        };
        ++defend_assigned;
    }

    // 4. Reserve enemies: examine/observe when enabled, else fall back to defend.
    for (int i = 0; i < kMaxEnemySlots; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const EnemySnapshot& enemy = ctx.enemies[idx];
        if (!IsEligibleForTickets(enemy))
        {
            intents_[idx] = {};
            continue;
        }
        if (assigned[idx])
        {
            continue;
        }
        if (config_.allow_examine)
        {
            intents_[idx] = {
                .kind = EnemyActionKind::Examine,
                .role = EnemyTicketRole::Examine,
                .skill_id = 0U,
                .is_aoe = false,
                .is_support = false,
                .is_offensive_single = false,
                .set_defending_flag = false,
            };
        }
        else
        {
            intents_[idx] = {
                .kind = EnemyActionKind::Defend,
                .role = EnemyTicketRole::Defend,
                .skill_id = 0U,
                .is_aoe = false,
                .is_support = false,
                .is_offensive_single = false,
                .set_defending_flag = enemy.can_defend,
            };
        }
    }

    for (int i = 0; i < kMaxEnemySlots; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        last_role_[idx] = intents_[idx].role;
    }
    return true;
}

EnemyActionIntent EnemyActionDirector::GetIntent(int enemy_slot) const noexcept
{
    if (!round_active_ || enemy_slot < 0 || enemy_slot >= kMaxEnemySlots)
    {
        return {};
    }
    return intents_[static_cast<std::size_t>(enemy_slot)];
}

uint8_t
EnemyActionDirector::ResolveTarget(int enemy_slot, uint8_t retail_target, bool is_single_offensive,
                                   const std::array<PartySnapshot, kMaxPartySlots>& party) noexcept
{
    if (!round_active_ || !config_.anti_dogpile || !is_single_offensive || enemy_slot < 0 ||
        enemy_slot >= kMaxEnemySlots || retail_target >= kMaxPartySlots)
    {
        return retail_target;
    }

    int min_hits = -1;
    for (int p = 0; p < kMaxPartySlots; ++p)
    {
        const PartySnapshot& member = party[static_cast<std::size_t>(p)];
        if (!member.active || !member.alive)
        {
            continue;
        }
        const int hits = party_hits_this_round_[static_cast<std::size_t>(p)];
        if (min_hits < 0 || hits < min_hits)
        {
            min_hits = hits;
        }
    }
    if (min_hits < 0)
    {
        return retail_target;
    }

    uint8_t chosen = retail_target;
    const PartySnapshot& preferred = party[static_cast<std::size_t>(retail_target)];
    const bool preferred_valid = preferred.active && preferred.alive;
    if (!preferred_valid ||
        party_hits_this_round_[static_cast<std::size_t>(retail_target)] > min_hits)
    {
        for (int step = 0; step < kMaxPartySlots; ++step)
        {
            const int candidate = (static_cast<int>(retail_target) + step) % kMaxPartySlots;
            const auto idx = static_cast<std::size_t>(candidate);
            if (party[idx].active && party[idx].alive && party_hits_this_round_[idx] == min_hits)
            {
                chosen = static_cast<uint8_t>(candidate);
                break;
            }
        }
    }
    ++party_hits_this_round_[static_cast<std::size_t>(chosen)];
    return chosen;
}

int EnemyActionDirector::RoundsSinceOffense(int enemy_slot) const noexcept
{
    if (enemy_slot < 0 || enemy_slot >= kMaxEnemySlots)
    {
        return 0;
    }
    return rounds_since_offense_[static_cast<std::size_t>(enemy_slot)];
}

int EnemyActionDirector::PartyHitsThisRound(int party_slot) const noexcept
{
    if (party_slot < 0 || party_slot >= kMaxPartySlots)
    {
        return 0;
    }
    return party_hits_this_round_[static_cast<std::size_t>(party_slot)];
}

int EnemyActionDirector::PlannedAttackers() const noexcept
{
    return CountRole(intents_, EnemyTicketRole::Attack);
}

int EnemyActionDirector::PlannedAoe() const noexcept
{
    int count = 0;
    for (const EnemyActionIntent& intent : intents_)
    {
        if (intent.role == EnemyTicketRole::Attack && intent.is_aoe)
        {
            ++count;
        }
    }
    return count;
}

int EnemyActionDirector::PlannedSupport() const noexcept
{
    return CountRole(intents_, EnemyTicketRole::Support);
}

int EnemyActionDirector::PlannedDefend() const noexcept
{
    return CountRole(intents_, EnemyTicketRole::Defend);
}

int EnemyActionDirector::PlannedExamine() const noexcept
{
    return CountRole(intents_, EnemyTicketRole::Examine);
}

// --- Thin PS1 Battle Adapter ---

namespace
{
EnemyActionDirector s_director{};
EnemyAbilityQueryFn s_ability_query_fn = nullptr;

#ifdef BOF3_PORT
bool IsLiveEnemy(const EnemyBattler& enemy) noexcept
{
    return enemy.header.flags != 0U && enemy.type != GAME_NONE && enemy.hp > 0U &&
           (enemy.status & STATUS_KO) == 0U;
}

bool IsLiveParty(const PartyMember& member) noexcept
{
    return member.header.flags != 0U && member.chr.hp > 0U && (member.chr.status & STATUS_KO) == 0U;
}

bool IsBossOrScriptedEncounter() noexcept
{
    if (BATTLE_IS_SCRIPTED() || g_Battle.boss_event_hook != nullptr)
    {
        return true;
    }
    for (int slot = 0; slot < BATTLE_ENEMY_SLOT_COUNT; ++slot)
    {
        if (!IsLiveEnemy(g_BattleEnemyBattlers[slot]))
        {
            continue;
        }
        if (ClassifyEnemyTierForSlot(slot) != sc::EnemyEncounterTier::Normal)
        {
            return true;
        }
    }
    return false;
}

RoundPlanContext CaptureRoundPlanContext() noexcept
{
    RoundPlanContext ctx{};
    ctx.is_vanilla = HookSystem::IsVanillaMode();
    ctx.is_scripted = BATTLE_IS_SCRIPTED();
    ctx.is_boss = IsBossOrScriptedEncounter();
    ctx.round_number = GetEncounterBattleTurns();

    for (int slot = 0; slot < BATTLE_ENEMY_SLOT_COUNT && slot < kMaxEnemySlots; ++slot)
    {
        const EnemyBattler& src = g_BattleEnemyBattlers[slot];
        EnemySnapshot& dst = ctx.enemies[static_cast<std::size_t>(slot)];
        dst.active = src.header.flags != 0U && src.type != GAME_NONE;
        dst.alive = IsLiveEnemy(src);
        dst.confused = (src.status & STATUS_CONFUSED) != 0U;
        dst.charging = (src.turn.action_flags.value & BATTLER_ACTION_CHARGING) != 0U;
        dst.can_defend = (src.event_flags & ENEMY_EVENT_DEFEND) != 0U;
        dst.can_ability = (src.event_flags & ENEMY_EVENT_ABILITY) != 0U;
        dst.choice_ai = src.choice_ai;
        dst.hp = src.hp;
        dst.max_hp = static_cast<uint16_t>(std::max<int>(src.stats.max_hp, src.hp));
        dst.ap = src.ap;
        for (int s = 0; s < ENEMY_SKILL_COUNT && s < kMaxEnemySkills; ++s)
        {
            const uint8_t skill_id = src.skills[s];
            EnemySkillInfo& out_skill = dst.skills[static_cast<std::size_t>(s)];
            out_skill.id = skill_id;
            if (skill_id == 0U || skill_id >= ABILITY_COUNT)
            {
                continue;
            }
            uint8_t targeting_flags = 0U;
            uint8_t type = 0U;
            uint8_t cost = 0U;
            uint8_t power = 0U;
            uint16_t traits = 0U;
            if (s_ability_query_fn == nullptr ||
                !s_ability_query_fn(skill_id, &targeting_flags, &type, &cost, &power, &traits))
            {
                continue;
            }
            out_skill.ap_cost = cost;
            out_skill.category = ClassifyEnemySkill(targeting_flags, type, power, traits);
            out_skill.usable = dst.can_ability && cost <= src.ap;
        }
    }

    for (int p = 0; p < PARTY_SLOT_COUNT && p < kMaxPartySlots; ++p)
    {
        const PartyMember& src = g_Game.members[p];
        PartySnapshot& dst = ctx.party[static_cast<std::size_t>(p)];
        dst.active = src.header.flags != 0U && p < static_cast<int>(g_Battle.party_count);
        dst.alive = IsLiveParty(src);
        dst.hp = static_cast<uint16_t>(std::max<int>(src.chr.hp, 0));
        dst.max_hp = static_cast<uint16_t>(std::max<int>(src.chr.stats.max_hp, src.chr.hp));
    }
    return ctx;
}

uint8_t PickLowestHpLivingEnemySlot(uint8_t fallback_slot) noexcept
{
    uint8_t best_slot = fallback_slot;
    uint16_t best_hp = 0xFFFFU;
    for (int i = 0; i < BATTLE_ENEMY_SLOT_COUNT; ++i)
    {
        const EnemyBattler& enemy = g_BattleEnemyBattlers[i];
        if (!IsLiveEnemy(enemy))
        {
            continue;
        }
        if (enemy.hp < best_hp)
        {
            best_hp = enemy.hp;
            best_slot = enemy.slot;
        }
    }
    return best_slot;
}

uint8_t PickFirstLivingPartySlot() noexcept
{
    for (int p = 0; p < PARTY_SLOT_COUNT; ++p)
    {
        if (IsLiveParty(g_Game.members[p]))
        {
            return static_cast<uint8_t>(p);
        }
    }
    return GAME_NONE;
}

uint8_t
ResolveAbilityTargetSelector(const EnemyBattler& enemy, int enemy_slot, uint8_t skill_id,
                             const std::array<PartySnapshot, kMaxPartySlots>& party) noexcept
{
    uint8_t targeting = 0U;
    uint8_t type = 0U;
    uint8_t cost = 0U;
    uint8_t power = 0U;
    uint16_t traits = 0U;
    if (s_ability_query_fn == nullptr ||
        !s_ability_query_fn(skill_id, &targeting, &type, &cost, &power, &traits))
    {
        return enemy.slot;
    }
    const bool has_flag1 = (enemy.event_flags & 1U) != 0U;
    if ((targeting & kTargetFlagAll) != 0U)
    {
        if ((targeting & kTargetFlagBothSides) != 0U && (targeting & kTargetFlagSelect) == 0U)
        {
            return 0xC0U;
        }
        if ((targeting & kTargetFlagOpponent) != 0U)
        {
            return has_flag1 ? 0x40U : 0x80U;
        }
        return has_flag1 ? 0x80U : 0x40U;
    }
    if ((targeting & kTargetFlagSelect) == 0U)
    {
        return enemy.slot;
    }
    if ((targeting & kTargetFlagOpponent) != 0U)
    {
        uint8_t base_target = g_Battle.target_selector;
        if (base_target >= PARTY_SLOT_COUNT || !party[static_cast<std::size_t>(base_target)].alive)
        {
            base_target = PickFirstLivingPartySlot();
        }
        return s_director.ResolveTarget(enemy_slot, base_target, true, party);
    }
    return PickLowestHpLivingEnemySlot(enemy.slot);
}
#endif
} // namespace

void SetEnemyAbilityQueryFn(EnemyAbilityQueryFn fn) noexcept
{
    s_ability_query_fn = fn;
}

void ConfigureEnemyActionDirector(const EnemyTicketConfig& config) noexcept
{
    s_director.Configure(config);
}

void ResetEnemyActionDirector() noexcept
{
    s_director.Reset();
}

void ApplyEnemyActionTickets(int enemy_slot) noexcept
{
#ifndef BOF3_PORT
    (void)enemy_slot;
#else
    if (enemy_slot < 0 || enemy_slot >= BATTLE_ENEMY_SLOT_COUNT || HookSystem::IsVanillaMode() ||
        s_director.Config().mode == EnemyTicketMode::Off)
    {
        return;
    }

    EnemyBattler& enemy = g_BattleEnemyBattlers[enemy_slot];
    if (!IsLiveEnemy(enemy) || (enemy.status & STATUS_CONFUSED) != 0U ||
        (enemy.turn.action_flags.value & BATTLER_ACTION_CHARGING) != 0U)
    {
        return;
    }

    const RoundPlanContext ctx = CaptureRoundPlanContext();
    if (!s_director.PlanRoundIfNeeded(ctx))
    {
        return;
    }

    const EnemyActionIntent intent = s_director.GetIntent(enemy_slot);
    switch (intent.kind)
    {
    case EnemyActionKind::Bypass:
        return;
    case EnemyActionKind::Attack:
    {
        enemy.turn.damage_flags.value &= ~static_cast<uint32_t>(BATTLER_DAMAGE_DEFENDING);
        g_Battle.action_type = BATTLE_ACTION_ATTACK;
        uint8_t target = g_Battle.target_selector;
        if (target >= PARTY_SLOT_COUNT || !ctx.party[static_cast<std::size_t>(target)].alive)
        {
            target = PickFirstLivingPartySlot();
        }
        g_Battle.target_selector = s_director.ResolveTarget(enemy_slot, target, true, ctx.party);
        enemy.turn.command.type = BATTLE_COMMAND_ATTACK;
        break;
    }
    case EnemyActionKind::Defend:
        g_Battle.action_type = BATTLE_ACTION_DEFEND;
        if (intent.set_defending_flag)
        {
            enemy.turn.damage_flags.value |= BATTLER_DAMAGE_DEFENDING;
        }
        g_Battle.target_selector = enemy.slot;
        enemy.turn.command.type = BATTLE_COMMAND_DEFEND;
        break;
    case EnemyActionKind::Ability:
        enemy.turn.damage_flags.value &= ~static_cast<uint32_t>(BATTLER_DAMAGE_DEFENDING);
        g_Battle.action_type = BATTLE_ACTION_ABILITY;
        enemy.turn.command.id = intent.skill_id;
        g_Battle.target_selector =
            ResolveAbilityTargetSelector(enemy, enemy_slot, intent.skill_id, ctx.party);
        enemy.turn.command.type = BATTLE_COMMAND_ABILITY;
        break;
    case EnemyActionKind::Examine:
        enemy.turn.damage_flags.value &= ~static_cast<uint32_t>(BATTLER_DAMAGE_DEFENDING);
        g_Battle.target_selector = GAME_NONE;
        g_Battle.action_type = BATTLE_ACTION_NONE;
        enemy.turn.command.type = BATTLE_COMMAND_EXAMINE;
        break;
    }
#endif
}

int EnemyActionTicketsPostFuncId() noexcept
{
#ifdef BOF3_PORT
    return HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION_POST;
#else
    return -1;
#endif
}

// NOLINTNEXTLINE(readability-non-const-parameter)
int EnemyActionTicketsHandlePostFunc(int id, int32_t* out_ret, va_list args) noexcept
{
    const int enemy_slot = va_arg(args, int);
    (void)out_ret;
#ifdef BOF3_PORT
    if (id != HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION_POST)
    {
        return 0;
    }
    ApplyEnemyActionTickets(enemy_slot);
#else
    (void)id;
    (void)enemy_slot;
#endif
    return 0;
}

} // namespace bof3
