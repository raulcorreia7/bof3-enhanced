#include "rewards.h"

#include "game/item.h"
#include "game/state.h"

#include "../formulas/calc_abilities.h"
#include "../formulas/calc_rules.h"
#include "../qol/party_swap.h"
#include "battle/records.h"
#include "runtime/scaling_math.h"
#include "runtime/scaling_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
extern "C"
{
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/records.h"

#include "area/map.h"
#include "common/fixed.h"
#include "common/geometry.h"
#include "common/util.h"
#include "engine/area/collision/collision.h"
#include "engine/game/00/data.h"
#include "engine/game/00/game_00.h"
#include "menu/inventory.h"
#include "slus/exports.h"
#include "sys/actor.h"

#include <platform/native/types.h>
}
#include "hooks/mods.h"
#include "match/bss_aliases.h"
#include "menu/save_data.h"

namespace sc = runtime::detail;

enum
{
    kStealPitySteps = 4,
    kStealEnemySlots = 8,
    kStealFairMissCap = 8,
    kDropEnemyTypes = 256,
    kDropModernStep = 16,
    kDropModernMissCap = 16,
    kDropLuckyStep = 32,
    kDropLuckyMissCap = 8,
    kStealModernStep = 32,
    kStealLuckyStep = 64,
    kEscapeModernFloor = 36,
    kEscapeModernStep = 14,
    kEscapeLuckyBonus = 16,
    kEscapeLuckyFloor = 48,
    kEscapeLuckyStep = 16,
    kEscapePityBonus1 = 12,
    kEscapePityFloor1 = 42,
    kEscapePityBonus2 = 28,
    kEscapePityFloor2 = 56,
    kCritModernBonus = 2,
    kCritLuckyBonus = 5,
    kLuckyExtraEdgePct = 2,
    kEvadeModernBonus = 2,
    kEvadeLuckyBonus = 4,
    kEvadeBonusCap = 75,
    kRngModeOriginal = 0,
    kRngModeModern = 1,
    kRngModeLucky = 2,
    kRngModeRawModern = 3,
    kLearnAbilitySlots = 256,
    kLearnPityMaxShift = 7,
    kEncounterDisableThreshold = 0x7FFFFFFF,
    kFishingNoSnapThreshold = 0x7FFFFFFF,
    kBattleVictory = 1,
    kDrakNativeLevelFloor = 45,
    kEnemyTypeByteMask = 0xFF,
    kSkillAgiHalfDivisor = 2,
    kLowHpDivisor = 4U,
    kAllNegativeStatusMask =
        static_cast<uint16_t>(STATUS_AILMENT_MASK | STATUS_UNK_0 | STATUS_UNK_1),
    kLearnModePity = 1,
    kLearnModeDouble = 2,
    kLearnModeGuaranteed = 3,
    kLearnModeFast = 4,
    kStealModePity = 1,
    kStealModeDouble = 2,
    kStealModeTriple = 3,
    kStealModeGuaranteed = 4,
    kStealTripleMultiplier = 3,
    kEscapeModeDouble = 1,
    kEscapeModeGuaranteed = 2,
    kEscapeModePity = 3,
    kFishingModeForgiving = 1,
    kFishingModeRelaxed = 2,
    kFishingModeNoSnap = 3,
    kFishingWindowNumerator = 3,
    kFishingWindowDenominator = 2,
    kRecoveryModeCleanse = 1,
    kRecoveryModeRevive = 2,
    kRecoveryModeFull = 3,
    kBattleDefeat = 2,
    kBattleEndToArea = 3,
    kBattleWriteBackComplete = 4,
    kPartyFlagKo = 0x04U,
    kCharacterStatCount = 6,
    kTurnRegenBaseBp = 200U,
    kTurnRegenApBaseBp = 225U,
    kTurnRegenStatSoftCap = 200U,
    kTurnRegenStatDivisor = 2U,
    kPecoRegenPercent = 110U,
    kPecoDrainPercent = 90U,
    kFieldRegenBaseHpRate = 25U,
    kFieldRegenBaseHpFlat = 800U,
    kFieldRegenBaseApRate = 20U,
    kFieldRegenBaseApFlat = 550U,
};

static RewardOptions s_options = {
    .leveling_speed = sc::kPercent,
    .zenny_multiplier = 1,
    .drop_rate_multiplier = 1,
    .item_multiplier = 1,
    .encounter_rate_percent = sc::kPercent,
    .learn_rate_percent = sc::kRatePercentDefault,
    .steal_rate_percent = sc::kRatePercentDefault,
    .escape_rate_percent = sc::kRatePercentDefault,
    .max_level = sc::kMaxLevelRetail,
    .ap_cost_percent = sc::kPercent,
    .dragon_ap_percent = sc::kPercent,
    .shop_buy_percent = sc::kPercent,
    .shop_sell_percent = sc::kPercent,
    .fairy_speed = 1,
};

enum class CombatActionKind : uint8_t
{
    None = 0,
    Ability,
    Item,
};

struct ActiveCombatAction
{
    CombatActionKind kind = CombatActionKind::None;
    int actor = -1;
    int target = -1;
    int id = 0;
    int item_category = 0;
    bool heal_scaled_in_hook = false;
    bool spell_crit_visual_triggered = false;
};

static RewardsLevelUpFn s_level_up_fn = nullptr;
static RewardsLevelUpFn s_level_up_note_fn = nullptr;
static RewardsExtendedLevelUpFn s_extended_level_up_fn = nullptr;
static RewardsAutoSortFn s_auto_sort_fn = nullptr;
static RewardsNextLevelExpFn s_next_level_exp_fn = nullptr;
static RewardsAbilityMagicFn s_ability_magic_fn = nullptr;
static RewardsAbilityCategoryFn s_ability_category_fn = nullptr;
static RewardsAbilityInfoFn s_ability_info_fn = nullptr;
static RewardsQueueEnemySpawnFn s_queue_enemy_spawn_fn = nullptr;
static RewardsRebuildStatsFn s_rebuild_stats_fn = nullptr;
static RewardsSpellCritVisualFn s_spell_crit_visual_fn = nullptr;
static RewardsGameLoadedFn s_game_loaded_fn = nullptr;
static bool s_reinforcements_queued_for_battle = false;
static int s_queued_reinforcements_count = 0;
static int s_battle_difficulty_pct = sc::kPercent;
static bool s_casino_payout_scaled = false;
enum class PostBattleRecoveryPhase : uint8_t
{
    Idle = 0,
    PendingWriteBack = 1,
    Completed = 2,
};
static PostBattleRecoveryPhase s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
static bool s_battle_defeated = false;
static bool s_pending_field_flag_clear = false;
static sc::DragonTrialDirectorState s_director_state{};
static int s_battle_turns = 0;
static bool s_battle_is_boss = false;
static bool s_battle_is_scripted = false;
static int s_current_exp_slot = -1;
static ActiveCombatAction s_active_action{};
static int s_enemy_native_level[BATTLE_ENEMY_SLOT_COUNT] = {0};
static int s_enemy_effective_level[BATTLE_ENEMY_SLOT_COUNT] = {0};
static uint8_t s_steal_misses[kStealEnemySlots] = {0};
static int s_last_steal_slot = -1;
static uint8_t s_drop_misses[kDropEnemyTypes] = {0};
static int s_last_drop_enemy_type = -1;
static uint8_t s_learn_attempts[kLearnAbilitySlots] = {0};
static int64_t s_last_battle_exp = 0;
static uint64_t s_hp_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_ap_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_battle_hp_regen_acc[COMBATANT_COUNT] = {0};
static uint64_t s_battle_ap_regen_acc[COMBATANT_COUNT] = {0};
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
static uint64_t s_spell_crit_rng = kSpellCritSeed;
static uint64_t s_spell_crit_seq = 0U;
static bool s_last_hit_spell_crit = false;
static int s_field_regen_sign = 0;
static int s_battle_regen_sign = 0;
static bool s_forced_auto_run = false;
static u8 s_saved_auto_run = 0U;
static int32_t s_sort_orders[HOOK_SORT_LIST_COUNT];
static uint8_t s_sort_orders_init = 0;
static uint8_t s_sort_orders_dirty = 0;

static void EnsureSortOrdersInit()
{
    unsigned i;
    if (s_sort_orders_init != 0U)
    {
        return;
    }
    for (i = 0; i < HOOK_SORT_LIST_COUNT; ++i)
    {
        s_sort_orders[i] = HOOK_SORT_ORDER_NONE;
    }
    s_sort_orders_init = 1U;
}

void Rewards_SetSortOrders(const int32_t* orders, size_t count)
{
    size_t i;
    EnsureSortOrdersInit();
    for (i = 0; i < HOOK_SORT_LIST_COUNT; ++i)
    {
        if (orders != nullptr && i < count && orders[i] > HOOK_SORT_ORDER_MANUAL &&
            orders[i] <= HOOK_SORT_ORDER_TYPE)
        {
            s_sort_orders[i] = orders[i];
        }
        else
        {
            s_sort_orders[i] = HOOK_SORT_ORDER_NONE;
        }
    }
    s_sort_orders_dirty = 0U;
}

static void DispatchAutoSort(int list_id, int character_index, int ability_id)
{
    EnsureSortOrdersInit();
    if (s_options.always_sort == 0U || s_auto_sort_fn == nullptr)
    {
        return;
    }
    s_auto_sort_fn(list_id, character_index, ability_id, s_sort_orders, HOOK_SORT_LIST_COUNT);
}

void Rewards_SetAutoSortFn(RewardsAutoSortFn fn)
{
    s_auto_sort_fn = fn;
}

int Rewards_PollSortOrders(int32_t* out, size_t capacity, size_t* count_out)
{
    size_t i;
    EnsureSortOrdersInit();
    if (s_sort_orders_dirty == 0U || out == nullptr || capacity < HOOK_SORT_LIST_COUNT)
    {
        return 0;
    }
    for (i = 0; i < HOOK_SORT_LIST_COUNT; ++i)
    {
        out[i] = s_sort_orders[i];
    }
    if (count_out != nullptr)
    {
        *count_out = HOOK_SORT_LIST_COUNT;
    }
    s_sort_orders_dirty = 0U;
    return 1;
}

static uint32_t s_runtime_level_lock_override = 0U;
static uint32_t s_runtime_level_lock_value = 0U;

static int32_t ClampApCostPercent(int32_t value)
{
    return std::clamp(value, static_cast<int32_t>(sc::kApCostPercentMin),
                      static_cast<int32_t>(sc::kApCostPercentMax));
}

static int32_t ClampCombatScaling(int32_t value)
{
    return std::clamp(value, static_cast<int32_t>(sc::kCombatScalingMinPercent),
                      static_cast<int32_t>(sc::kCombatScalingMaxPercent));
}

static void NormalizeRewardMultipliers(RewardOptions& out)
{
    if (out.explicit_zeros != 0U)
    {
        out.zenny_multiplier = std::clamp<int32_t>(out.zenny_multiplier, sc::kMinCheatMultiplier,
                                                   sc::kMaxCheatMultiplier);
        out.drop_rate_multiplier = std::clamp<int32_t>(
            out.drop_rate_multiplier, sc::kMinCheatMultiplier, sc::kMaxCheatMultiplier);
        out.item_multiplier = std::clamp<int32_t>(out.item_multiplier, sc::kMinCheatMultiplier,
                                                  sc::kMaxCheatMultiplier);
        out.fish_multiplier = std::clamp<int32_t>(out.fish_multiplier, sc::kMinCheatMultiplier,
                                                  sc::kMaxFishMultiplier);
        out.shop_buy_percent = std::clamp<int32_t>(out.shop_buy_percent, sc::kShopPricePercentMin,
                                                   sc::kShopPricePercentMax);
        out.shop_sell_percent = std::clamp<int32_t>(out.shop_sell_percent, sc::kShopPricePercentMin,
                                                    sc::kShopPricePercentMax);
        out.encounter_rate_percent = std::clamp<int32_t>(
            out.encounter_rate_percent, sc::kEncounterRateMinPercent, sc::kEncounterRateMaxPercent);
        return;
    }
    if (out.zenny_multiplier <= 0)
    {
        out.zenny_multiplier = 1;
    }
    if (out.drop_rate_multiplier <= 0)
    {
        out.drop_rate_multiplier = 1;
    }
    if (out.item_multiplier <= 0)
    {
        out.item_multiplier = 1;
    }
    if (out.fish_multiplier <= 0)
    {
        out.fish_multiplier = 1;
    }
    if (out.shop_buy_percent == 0 && out.shop_sell_percent == 0 && out.fairy_speed == 0)
    {
        /* Zero-initialized tail: 0 was not a valid shop/fairy value. */
        out.encounter_rate_percent = sc::kPercent;
        out.ap_cost_percent = sc::kPercent;
        out.dragon_ap_percent = sc::kPercent;
        out.shop_buy_percent = sc::kPercent;
        out.shop_sell_percent = sc::kPercent;
        out.fairy_speed = 1;
    }
}

static void NormalizeScalingOptions(RewardOptions& out)
{
    out.difficulty_scaling_mode =
        std::clamp(out.difficulty_scaling_mode, static_cast<int32_t>(sc::kDifficultyModeOff),
                   static_cast<int32_t>(sc::kMaxDifficultyMode));
    out.monster_level_scaling =
        std::clamp(out.monster_level_scaling, static_cast<int32_t>(sc::kAreaScalingOff),
                   static_cast<int32_t>(sc::kAreaScalingCustom));
    out.monster_level_offset =
        std::clamp(out.monster_level_offset, static_cast<int32_t>(sc::kAreaScalingOffsetMin),
                   static_cast<int32_t>(sc::kAreaScalingOffsetMax));
    out.monster_level_target =
        std::clamp(out.monster_level_target, static_cast<int32_t>(sc::kAreaScalingTargetMin),
                   static_cast<int32_t>(sc::kAreaScalingTargetMax));
    out.world_tier = std::clamp(out.world_tier, static_cast<int32_t>(sc::kWorldTierMin),
                                static_cast<int32_t>(sc::kWorldTierMax));
    out.dragon_trial_director =
        std::clamp(out.dragon_trial_director, static_cast<int32_t>(sc::kDirectorOff),
                   static_cast<int32_t>(sc::kMaxDirectorMode));
    if (out.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial)
    {
        out.monster_level_scaling = sc::kAreaScalingOff;
    }
    else if (out.difficulty_scaling_mode == sc::kDifficultyModeEnemyLevel)
    {
        out.world_tier = sc::kWorldTierNeutral;
    }
    else if (out.world_tier != sc::kWorldTierNeutral)
    {
        out.difficulty_scaling_mode = sc::kDifficultyModeDragonTrial;
        out.monster_level_scaling = sc::kAreaScalingOff;
    }
    else if (out.monster_level_scaling > sc::kAreaScalingOff)
    {
        out.difficulty_scaling_mode = sc::kDifficultyModeEnemyLevel;
        out.world_tier = sc::kWorldTierNeutral;
    }
    if (out.difficulty_scaling_mode != sc::kDifficultyModeDragonTrial)
    {
        out.dragon_trial_director = sc::kDirectorOff;
    }
    out.field_step_regen =
        std::clamp(out.field_step_regen, static_cast<int32_t>(sc::kFieldStepRegenOff),
                   static_cast<int32_t>(sc::kFieldStepRegenCustom));
    out.field_step_regen_percent = std::clamp(out.field_step_regen_percent,
                                              static_cast<int32_t>(sc::kFieldStepRegenPercentMin),
                                              static_cast<int32_t>(sc::kFieldStepRegenPercentMax));
    out.magic_int_scaling = ClampCombatScaling(out.magic_int_scaling);
    out.healing_int_scaling = ClampCombatScaling(out.healing_int_scaling);
    out.skill_pwr_scaling = ClampCombatScaling(out.skill_pwr_scaling);
    out.crit_agi_scaling = ClampCombatScaling(out.crit_agi_scaling);
    out.turn_speed_scaling = ClampCombatScaling(out.turn_speed_scaling);
    out.battle_regen_percent = ClampCombatScaling(out.battle_regen_percent);
}

static void NormalizeRateOptions(RewardOptions& out)
{
    out.rng_mode = std::clamp(out.rng_mode, 0, sc::kMaxRngMode);
    out.scaling_curve = std::clamp(out.scaling_curve, 0, sc::kMaxScaleCurve);
    out.enemy_pack_scaling =
        std::clamp(out.enemy_pack_scaling, static_cast<int32_t>(sc::kEnemyPackOff),
                   static_cast<int32_t>(sc::kMaxEnemyPackScaling));
    out.boss_scaling_mode =
        std::clamp(out.boss_scaling_mode, static_cast<int32_t>(sc::kBossScalingNative),
                   static_cast<int32_t>(sc::kMaxBossScalingMode));
    const bool keep_zero = out.explicit_zeros != 0U;
    out.learn_rate_percent =
        (!keep_zero && out.learn_rate_percent == 0)
            ? sc::kRatePercentDefault
            : std::clamp(out.learn_rate_percent, sc::kRatePercentMin, sc::kLearnRatePercentMax);
    out.steal_rate_percent =
        (!keep_zero && out.steal_rate_percent == 0)
            ? sc::kRatePercentDefault
            : std::clamp(out.steal_rate_percent, sc::kRatePercentMin, sc::kStealRatePercentMax);
    out.escape_rate_percent =
        (!keep_zero && out.escape_rate_percent == 0)
            ? sc::kRatePercentDefault
            : std::clamp(out.escape_rate_percent, sc::kRatePercentMin, sc::kEscapeRatePercentMax);
    out.max_level = (!keep_zero && out.max_level <= 0)
                        ? sc::kMaxLevelRetail
                        : std::clamp(out.max_level, sc::kMaxLevelRetail, sc::kMaxLevelUnlocked);
}

static RewardOptions NormalizeOptions(const RewardOptions* in)
{
    RewardOptions out = *in;
    NormalizeRewardMultipliers(out);
    if (out.explicit_zeros != 0U)
    {
        out.leveling_speed = std::clamp<int32_t>(out.leveling_speed, sc::kLevelingSpeedMinPercent,
                                                 sc::kLevelingSpeedMaxPercent);
        out.fairy_speed =
            std::clamp<int32_t>(out.fairy_speed, sc::kFairySpeedMin, sc::kFairySpeedMax);
    }
    else
    {
        if (out.leveling_speed <= 0)
        {
            out.leveling_speed = sc::kPercent;
        }
        out.leveling_speed = std::min<int32_t>(out.leveling_speed, sc::kLevelingSpeedMaxPercent);
        out.fairy_speed = std::clamp<int32_t>(out.fairy_speed, 1, sc::kFairySpeedMax);
    }
    out.ap_cost_percent = ClampApCostPercent(out.ap_cost_percent);
    out.dragon_ap_percent = ClampApCostPercent(out.dragon_ap_percent);
    NormalizeRateOptions(out);
    NormalizeScalingOptions(out);
    return out;
}

static void ApplyEncounterSpawnScaling();
static void RestoreRetailEncounterSpawnChances();

static int EffectiveWorldTier() noexcept
{
    if (s_options.difficulty_scaling_mode != sc::kDifficultyModeDragonTrial ||
        s_options.dragon_trial_director <= sc::kDirectorOff)
    {
        return s_options.world_tier;
    }
    return std::clamp(s_director_state.active_tier, static_cast<int>(sc::kWorldTierMin),
                      static_cast<int>(sc::kWorldTierMax));
}

static void SyncDirectorOptions() noexcept
{
    const int prev_baseline = s_director_state.baseline_tier;
    s_director_state.baseline_tier = s_options.world_tier;
    if (s_options.difficulty_scaling_mode != sc::kDifficultyModeDragonTrial ||
        s_options.dragon_trial_director <= sc::kDirectorOff)
    {
        sc::ResetDirectorDisabled(s_director_state);
        return;
    }
    if (s_director_state.phase == sc::DirectorPhase::Disabled ||
        prev_baseline != s_director_state.baseline_tier)
    {
        s_director_state.active_tier =
            std::clamp(s_director_state.baseline_tier, static_cast<int>(sc::kWorldTierMin),
                       static_cast<int>(sc::kWorldTierMax));
        s_director_state.phase = sc::DirectorPhase::Calibrating;
        s_director_state.stomp_streak = 0;
        s_director_state.struggle_streak = 0;
        s_director_state.cooldown_battles = 0;
    }
}

static void SyncAlwaysRunLatch(bool enable) noexcept
{
    if (enable)
    {
        if (!s_forced_auto_run)
        {
            s_saved_auto_run = g_SaveData.auto_run;
            s_forced_auto_run = true;
        }
        g_SaveData.auto_run = 1U;
    }
    else if (s_forced_auto_run)
    {
        g_SaveData.auto_run = s_saved_auto_run;
        s_forced_auto_run = false;
    }
}

void Rewards_Configure(const RewardOptions* options)
{
    if (options == nullptr)
    {
        return;
    }
    s_options = NormalizeOptions(options);
    SyncDirectorOptions();
    if (s_options.monster_level_scaling <= sc::kAreaScalingOff &&
        EffectiveWorldTier() == sc::kWorldTierNeutral)
    {
        s_battle_difficulty_pct = sc::kPercent;
    }
    ApplyEncounterSpawnScaling();
    SyncAlwaysRunLatch(s_options.always_run != 0U);
}

void Rewards_SetLevelUpFn(RewardsLevelUpFn fn)
{
    s_level_up_fn = fn;
}

void Rewards_SetLevelUpNoteFn(RewardsLevelUpFn fn)
{
    s_level_up_note_fn = fn;
}

void Rewards_SetExtendedLevelUpFn(RewardsExtendedLevelUpFn fn)
{
    s_extended_level_up_fn = fn;
}

void Rewards_SetNextLevelExpFn(RewardsNextLevelExpFn fn)
{
    s_next_level_exp_fn = fn;
}

void Rewards_SetAbilityMagicFn(RewardsAbilityMagicFn fn)
{
    s_ability_magic_fn = fn;
}

void Rewards_SetAbilityCategoryFn(RewardsAbilityCategoryFn fn)
{
    s_ability_category_fn = fn;
}

void Rewards_SetAbilityInfoFn(RewardsAbilityInfoFn fn)
{
    s_ability_info_fn = fn;
}

void Rewards_SetQueueEnemySpawnFn(RewardsQueueEnemySpawnFn fn)
{
    s_queue_enemy_spawn_fn = fn;
}

void Rewards_SetRebuildStatsFn(RewardsRebuildStatsFn fn)
{
    s_rebuild_stats_fn = fn;
}

void Rewards_SetSpellCritVisualFn(RewardsSpellCritVisualFn fn)
{
    s_spell_crit_visual_fn = fn;
}

void Rewards_SetGameLoadedFn(RewardsGameLoadedFn fn)
{
    s_game_loaded_fn = fn;
}

static void ClearActiveCombatAction() noexcept
{
    s_active_action = {};
}

static void ResetEnemyLevelTracking()
{
    memset(s_enemy_native_level, 0, sizeof(s_enemy_native_level));
    memset(s_enemy_effective_level, 0, sizeof(s_enemy_effective_level));
}

static void ResetStealState()
{
    unsigned i;
    for (i = 0; i < kStealEnemySlots; ++i)
    {
        s_steal_misses[i] = 0;
    }
    s_last_steal_slot = -1;
}

void Rewards_ResetRuntime(void)
{
    unsigned i;
    ResetStealState();
    memset(s_drop_misses, 0, sizeof(s_drop_misses));
    s_last_drop_enemy_type = -1;
    for (i = 0; i < kLearnAbilitySlots; ++i)
    {
        s_learn_attempts[i] = 0;
    }
    s_last_battle_exp = 0;
    memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
    memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    s_field_regen_sign = 0;
    s_battle_regen_sign = 0;
    s_spell_crit_rng = kSpellCritSeed;
    s_spell_crit_seq = 0U;
    s_last_hit_spell_crit = false;
    ResetEnemyLevelTracking();
    RestoreRetailEncounterSpawnChances();
    s_reinforcements_queued_for_battle = false;
    s_queued_reinforcements_count = 0;
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_runtime_level_lock_override = 0U;
    s_runtime_level_lock_value = 0U;
    s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    s_battle_defeated = false;
    s_pending_field_flag_clear = false;
    s_forced_auto_run = false;
    s_saved_auto_run = 0U;
    s_director_state = {};
    s_director_state.baseline_tier = s_options.world_tier;
    s_director_state.active_tier = s_options.world_tier;
    s_battle_turns = 0;
    s_battle_is_boss = false;
    s_battle_is_scripted = false;
    s_current_exp_slot = -1;
    ClearActiveCombatAction();
}

static int CharacterSlotFromID(int char_id)
{
    switch (char_id)
    {
    case CHAR_ID_RYU_YOUNG:
    case CHAR_ID_RYU_ADULT:
    case CHAR_ID_RYU_PAJAMAS:
        return CHAR_INDEX_RYU;
    case CHAR_ID_NINA_YOUNG:
    case CHAR_ID_NINA_ADULT:
        return CHAR_INDEX_NINA;
    case CHAR_ID_GARR:
        return CHAR_INDEX_GARR;
    case CHAR_ID_TEEPO:
        return CHAR_INDEX_TEEPO;
    case CHAR_ID_REI:
        return CHAR_INDEX_REI;
    case CHAR_ID_MOMO:
        return CHAR_INDEX_MOMO;
    case CHAR_ID_PECO:
        return CHAR_INDEX_PECO;
    case CHAR_ID_WHELP:
        return CHAR_INDEX_WHELP;
    default:
        return -1;
    }
}

bool Rewards_LevelLocked(int char_index)
{
    if (char_index < 0 || char_index >= CHAR_INDEX_COUNT)
    {
        return false;
    }
    const uint32_t bit = 1U << (unsigned)char_index;
    if ((s_runtime_level_lock_override & bit) != 0U)
    {
        return (s_runtime_level_lock_value & bit) != 0U;
    }
    return (s_options.level_lock & bit) != 0U;
}

void Rewards_SetLevelLocked(int char_index, bool locked)
{
    if (char_index < 0 || char_index >= CHAR_INDEX_COUNT)
    {
        return;
    }
    const uint32_t bit = 1U << (unsigned)char_index;
    s_runtime_level_lock_override |= bit;
    if (locked)
    {
        s_runtime_level_lock_value |= bit;
    }
    else
    {
        s_runtime_level_lock_value &= ~bit;
    }
}

uint32_t Rewards_LevelLockExpCap(int char_index)
{
    if (char_index < 0 || char_index >= CHAR_INDEX_COUNT || !Rewards_LevelLocked(char_index))
    {
        return static_cast<uint32_t>(sc::kSafeRewardCeiling);
    }
    if (s_next_level_exp_fn != nullptr)
    {
        const uint32_t next_exp = s_next_level_exp_fn(char_index);
        return next_exp > 0U ? next_exp - 1U : static_cast<uint32_t>(sc::kSafeRewardCeiling);
    }
    return g_SaveData.characters[char_index].exp;
}

int Rewards_CharApplyLevelUpsFuncId(void)
{
    return HOOK_FUNC_CHAR_APPLY_LEVEL_UPS;
}

// NOLINTNEXTLINE(readability-non-const-parameter)
int Rewards_HandleLevelUpFunc(int id, int32_t* out_ret, va_list args)
{
    const int char_index = va_arg(args, int);
    (void)out_ret;
    if (id != HOOK_FUNC_CHAR_APPLY_LEVEL_UPS)
    {
        return 0;
    }
    if (Rewards_LevelLocked(char_index))
    {
        return 1;
    }
    if (s_options.max_level > sc::kMaxLevelRetail && s_extended_level_up_fn != nullptr)
    {
        s_extended_level_up_fn(char_index, s_options.max_level, s_options.scaling_curve);
        return 1;
    }
    return 0;
}

static bool IsPartySlot(int slot)
{
    return slot >= 0 && slot < BATTLE_PARTY_CHARACTERS_COUNT;
}

static sc::EnemyEncounterTier ClassifyEnemyTierForSlot(int enemy_slot) noexcept
{
    uint8_t enemy_type = 0U;
    if (enemy_slot >= 0 && enemy_slot < BATTLE_ENEMY_SLOT_COUNT)
    {
        enemy_type = g_BattleEnemyBattlers[enemy_slot].enemy_id.byte.type;
    }
    return sc::ClassifyEnemyEncounterTier(static_cast<int>(g_Battle.encounter), enemy_type,
                                          g_Battle.boss_event_hook != nullptr);
}

static sc::EnemyEncounterTier ClassifyCombatantTier(int battler_index) noexcept
{
    if (battler_index < BATTLE_PARTY_CHARACTERS_COUNT || battler_index >= COMBATANT_COUNT)
    {
        return sc::EnemyEncounterTier::Normal;
    }
    return ClassifyEnemyTierForSlot(battler_index - BATTLE_PARTY_CHARACTERS_COUNT);
}

static bool IsValidCombatant(int slot)
{
    return slot >= 0 && slot < COMBATANT_COUNT;
}

static const Stats* BattlerStatsFor(int slot)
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

static sc::CombatantSnapshot SnapshotCombatant(int slot) noexcept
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

static int64_t FindPartyMaxHpByCharId(int character_id) noexcept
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

static sc::ScaleCurve ActiveScaleCurve() noexcept
{
    return static_cast<sc::ScaleCurve>(
        std::clamp<int32_t>(s_options.scaling_curve, 0, sc::kMaxScaleCurve));
}

static int32_t ExtraPlayerEdgePct() noexcept
{
    return s_options.rng_mode == kRngModeLucky ? kLuckyExtraEdgePct : 0;
}

static bool OverdriveScalingActive() noexcept
{
    return s_options.overdrive_scaling != 0U;
}

static int32_t ComebackBonusForSlot(int slot)
{
    if (!IsPartySlot(slot))
    {
        return 0;
    }
    return sc::EvalComebackBonusPct(g_Game.members[slot].chr.hp,
                                    g_Game.members[slot].chr.stats.max_hp, true, ActiveScaleCurve(),
                                    OverdriveScalingActive());
}

static int32_t EffectiveMagicScaling()
{
    return s_options.magic_int_scaling;
}

static int EnemyNativeLevelBaseline(int slot, int native_level)
{
    if (native_level <= 0 || slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return native_level;
    }
    const uint8_t enemy_type = g_BattleEnemyBattlers[slot].enemy_id.byte.type;
    switch (enemy_type)
    {
    case ENEMY_ID_DODAI_1:
    case ENEMY_ID_DODAI_2:
    case ENEMY_ID_BEYD:
    case ENEMY_ID_BEYD_ALT:
        return -1;
    case (static_cast<int>(ENEMY_ID_DRAK) & kEnemyTypeByteMask):
        return std::max<int>(native_level, kDrakNativeLevelFloor);
    default:
        return native_level;
    }
}

static int PartyAverageLevel()
{
    int count = g_Battle.party_count > 0 ? (int)g_Battle.party_count : (int)g_Game.party_size;
    int sum = 0;
    int i;
    if (count <= 0)
    {
        return 1;
    }
    count = std::min(count, BATTLE_PARTY_CHARACTERS_COUNT);
    for (i = 0; i < count; ++i)
    {
        const int level = (int)g_Game.members[i].chr.level;
        sum += level > 0 ? level : 1;
    }
    return sum / count > 0 ? sum / count : 1;
}

static void WriteEncounterSpawnChances(const std::array<uint8_t, ENCOUNTER_ENEMY_COUNT>& chances)
{
    for (size_t i = 0U; i < ENCOUNTER_ENEMY_COUNT; ++i)
    {
        s_EncounterSpawnChances[i] = chances[i];
    }
}

static void RestoreRetailEncounterSpawnChances()
{
    WriteEncounterSpawnChances(sc::kRetailEncounterSpawnChances);
}

static void ApplyEncounterSpawnScaling()
{
    WriteEncounterSpawnChances(sc::ComputeEncounterSpawnChances(
        s_options.monster_level_scaling, s_options.monster_level_offset,
        s_options.monster_level_target, PartyAverageLevel(), EffectiveWorldTier(),
        s_options.enemy_pack_scaling));
}

static constexpr int kSpawnHalfTileShift = 15;
static constexpr int kSpawnCoordShift = 16;
static constexpr int32_t kEnemyFormationBaseOffsetX = TO_COORD(5);
static constexpr uint8_t kScrollDirMask = 0x3U;
static constexpr uint8_t kLargePartyReach = 1U;
static constexpr uint8_t kLargeEnemyReachThreshold = 1U;
static constexpr uint8_t kLargeEnemyHeightThreshold = 44U;
static constexpr uint8_t kDefaultVisualHeightPx = 32U;
static constexpr uint8_t kPartyVisualHeightPx = 36U;
static constexpr int kMinVisualHeightPx = 24;
static constexpr int kMaxVisualHeightPx = 80;
static constexpr int kVisualBaseHalfWidthPx = 14;
static constexpr int kVisualHalfWidthPerReachPx = 10;
static constexpr int kVisualOverlapWidthPct = 85;
static constexpr int kVisualOverlapHeightPct = 38;
static constexpr int kVisualOverlapMinHeightPx = 16;
static constexpr int kVisualOverlapMaxHeightPx = 36;
static constexpr int64_t kIsoHalfTilePixels = 16;
static constexpr int64_t kSmallBreathingHalfTiles = 1;
static constexpr int64_t kLargeBreathingHalfTiles = 2;
static constexpr int32_t kOuterRingMinHalfTiles = 4;
static constexpr int32_t kOuterRingMaxHalfTiles = 5;
static constexpr int32_t kLargePackThreshold = 2;
static constexpr int kCompanionMinLevelBand = 6;
static constexpr size_t kMaxCandidateCount = 64U;
static constexpr size_t kMaxPlacementObstacles = ENCOUNTER_ENEMY_COUNT + BATTLE_ENEMY_SLOT_COUNT;
static constexpr int kByteMask = 0xFF;

static void RotateEncounterOffset(uint8_t scroll_dir, int32_t* x, int32_t* y) noexcept
{
    auto dir = static_cast<uint8_t>(scroll_dir & kScrollDirMask);
    while (dir != 0U)
    {
        const int32_t temp = *x;
        *x = *y;
        *y = -temp;
        dir = static_cast<uint8_t>((dir + 1U) & kScrollDirMask);
    }
}

static bool IsLargeEnemyVisual(uint8_t reach, uint8_t height) noexcept
{
    return reach >= kLargeEnemyReachThreshold || height >= kLargeEnemyHeightThreshold;
}

static int VisualHalfWidthPx(uint8_t reach) noexcept
{
    return kVisualBaseHalfWidthPx + (static_cast<int>(reach) * kVisualHalfWidthPerReachPx);
}

static int VisualHeightPx(uint8_t height) noexcept
{
    const int raw =
        height == 0U ? static_cast<int>(kDefaultVisualHeightPx) : static_cast<int>(height);
    return std::clamp(raw, kMinVisualHeightPx, kMaxVisualHeightPx);
}

static int64_t FootprintHalfExtent(uint8_t reach) noexcept
{
    const int64_t pad =
        reach >= kLargeEnemyReachThreshold ? kLargeBreathingHalfTiles : kSmallBreathingHalfTiles;
    return (static_cast<int64_t>(reach) + 1 + pad) << kSpawnHalfTileShift;
}

static bool FootprintsAreClear(int32_t ax, int32_t ay, uint8_t reach_a, int32_t bx, int32_t by,
                               uint8_t reach_b) noexcept
{
    const int64_t combined_limit = FootprintHalfExtent(reach_a) + FootprintHalfExtent(reach_b);
    const int64_t dx = static_cast<int64_t>(ax) - static_cast<int64_t>(bx);
    const int64_t dy = static_cast<int64_t>(ay) - static_cast<int64_t>(by);
    const int64_t abs_dx = dx < 0 ? -dx : dx;
    const int64_t abs_dy = dy < 0 ? -dy : dy;
    return abs_dx >= combined_limit || abs_dy >= combined_limit;
}

static bool VisualRectsClear(int64_t abs_sx_diff, int64_t abs_sy_diff, uint8_t reach_a,
                             uint8_t height_a, uint8_t reach_b, uint8_t height_b) noexcept
{
    const int64_t min_x =
        ((VisualHalfWidthPx(reach_a) + VisualHalfWidthPx(reach_b)) * kVisualOverlapWidthPct) /
        sc::kPercent;
    const int64_t raw_y =
        ((VisualHeightPx(height_a) + VisualHeightPx(height_b)) * kVisualOverlapHeightPct) /
        sc::kPercent;
    const int64_t min_y =
        std::clamp<int64_t>(raw_y, kVisualOverlapMinHeightPx, kVisualOverlapMaxHeightPx);
    return abs_sx_diff >= min_x || abs_sy_diff >= min_y;
}

static bool PairIsVisuallyClear(const ReinforcementPlacementInput& input, int32_t ax, int32_t ay,
                                uint8_t reach_a, uint8_t height_a, int32_t bx, int32_t by,
                                uint8_t reach_b, uint8_t height_b)
{
    if (input.callbacks.project_screen != nullptr)
    {
        int16_t sx_a = 0;
        int16_t sy_a = 0;
        int16_t sx_b = 0;
        int16_t sy_b = 0;
        if (input.callbacks.project_screen(input.callbacks.user, ax, ay, &sx_a, &sy_a) &&
            input.callbacks.project_screen(input.callbacks.user, bx, by, &sx_b, &sy_b))
        {
            const int64_t abs_sx =
                std::abs(static_cast<int64_t>(sx_a) - static_cast<int64_t>(sx_b));
            const int64_t abs_sy =
                std::abs(static_cast<int64_t>(sy_a) - static_cast<int64_t>(sy_b));
            return VisualRectsClear(abs_sx, abs_sy, reach_a, height_a, reach_b, height_b);
        }
    }
    int32_t dx = ax - bx;
    int32_t dy = ay - by;
    RotateEncounterOffset(input.scroll_dir, &dx, &dy);
    const int64_t iso_x = static_cast<int64_t>(dx) - static_cast<int64_t>(dy);
    const int64_t iso_y = (static_cast<int64_t>(dx) + static_cast<int64_t>(dy)) / 2;
    const int64_t iso_x_px = (std::abs(iso_x) * kIsoHalfTilePixels) >> kSpawnHalfTileShift;
    const int64_t iso_y_px = (std::abs(iso_y) * kIsoHalfTilePixels) >> kSpawnHalfTileShift;
    return VisualRectsClear(iso_x_px, iso_y_px, reach_a, height_a, reach_b, height_b);
}

static int16_t CoordTileInt(int32_t fixed) noexcept
{
    return static_cast<int16_t>(fixed >> kSpawnCoordShift);
}

static bool IsClearOfFootprintList(const ReinforcementPlacementInput& input,
                                   const ReinforcementFootprint* list, size_t count, int32_t cand_x,
                                   int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    for (size_t i = 0U; i < count; ++i)
    {
        const ReinforcementFootprint& item = list[i];
        if (!FootprintsAreClear(cand_x, cand_y, cand.reach, item.x, item.y, item.reach) ||
            !PairIsVisuallyClear(input, cand_x, cand_y, cand.reach, cand.height, item.x, item.y,
                                 item.reach, item.height))
        {
            return false;
        }
    }
    return true;
}

static bool IsClearOfPlaced(const ReinforcementPlacementInput& input,
                            const ReinforcementPlacementResult& placed, int32_t cand_x,
                            int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    for (int32_t i = 0; i < placed.placed_count; ++i)
    {
        const int32_t px = placed.positions[i].x;
        const int32_t py = placed.positions[i].y;
        if (!FootprintsAreClear(cand_x, cand_y, cand.reach, px, py, placed.reaches[i]) ||
            !PairIsVisuallyClear(input, cand_x, cand_y, cand.reach, cand.height, px, py,
                                 placed.reaches[i], placed.heights[i]))
        {
            return false;
        }
    }
    return true;
}

static bool IsReachableFromParty(const ReinforcementPlacementInput& input, int32_t cand_x,
                                 int32_t cand_y)
{
    if (input.callbacks.can_walk_between == nullptr || input.party_count == 0U)
    {
        return true;
    }
    const int16_t target_x = CoordTileInt(cand_x);
    const int16_t target_y = CoordTileInt(cand_y);
    for (size_t i = 0U; i < input.party_count; ++i)
    {
        const ReinforcementFootprint& member = input.party[i];
        if (input.callbacks.can_walk_between(input.callbacks.user, CoordTileInt(member.x),
                                             CoordTileInt(member.y), target_x, target_y))
        {
            return true;
        }
    }
    return false;
}

static bool CandidateFitsAt(const ReinforcementPlacementInput& input,
                            const ReinforcementPlacementResult& placed, int32_t cand_x,
                            int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    if (input.callbacks.check_reach != nullptr &&
        !input.callbacks.check_reach(input.callbacks.user, cand_x, cand_y, cand.reach))
    {
        return false;
    }
    if (!IsClearOfFootprintList(input, input.obstacles, input.obstacle_count, cand_x, cand_y,
                                cand) ||
        !IsClearOfPlaced(input, placed, cand_x, cand_y, cand) ||
        !IsClearOfFootprintList(input, input.party, input.party_count, cand_x, cand_y, cand))
    {
        return false;
    }
    if (!IsReachableFromParty(input, cand_x, cand_y))
    {
        return false;
    }
    return input.callbacks.is_footprint_on_screen == nullptr ||
           input.callbacks.is_footprint_on_screen(input.callbacks.user, cand_x, cand_y, cand.reach,
                                                  cand.height);
}

static bool TryCandidateStep(const ReinforcementPlacementInput& input,
                             const ReinforcementPlacementResult& placed, int32_t anchor_x,
                             int32_t anchor_y, int32_t step_x, int32_t step_y,
                             const ReinforcementEnemyCandidate& cand, ReinforcementOffset* out_pos)
{
    const int32_t cand_x = anchor_x + (step_x << kSpawnHalfTileShift);
    const int32_t cand_y = anchor_y + (step_y << kSpawnHalfTileShift);
    if (!CandidateFitsAt(input, placed, cand_x, cand_y, cand))
    {
        return false;
    }
    out_pos->x = cand_x;
    out_pos->y = cand_y;
    return true;
}

static bool TryHorizontalRingEdge(const ReinforcementPlacementInput& input,
                                  const ReinforcementPlacementResult& placed, int32_t anchor_x,
                                  int32_t anchor_y, int32_t min_dx, int32_t max_dx, int32_t step_y,
                                  const ReinforcementEnemyCandidate& cand,
                                  ReinforcementOffset* out_pos)
{
    const int32_t dir = min_dx <= max_dx ? 1 : -1;
    for (int32_t dx = min_dx; dir > 0 ? dx <= max_dx : dx >= max_dx; dx += dir)
    {
        if (TryCandidateStep(input, placed, anchor_x, anchor_y, dx, step_y, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryVerticalRingEdge(const ReinforcementPlacementInput& input,
                                const ReinforcementPlacementResult& placed, int32_t anchor_x,
                                int32_t anchor_y, int32_t step_x, int32_t min_dy, int32_t max_dy,
                                const ReinforcementEnemyCandidate& cand,
                                ReinforcementOffset* out_pos)
{
    const int32_t dir = min_dy <= max_dy ? 1 : -1;
    for (int32_t dy = min_dy; dir > 0 ? dy <= max_dy : dy >= max_dy; dy += dir)
    {
        if (TryCandidateStep(input, placed, anchor_x, anchor_y, step_x, dy, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryOuterRing(const ReinforcementPlacementInput& input,
                         const ReinforcementPlacementResult& placed, int32_t anchor_x,
                         int32_t anchor_y, int32_t ring, const ReinforcementEnemyCandidate& cand,
                         ReinforcementOffset* out_pos)
{
    return TryHorizontalRingEdge(input, placed, anchor_x, anchor_y, -ring, ring, -ring, cand,
                                 out_pos) ||
           TryVerticalRingEdge(input, placed, anchor_x, anchor_y, ring, -ring + 1, ring, cand,
                               out_pos) ||
           TryHorizontalRingEdge(input, placed, anchor_x, anchor_y, ring - 1, -ring, ring, cand,
                                 out_pos) ||
           TryVerticalRingEdge(input, placed, anchor_x, anchor_y, -ring, ring - 1, -ring + 1, cand,
                               out_pos);
}

static ReinforcementOffset ComputeFormationAnchor(const ReinforcementPlacementInput& input,
                                                  int32_t slot) noexcept
{
    int32_t offset_x = input.enemy_offsets[slot].x + kEnemyFormationBaseOffsetX;
    int32_t offset_y = input.enemy_offsets[slot].y;
    RotateEncounterOffset(input.scroll_dir, &offset_x, &offset_y);
    return {input.origin_x + offset_x, input.origin_y + offset_y};
}

static bool TrySpiralAtAnchor(const ReinforcementPlacementInput& input,
                              const ReinforcementPlacementResult& placed,
                              const ReinforcementOffset& anchor,
                              const ReinforcementEnemyCandidate& cand, ReinforcementOffset* out_pos)
{
    for (size_t i = 0U; i < input.spawn_offset_count; ++i)
    {
        if (TryCandidateStep(input, placed, anchor.x, anchor.y, input.spawn_offsets[i].x,
                             input.spawn_offsets[i].y, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryPlaceCandidateInFormation(const ReinforcementPlacementInput& input,
                                         const ReinforcementPlacementResult& placed,
                                         int32_t base_slot, int32_t formation_total,
                                         int32_t assigned_slot,
                                         const ReinforcementEnemyCandidate& cand,
                                         ReinforcementOffset* out_pos)
{
    const ReinforcementOffset assigned = ComputeFormationAnchor(input, assigned_slot);
    if (TrySpiralAtAnchor(input, placed, assigned, cand, out_pos))
    {
        return true;
    }
    const int32_t row_end = base_slot + formation_total;
    for (int32_t alt = base_slot; alt < row_end; ++alt)
    {
        if (alt == assigned_slot || alt < 0 ||
            std::cmp_greater_equal(alt, input.enemy_offset_count))
        {
            continue;
        }
        if (TrySpiralAtAnchor(input, placed, ComputeFormationAnchor(input, alt), cand, out_pos))
        {
            return true;
        }
    }
    for (int32_t ring = kOuterRingMinHalfTiles; ring <= kOuterRingMaxHalfTiles; ++ring)
    {
        if (TryOuterRing(input, placed, assigned.x, assigned.y, ring, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool IsStrictlySmallerCandidate(const ReinforcementEnemyCandidate& cand,
                                       const ReinforcementEnemyCandidate& tmpl) noexcept
{
    return cand.reach < tmpl.reach || (cand.reach == tmpl.reach && cand.height < tmpl.height);
}

static size_t CountPlacedLarge(const ReinforcementPlacementResult& placed) noexcept
{
    size_t count = 0U;
    for (int32_t i = 0; i < placed.placed_count; ++i)
    {
        if (IsLargeEnemyVisual(placed.reaches[i], placed.heights[i]))
        {
            ++count;
        }
    }
    return count;
}

static bool CandidateMatchesTemplate(const ReinforcementEnemyCandidate& cand,
                                     const ReinforcementEnemyCandidate& tmpl) noexcept
{
    return cand.enemy_type == tmpl.enemy_type && cand.reach == tmpl.reach &&
           cand.height == tmpl.height;
}

static bool CandidatePriorityLess(const ReinforcementEnemyCandidate& a,
                                  const ReinforcementEnemyCandidate& b,
                                  const ReinforcementEnemyCandidate& tmpl,
                                  bool prefer_smaller) noexcept
{
    const bool a_prio =
        prefer_smaller ? IsStrictlySmallerCandidate(a, tmpl) : CandidateMatchesTemplate(a, tmpl);
    const bool b_prio =
        prefer_smaller ? IsStrictlySmallerCandidate(b, tmpl) : CandidateMatchesTemplate(b, tmpl);
    if (a_prio != b_prio)
    {
        return a_prio;
    }
    if (a.reach != b.reach)
    {
        return a.reach < b.reach;
    }
    if (a.height != b.height)
    {
        return a.height < b.height;
    }
    return (a.enemy_type != tmpl.enemy_type) && (b.enemy_type == tmpl.enemy_type);
}

static size_t
BuildSlotCandidateOrder(const ReinforcementPlacementInput& input,
                        const ReinforcementPlacementResult& placed,
                        std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out) noexcept
{
    if (input.candidates == nullptr || input.candidate_count == 0U)
    {
        out[0] = {0U, input.spawn_reach, input.spawn_height};
        return 1U;
    }
    const size_t total = std::min(input.candidate_count, out.size());
    for (size_t i = 0U; i < total; ++i)
    {
        out[i] = input.candidates[i];
    }
    const ReinforcementEnemyCandidate tmpl = out[0];
    const size_t large_total =
        static_cast<size_t>(input.large_existing_count) + CountPlacedLarge(placed);
    const bool prefer_smaller =
        IsLargeEnemyVisual(tmpl.reach, tmpl.height) && large_total >= kLargePackThreshold;
    std::stable_sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(total),
                     [prefer_smaller, &tmpl](const ReinforcementEnemyCandidate& a,
                                             const ReinforcementEnemyCandidate& b) noexcept
                     { return CandidatePriorityLess(a, b, tmpl, prefer_smaller); });
    return total;
}

ReinforcementPlacementResult
Rewards_PlanReinforcementSpawns(const ReinforcementPlacementInput* input)
{
    ReinforcementPlacementResult result{};
    if (input == nullptr || input->requested_count <= 0 || input->enemy_offsets == nullptr ||
        input->enemy_offset_count == 0U)
    {
        return result;
    }
    const int32_t existing =
        std::clamp<int32_t>(input->existing_enemy_count, 0, BATTLE_ENEMY_SLOT_COUNT);
    const int32_t to_place =
        std::min<int32_t>(input->requested_count, BATTLE_ENEMY_SLOT_COUNT - existing);
    if (to_place <= 0)
    {
        return result;
    }
    const int32_t formation_total =
        std::clamp<int32_t>(existing + to_place, 1, BATTLE_ENEMY_SLOT_COUNT);
    const int32_t base_slot = (formation_total * (formation_total - 1)) >> 1;
    std::array<ReinforcementEnemyCandidate, kMaxCandidateCount> ordered{};
    for (int32_t batch_idx = 0; batch_idx < to_place; ++batch_idx)
    {
        const int32_t slot = base_slot + existing + batch_idx;
        if (slot < 0 || std::cmp_greater_equal(slot, input->enemy_offset_count))
        {
            break;
        }
        const size_t cand_count = BuildSlotCandidateOrder(*input, result, ordered);
        for (size_t ci = 0U; ci < cand_count; ++ci)
        {
            ReinforcementOffset chosen{};
            if (TryPlaceCandidateInFormation(*input, result, base_slot, formation_total, slot,
                                             ordered[ci], &chosen))
            {
                const int32_t out_idx = result.placed_count;
                result.positions[out_idx] = chosen;
                result.enemy_types[out_idx] = ordered[ci].enemy_type;
                result.reaches[out_idx] = ordered[ci].reach;
                result.heights[out_idx] = ordered[ci].height;
                ++result.placed_count;
                break;
            }
        }
    }
    return result;
}

static bool RetailCheckReach(void* /*user*/, int32_t x, int32_t y, uint8_t reach)
{
    return (Area_CheckReach(x, y, static_cast<s32>(reach)) & kByteMask) != 0;
}

static bool RetailCanWalkBetween(void* /*user*/, int16_t from_x, int16_t from_y, int16_t to_x,
                                 int16_t to_y)
{
    return (Area_CanWalkBetween(from_x, from_y, to_x, to_y) & kByteMask) != 0;
}

static bool RetailIsFootprintOnScreen(void* /*user*/, int32_t x, int32_t y, uint8_t reach,
                                      uint8_t height)
{
    return Area_IsFootprintOnScreen(x, y, static_cast<s32>(reach), static_cast<s32>(height));
}

static bool RetailProjectScreen(void* /*user*/, int32_t x, int32_t y, int16_t* out_sx,
                                int16_t* out_sy)
{
    if (out_sx == nullptr || out_sy == nullptr)
    {
        return false;
    }
    const s32 view_height = static_cast<s32>(Area_HeightSample(x, y)) << kSpawnCoordShift;
    std::array<u16, 2> projected{};
    Area_ProjectPosition(projected.data(), x, y, view_height);
    *out_sx = static_cast<int16_t>(projected[0]);
    *out_sy = static_cast<int16_t>(projected[1]);
    return true;
}

static int CountInitialEncounterEnemies() noexcept
{
    int count = 0;
    for (const EncounterEnemy& entry : g_EncounterEnemies)
    {
        if (entry.active != 0U)
        {
            ++count;
        }
    }
    return count;
}

static void AppendObstacleFootprint(int32_t x, int32_t y, uint8_t reach, uint8_t height,
                                    std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                                    size_t& count, uint8_t& large) noexcept
{
    if (count >= out.size())
    {
        return;
    }
    out[count++] = {x, y, reach, height};
    if (IsLargeEnemyVisual(reach, height))
    {
        ++large;
    }
}

static void
CollectEncounterEnemyObstacles(const Enemy* enemy_records,
                               std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                               size_t& count, uint8_t& large) noexcept
{
    for (const EncounterEnemy& entry : g_EncounterEnemies)
    {
        if (entry.active != 0U && entry.id != GAME_NONE)
        {
            AppendObstacleFootprint(entry.pos.x, entry.pos.y, enemy_records[entry.id].reach,
                                    enemy_records[entry.id].height, out, count, large);
        }
    }
}

static void
CollectBattleBattlerObstacles(int slot, const Enemy* enemy_records,
                              std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                              size_t& count, uint8_t& large) noexcept
{
    for (int i = 0; i < BATTLE_ENEMY_SLOT_COUNT; ++i)
    {
        const EnemyBattler& battler = g_BattleEnemyBattlers[i];
        const bool initialized = (battler.header.flags & ACTOR_FLAG_IN_USE) != 0U || i == slot;
        if (initialized && battler.type != GAME_NONE)
        {
            AppendObstacleFootprint(battler.pos.x.fixed, battler.pos.y.fixed,
                                    enemy_records[battler.type].reach,
                                    enemy_records[battler.type].height, out, count, large);
        }
    }
}

static size_t
CollectPlacementObstacles(int slot, const Enemy* enemy_records,
                          std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                          uint8_t* out_large_count) noexcept
{
    size_t count = 0U;
    uint8_t large = 0U;
    CollectEncounterEnemyObstacles(enemy_records, out, count, large);
    CollectBattleBattlerObstacles(slot, enemy_records, out, count, large);
    if (out_large_count != nullptr)
    {
        *out_large_count = large;
    }
    return count;
}

static size_t
CollectPlacementParty(std::array<ReinforcementFootprint, AREA_FORMATION_PARTY_COUNT>& out) noexcept
{
    size_t count = 0U;
    const int raw_party_count =
        std::clamp<int>(g_Battle.party_count, 0, AREA_FORMATION_PARTY_COUNT);
    for (int i = 0; i < raw_party_count; ++i)
    {
        const uint8_t char_id = g_SaveData.party.order[PARTY_ORDER_BATTLE][i];
        const uint8_t reach =
            (char_id == CHAR_ID_GARR || char_id == CHAR_ID_PECO) ? kLargePartyReach : 0U;
        out[count++] = {g_AreaEncounterPlacement.party[i].x.fixed,
                        g_AreaEncounterPlacement.party[i].y.fixed, reach, kPartyVisualHeightPx};
    }
    return count;
}

static void CopyEncounterPlacementOffsets(
    std::array<ReinforcementOffset, ENCOUNTER_ENEMY_OFFSET_COUNT>& enemy_offsets,
    std::array<ReinforcementStep, ENTITY_SPAWN_SEARCH_COUNT>& spawn_offsets) noexcept
{
    for (size_t i = 0U; i < enemy_offsets.size(); ++i)
    {
        enemy_offsets[i] = {s_EncounterEnemyOffsets[i].x, s_EncounterEnemyOffsets[i].y};
    }
    const Step2* const raw_spawn_offsets = s_EncounterSpawnOffsets;
    for (size_t i = 0U; i < spawn_offsets.size(); ++i)
    {
        spawn_offsets[i] = {raw_spawn_offsets[i].x, raw_spawn_offsets[i].y};
    }
}

static bool
CandidateListContains(const std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& list,
                      size_t count, uint16_t enemy_type) noexcept
{
    for (size_t k = 0U; k < count; ++k)
    {
        if (list[k].enemy_type == enemy_type)
        {
            return true;
        }
    }
    return false;
}

static void TryAppendAreaCandidate(uint8_t eid, uint16_t tmpl_type, int tmpl_lvl, int max_lvl_diff,
                                   const Enemy* enemy_records,
                                   std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out,
                                   size_t& count) noexcept
{
    if (eid == GAME_NONE || eid == tmpl_type || count >= out.size() ||
        CandidateListContains(out, count, eid))
    {
        return;
    }
    const Enemy& rec = enemy_records[eid];
    if (rec.hp <= 0 || rec.level <= 0)
    {
        return;
    }
    const bool is_normal =
        sc::ClassifyEnemyEncounterTier(static_cast<int>(g_Battle.encounter), rec.enemy_id.byte.type,
                                       false) == sc::EnemyEncounterTier::Normal;
    const bool level_ok = std::abs(static_cast<int>(rec.level) - tmpl_lvl) <= max_lvl_diff;
    if (is_normal && level_ok)
    {
        out[count++] = {eid, rec.reach, rec.height};
    }
}

static size_t
CollectAreaCandidates(uint16_t tmpl_type, const Enemy* enemy_records,
                      std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out) noexcept
{
    const Enemy& tmpl_rec = enemy_records[tmpl_type];
    out[0] = {tmpl_type, tmpl_rec.reach, tmpl_rec.height};
    size_t count = 1U;
    const int tmpl_lvl = static_cast<int>(tmpl_rec.level);
    const int max_lvl_diff = std::max(kCompanionMinLevelBand, tmpl_lvl / 2);
    const EncounterFormation* const formations = ENCOUNTER_FORMATIONS;
    // NOLINTNEXTLINE(misc-include-cleaner)
    const uint32_t formation_count = HOOK_TABLE_COUNT(formations, 8U);
    for (uint32_t fi = 0U; fi < formation_count; ++fi)
    {
        if (formations[fi].weight == 0U)
        {
            continue;
        }
        for (const uint8_t eid : formations[fi].enemies)
        {
            TryAppendAreaCandidate(eid, tmpl_type, tmpl_lvl, max_lvl_diff, enemy_records, out,
                                   count);
        }
    }
    return count;
}

static void QueueReinforcementSpawnsForSlot(int slot, int occupied, int to_queue)
{
    const EnemyBattler& tmpl = g_BattleEnemyBattlers[slot];
    if (tmpl.type == GAME_NONE)
    {
        return;
    }
    const Enemy* const enemy_records = ENCOUNTER_ENEMIES;
    std::array<ReinforcementFootprint, kMaxPlacementObstacles> obstacles{};
    uint8_t large_existing = 0U;
    const size_t obstacle_count =
        CollectPlacementObstacles(slot, enemy_records, obstacles, &large_existing);
    std::array<ReinforcementFootprint, AREA_FORMATION_PARTY_COUNT> party{};
    const size_t party_count = CollectPlacementParty(party);
    std::array<ReinforcementOffset, ENCOUNTER_ENEMY_OFFSET_COUNT> enemy_offsets{};
    std::array<ReinforcementStep, ENTITY_SPAWN_SEARCH_COUNT> spawn_offsets{};
    CopyEncounterPlacementOffsets(enemy_offsets, spawn_offsets);
    std::array<ReinforcementEnemyCandidate, kMaxCandidateCount> candidates{};
    const size_t candidate_count = CollectAreaCandidates(tmpl.type, enemy_records, candidates);
    const ReinforcementPlacementInput input = {
        .origin_x = g_AreaEncounterPlacement.origin.x.fixed,
        .origin_y = g_AreaEncounterPlacement.origin.y.fixed,
        .scroll_dir = g_Battle.scroll_dir,
        .existing_enemy_count = occupied,
        .requested_count = to_queue,
        .spawn_reach = enemy_records[tmpl.type].reach,
        .spawn_height = enemy_records[tmpl.type].height,
        .obstacles = obstacles.data(),
        .obstacle_count = obstacle_count,
        .party = party.data(),
        .party_count = party_count,
        .enemy_offsets = enemy_offsets.data(),
        .enemy_offset_count = enemy_offsets.size(),
        .spawn_offsets = spawn_offsets.data(),
        .spawn_offset_count = spawn_offsets.size(),
        .callbacks =
            {
                .user = nullptr,
                .check_reach = &RetailCheckReach,
                .can_walk_between = &RetailCanWalkBetween,
                .is_footprint_on_screen = &RetailIsFootprintOnScreen,
                .project_screen = &RetailProjectScreen,
            },
        .candidates = candidates.data(),
        .candidate_count = candidate_count,
        .large_existing_count = large_existing,
    };
    const ReinforcementPlacementResult placed = Rewards_PlanReinforcementSpawns(&input);
    s_queued_reinforcements_count = placed.placed_count;
    for (int32_t i = 0; i < placed.placed_count; ++i)
    {
        s_queue_enemy_spawn_fn(placed.enemy_types[i], placed.positions[i].x, placed.positions[i].y);
    }
}

static void MaybeQueueScalingReinforcements(int slot)
{
    if (s_reinforcements_queued_for_battle || s_queue_enemy_spawn_fn == nullptr ||
        s_options.enemy_pack_scaling <= sc::kEnemyPackOff)
    {
        return;
    }
    if (g_Battle.encounter != BATTLE_ENC_RANDOM ||
        ClassifyEnemyTierForSlot(slot) != sc::EnemyEncounterTier::Normal)
    {
        s_reinforcements_queued_for_battle = true;
        return;
    }
    if (slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT || EnemyNativeLevelBaseline(slot, 1) <= 0)
    {
        return;
    }
    s_reinforcements_queued_for_battle = true;
    const int extra = sc::ComputeScalingReinforcementCount(
        s_options.monster_level_scaling, s_options.monster_level_offset,
        s_options.monster_level_target, PartyAverageLevel(), EffectiveWorldTier(),
        s_options.enemy_pack_scaling);
    if (extra <= 0)
    {
        return;
    }
    const int occupied =
        std::max({CountInitialEncounterEnemies(), static_cast<int>(g_Battle.enemy_count), 1});
    const int to_queue = std::min(extra, BATTLE_ENEMY_SLOT_COUNT - occupied);
    if (to_queue > 0)
    {
        QueueReinforcementSpawnsForSlot(slot, occupied, to_queue);
    }
}

static void RefreshBattleDifficultyPct(int level_delta) noexcept
{
    const int next_pct = static_cast<int>(
        sc::EvalEncounterDifficultyPct(level_delta, s_queued_reinforcements_count));
    s_battle_difficulty_pct = std::max(s_battle_difficulty_pct, next_pct);
}

static int EffectiveEnemyLevel(int base_level)
{
    if (base_level <= 0 || s_options.monster_level_scaling <= sc::kAreaScalingOff)
    {
        return base_level;
    }
    int target;
    if (s_options.monster_level_scaling == sc::kAreaScalingCustom)
    {
        target = s_options.monster_level_target > 0
                     ? s_options.monster_level_target
                     : PartyAverageLevel() + s_options.monster_level_offset;
    }
    else
    {
        target = PartyAverageLevel() + sc::AreaPresetOffset(s_options.monster_level_scaling);
    }
    return std::clamp<int>(target, 1, sc::kEnemyLevelCap);
}

static int64_t HandleEnemyLevelHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0)
    {
        return value;
    }
    const int native_level = (int)value;
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    if (base_level < 0)
    {
        if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
        }
        return value;
    }
    const sc::EnemyEncounterTier level_tier = ClassifyEnemyTierForSlot(slot);
    if (level_tier == sc::EnemyEncounterTier::ScriptedEvent ||
        (sc::IsBossEncounterTier(level_tier) &&
         s_options.boss_scaling_mode == sc::kBossScalingNative))
    {
        if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
        }
        return value;
    }
    const int effective = EffectiveEnemyLevel(base_level);
    const bool changed = effective != base_level;
    const int out_level = changed ? effective : native_level;
    if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
    {
        if (changed)
        {
            s_enemy_native_level[slot] = base_level;
            s_enemy_effective_level[slot] = effective;
        }
        else
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
        }
    }
    return out_level;
}

static bool IsEnemyStatAtSentinel(int stat, int64_t value) noexcept
{
    return (stat == STAT_HP && value >= sc::kEnemyHpSentinel) ||
           (stat == STAT_AP && value >= sc::kEnemyApSentinel);
}

static std::optional<sc::EnemyStatKind> ToEnemyStatKind(int stat) noexcept
{
    switch (stat)
    {
    case STAT_HP:
        return sc::EnemyStatKind::Hp;
    case STAT_AP:
        return sc::EnemyStatKind::Ap;
    case STAT_POWER:
        return sc::EnemyStatKind::Power;
    case STAT_DEFENSE:
        return sc::EnemyStatKind::Defense;
    case STAT_AGILITY:
        return sc::EnemyStatKind::Agility;
    case STAT_INTELLIGENCE:
        return sc::EnemyStatKind::Intelligence;
    default:
        return std::nullopt;
    }
}

static int64_t HandleEnemyStatHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    const int stat = va_arg(context, int);
    const int level = va_arg(context, int);
    const int native_level = va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0 || native_level <= 0)
    {
        return value;
    }
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    const std::optional<sc::EnemyStatKind> kind = ToEnemyStatKind(stat);
    if (base_level <= 0 || !kind.has_value())
    {
        return value;
    }
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    if (tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        return value;
    }
    return sc::ScaleEnemyStat({
        .value = value,
        .kind = *kind,
        .base_level = base_level,
        .effective_level = level,
        .world_tier = EffectiveWorldTier(),
        .curve = ActiveScaleCurve(),
        .at_sentinel = IsEnemyStatAtSentinel(stat, value),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    });
}

static int64_t HandleEnemyExpHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    const int native_level = va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0 || native_level <= 0 ||
        (s_options.monster_level_scaling <= sc::kAreaScalingOff &&
         EffectiveWorldTier() == sc::kWorldTierNeutral))
    {
        return value;
    }
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    if (base_level <= 0)
    {
        return value;
    }
    const sc::EnemyEncounterTier level_tier = ClassifyEnemyTierForSlot(slot);
    if (level_tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
        }
        return value;
    }
    const int effective = EffectiveEnemyLevel(base_level);
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    return sc::ScaleReward({
        .kind = sc::RewardKind::EnemyExp,
        .value = value,
        .factor = sc::kPercent,
        .base_level = base_level,
        .effective_level = effective,
        .world_tier = EffectiveWorldTier(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    });
}

static int64_t FilterExp(int64_t share, int source)
{
    if (source == SOURCE_BATTLE)
    {
        if (s_options.shared_training && std::cmp_greater(g_Battle.outcome.reward_exp, share))
        {
            share = g_Battle.outcome.reward_exp;
        }
        int64_t final_share = sc::ScaleReward({
            .kind = sc::RewardKind::ExpShare,
            .value = share,
            .factor = s_options.leveling_speed,
        });
        if (s_battle_difficulty_pct > sc::kPercent && final_share > 0)
        {
            final_share =
                sc::ScalePercentRound(final_share, s_battle_difficulty_pct, sc::kSafeRewardCeiling);
        }
        s_last_battle_exp = final_share;
        return final_share;
    }
    return sc::ScaleReward({
        .kind = sc::RewardKind::ExpShare,
        .value = share,
        .factor = s_options.leveling_speed,
    });
}

static int64_t FilterZenny(int64_t zenny)
{
    return sc::ScaleReward({
        .kind = sc::RewardKind::ZennyPayout,
        .value = zenny,
        .factor = s_options.zenny_multiplier,
    });
}

static int64_t HeldItemCount(int category, int item_id)
{
    const u8 key = (u8)(item_id & 0xFF);
    const u8* keys;
    const u8* vals;
    unsigned i;
    if (key == 0 || category < ITEM_CATEGORY_ITEM || category >= ITEM_CATEGORY_VITAL)
    {
        return 0;
    }
    keys = g_SaveData.inventory_ids[category];
    vals = g_SaveData.inventory_counts[category];
    for (i = 0; i < INV_SLOTS_PER_CATEGORY; ++i)
    {
        if (keys[i] == key)
        {
            return vals[i];
        }
    }
    return 0;
}

static int64_t ClampScaledItemCount(int64_t count, int64_t scaled, int category, int item_id)
{
    const int64_t held = HeldItemCount(category, item_id);
    if (held < sc::kItemStackCeiling && held + scaled > sc::kItemStackCeiling)
    {
        const int64_t room = sc::kItemStackCeiling - held;
        return (room < count && held + count <= sc::kItemStackCeiling) ? count : room;
    }
    return scaled;
}

static int64_t FilterItemCount(int64_t count, int category, int item_id)
{
    if (count <= 0 || category < ITEM_CATEGORY_ITEM || category >= ITEM_CATEGORY_VITAL)
    {
        return count;
    }
    if (s_options.item_multiplier <= 0)
    {
        return 0;
    }
    if (s_options.item_multiplier == 1)
    {
        return count;
    }
    const int64_t scaled =
        sc::MultiplyCapped(count, s_options.item_multiplier, sc::kItemStackCeiling);
    return ClampScaledItemCount(count, scaled, category, item_id);
}

static int64_t FilterEncounter(int64_t threshold)
{
    if (s_options.no_random_encounters || s_options.encounter_rate_percent <= 0)
    {
        return kEncounterDisableThreshold;
    }
    if (s_options.encounter_rate_percent == sc::kPercent || threshold <= 0)
    {
        return threshold;
    }
    {
        const int64_t scaled = (threshold * sc::kPercent) / s_options.encounter_rate_percent;
        return scaled < 1 ? 1 : scaled;
    }
}

static int64_t EvalLearnModeDenom(int64_t denom, int attempts, bool& advance_attempts) noexcept
{
    advance_attempts = false;
    switch (s_options.learn_rate_mode)
    {
    case kLearnModePity:
        advance_attempts = true;
        return sc::EvalLearnDenomSmooth(denom, attempts);
    case kLearnModeDouble:
        return (denom + 1) / 2;
    case kLearnModeGuaranteed:
        return 1;
    case kLearnModeFast:
        advance_attempts = true;
        return sc::EvalLearnDenomFast(denom, attempts);
    default:
        break;
    }
    if (s_options.rng_mode == kRngModeModern)
    {
        advance_attempts = true;
        return sc::EvalLearnDenomFair(denom, attempts);
    }
    if (s_options.rng_mode == kRngModeLucky)
    {
        advance_attempts = true;
        return sc::EvalLearnDenomFast(denom, attempts);
    }
    return denom;
}

static int64_t ApplyMechanicsRateMult(int64_t value, int64_t ceiling) noexcept
{
    const double mult = sc::GetScaleCurveProfile(ActiveScaleCurve()).mechanics_rate_mult;
    if (value <= 0 || mult == 1.0)
    {
        return value;
    }
    return sc::EvalCurveFactor(value, mult, ceiling);
}

static int64_t EffectiveLootRateBonusPct() noexcept
{
    const int wt_rate_bonus = sc::EvalWorldTierProfile(EffectiveWorldTier()).rate_bonus_pct;
    const int64_t diff_bonus =
        s_battle_difficulty_pct > sc::kPercent ? ((s_battle_difficulty_pct - sc::kPercent) / 2) : 0;
    return std::max<int64_t>(diff_bonus, wt_rate_bonus);
}

static int64_t FilterLearnChance(int64_t denom, int ability)
{
    if (s_options.learn_rate_percent <= 0)
    {
        return 0;
    }
    int64_t result = denom;
    if (denom > 1)
    {
        const bool valid = ability >= 0 && ability < kLearnAbilitySlots;
        const int attempts = valid ? s_learn_attempts[ability] : 0;
        bool advance_attempts = false;
        result = EvalLearnModeDenom(denom, attempts, advance_attempts);
        if (advance_attempts && valid && s_learn_attempts[ability] < kLearnPityMaxShift)
        {
            s_learn_attempts[ability]++;
        }
    }
    int64_t filtered = sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::LearnChance,
        .value = result,
        .factor = s_options.learn_rate_percent,
    });
    const int64_t total_bonus = EffectiveLootRateBonusPct();
    if (total_bonus > 0 && filtered > 1)
    {
        filtered =
            sc::ApplyLearnRatePercent(filtered, static_cast<int32_t>(sc::kPercent + total_bonus));
    }
    const double mech_mult = sc::GetScaleCurveProfile(ActiveScaleCurve()).mechanics_rate_mult;
    if (filtered > 1 && mech_mult != 1.0)
    {
        filtered = sc::ApplyLearnRatePercent(
            filtered, static_cast<int32_t>(std::llround(mech_mult * sc::kPercent)));
    }
    return filtered;
}

static int IsStealSlotEmpty(int enemy_slot)
{
    return enemy_slot >= 0 && enemy_slot < kStealEnemySlots &&
           g_BattleEnemyBattlers[enemy_slot].drops[0].rate != 0 &&
           g_BattleEnemyBattlers[enemy_slot].drops[0].item == 0;
}

static int64_t ApplyStealPityMode(int64_t threshold, int enemy_slot)
{
    static constexpr int64_t kStealPityBonus[kStealPitySteps] = {0, 64, 144, 256};
    if (enemy_slot < 0 || enemy_slot >= kStealEnemySlots)
    {
        return std::min<int64_t>(threshold, sc::kStealCeiling);
    }
    const uint8_t misses = s_steal_misses[enemy_slot];
    const auto idx = std::min<unsigned>(misses, kStealPitySteps - 1);
    if (s_steal_misses[enemy_slot] < (uint8_t)(kStealPitySteps - 1))
    {
        s_steal_misses[enemy_slot]++;
    }
    s_last_steal_slot = enemy_slot;
    return std::min<int64_t>(threshold + kStealPityBonus[idx], sc::kStealCeiling);
}

static int64_t ApplyStealFairPity(int64_t threshold, int enemy_slot)
{
    const bool lucky = s_options.rng_mode == kRngModeLucky;
    const int64_t base = lucky ? (((threshold * 3) + 1) / 2) : threshold;
    if (enemy_slot < 0 || enemy_slot >= kStealEnemySlots)
    {
        return std::min<int64_t>(base, sc::kStealCeiling);
    }
    const int64_t step = lucky ? kStealLuckyStep : kStealModernStep;
    const int64_t bonus = static_cast<int64_t>(s_steal_misses[enemy_slot]) * step;
    if (s_steal_misses[enemy_slot] < (uint8_t)kStealFairMissCap)
    {
        s_steal_misses[enemy_slot]++;
    }
    s_last_steal_slot = enemy_slot;
    return std::min<int64_t>(base + bonus, sc::kStealCeiling);
}

static int64_t FilterStealChance(int64_t threshold, int enemy_slot)
{
    if (threshold <= 0 || IsStealSlotEmpty(enemy_slot) || s_options.steal_rate_percent <= 0)
    {
        return 0;
    }
    int64_t result = threshold;
    switch (s_options.steal_rate_mode)
    {
    case kStealModePity:
        result = ApplyStealPityMode(threshold, enemy_slot);
        break;
    case kStealModeDouble: /* 2x */
        result = sc::MultiplyCapped(threshold, 2, sc::kStealCeiling);
        break;
    case kStealModeTriple: /* 3x */
        result = sc::MultiplyCapped(threshold, kStealTripleMultiplier, sc::kStealCeiling);
        break;
    case kStealModeGuaranteed: /* guaranteed */
        result = sc::kStealCeiling;
        break;
    default:
        if (s_options.rng_mode == kRngModeModern || s_options.rng_mode == kRngModeLucky)
        {
            result = ApplyStealFairPity(threshold, enemy_slot);
        }
        break;
    }
    int64_t out = sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::StealChance,
        .value = result,
        .factor = s_options.steal_rate_percent,
    });
    const int64_t total_bonus = EffectiveLootRateBonusPct();
    if (total_bonus > 0 && out > 0)
    {
        out = sc::ScalePercentRound(out, sc::kPercent + total_bonus, sc::kStealCeiling);
    }
    return ApplyMechanicsRateMult(out, sc::kStealCeiling);
}

static int64_t FilterEscapeChance(int64_t roll, int attempts)
{
    if (s_options.escape_rate_percent <= 0)
    {
        return -1;
    }
    const int64_t extra_attempts = std::max(0, attempts - 1);
    int64_t result = roll;
    switch (s_options.escape_rate_mode)
    {
    case kEscapeModeDouble: /* 2x */
        result = sc::MultiplyCapped(roll, 2, sc::kEscapeCeiling);
        break;
    case kEscapeModeGuaranteed: /* guaranteed (non-boss) */
        result = sc::kEscapeCeiling;
        break;
    case kEscapeModePity: /* smart pity */
        if (attempts <= 1)
        {
            result = std::max<int64_t>(roll + kEscapePityBonus1, kEscapePityFloor1);
        }
        else if (attempts == 2)
        {
            result = std::max<int64_t>(roll + kEscapePityBonus2, kEscapePityFloor2);
        }
        else
        {
            result = sc::kEscapeCeiling;
        }
        result = std::min<int64_t>(result, sc::kEscapeCeiling);
        break;
    default:
        if (s_options.rng_mode == kRngModeModern)
        {
            result = std::clamp<int64_t>(std::max<int64_t>(roll, kEscapeModernFloor) +
                                             (extra_attempts * kEscapeModernStep),
                                         0, sc::kEscapeCeiling);
        }
        else if (s_options.rng_mode == kRngModeLucky)
        {
            result =
                std::clamp<int64_t>(std::max<int64_t>(roll + kEscapeLuckyBonus, kEscapeLuckyFloor) +
                                        (extra_attempts * kEscapeLuckyStep),
                                    0, sc::kEscapeCeiling);
        }
        break;
    }
    return ApplyMechanicsRateMult(sc::ApplyEscapeRatePercent(result, s_options.escape_rate_percent),
                                  sc::kEscapeCeiling);
}

static int64_t ApplyDropFairPity(int64_t scaled, int enemy_type)
{
    const bool lucky = s_options.rng_mode == kRngModeLucky;
    const int64_t base = lucky ? (((scaled * 5) + 2) / 4) : scaled;
    if (enemy_type < 0 || enemy_type >= kDropEnemyTypes)
    {
        return std::min<int64_t>(base, sc::kChanceCeiling);
    }
    const int64_t step = lucky ? kDropLuckyStep : kDropModernStep;
    const auto miss_cap = static_cast<uint8_t>(lucky ? kDropLuckyMissCap : kDropModernMissCap);
    const int64_t bonus = static_cast<int64_t>(s_drop_misses[enemy_type]) * step;
    if (s_drop_misses[enemy_type] < miss_cap)
    {
        s_drop_misses[enemy_type]++;
    }
    s_last_drop_enemy_type = enemy_type;
    return std::min<int64_t>(base + bonus, sc::kChanceCeiling);
}

static int64_t FilterDropChance(int64_t value, int enemy_type)
{
    int64_t scaled = sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::DropChance,
        .value = value,
        .factor = s_options.drop_rate_multiplier,
    });
    if (scaled <= 0 || s_options.drop_rate_multiplier <= 0)
    {
        return scaled;
    }
    if (s_options.rng_mode == kRngModeModern || s_options.rng_mode == kRngModeLucky)
    {
        scaled = ApplyDropFairPity(scaled, enemy_type);
    }
    const int64_t total_bonus = EffectiveLootRateBonusPct();
    if (total_bonus > 0)
    {
        scaled = sc::ScalePercentRound(scaled, sc::kPercent + total_bonus, sc::kChanceCeiling);
    }
    return ApplyMechanicsRateMult(scaled, sc::kChanceCeiling);
}

static int64_t FilterLevelUp(int64_t gain, int char_id, int stat)
{
    int64_t adjusted = gain;
    if (s_options.master_penalty_mode > 0 && char_id >= 0 && char_id < CHAR_INDEX_COUNT &&
        stat >= 0 && stat < kCharacterStatCount)
    {
        const s8 mod = g_SaveData.characters[char_id].level_up_modifiers[stat];
        if (mod < 0)
        {
            constexpr int32_t kMasterPenaltyFloorMode = 3;
            if (s_options.master_penalty_mode == 1)
            {
                /* Half negative master penalties. */
                adjusted = gain + (((-mod) + 1) / 2);
            }
            else if (s_options.master_penalty_mode == kMasterPenaltyFloorMode)
            {
                /* Keep negative master modifiers, guaranteeing at least 1 growth. */
                adjusted = gain < 1 ? 1 : gain;
            }
            else
            {
                /* Remove negative master penalties while keeping positive bonuses. */
                adjusted = gain - mod;
            }
        }
    }
    const sc::ScaleCurve curve = ActiveScaleCurve();
    const bool overdrive = OverdriveScalingActive();
    if (curve != sc::ScaleCurve::Classic || overdrive ||
        EffectiveWorldTier() > sc::kWorldTierNeutral)
    {
        adjusted = sc::ScalePlayerLevelUpGain(adjusted, curve, overdrive, EffectiveWorldTier());
    }
    return adjusted;
}

int64_t Rewards_MasterLevels(int64_t required)
{
    constexpr int32_t kMasterLevelFasterMode = 3;
    if (required <= 1)
    {
        return required;
    }
    switch (s_options.master_level_mode)
    {
    case 1: /* half (ceil/2) */
        return (required + 1) / 2;
    case 2: /* 1 level */
        return 1;
    case kMasterLevelFasterMode: /* faster (-1) */
        return required - 1;
    default:
        return required;
    }
}

static int64_t FilterApCost(int64_t cost, int32_t percent)
{
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::ApCost,
        .value = cost,
        .percent = percent,
    });
}

static int64_t FilterShopPrice(int64_t price, int32_t percent)
{
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::ShopBuy,
        .value = price,
        .percent = percent,
    });
}

static int64_t FilterShopBuy(int64_t price)
{
    return FilterShopPrice(price, s_options.shop_buy_percent);
}

static int32_t EffectiveShopSellPercent()
{
    /* Live shop buy inputs are already discounted and sell inputs are the retail 50% base;
     * keeping sell <= buy guarantees no buy-low/sell-high loop. */
    return s_options.shop_sell_percent <= s_options.shop_buy_percent ? s_options.shop_sell_percent
                                                                     : s_options.shop_buy_percent;
}

static int64_t FilterShopSell(int64_t price)
{
    return FilterShopPrice(price, EffectiveShopSellPercent());
}

static int64_t FilterFishingTension(int64_t threshold)
{
    if (threshold <= 0)
    {
        return threshold;
    }
    switch (s_options.fishing_tension_mode)
    {
    case kFishingModeForgiving: /* forgiving (1.5x window) */
        return (threshold * kFishingWindowNumerator + 1) / kFishingWindowDenominator;
    case kFishingModeRelaxed: /* relaxed (2x window) */
        return threshold * 2;
    case kFishingModeNoSnap: /* no snap */
        return kFishingNoSnapThreshold;
    default:
        return threshold;
    }
}

static int64_t FilterDesertWater(int64_t drain)
{
    switch (s_options.desert_water_mode)
    {
    case 1: /* half drain, rounded by the step's saved clock parity (3 -> 1, 2; 1 -> 0, 1) */
        return (drain + (g_SaveData.desert.clock & 1)) / 2;
    case 2: /* no drain */
        return 0;
    default:
        return drain;
    }
}

static int64_t HandleExpHook(int64_t value, va_list context)
{
    return FilterExp(value, va_arg(context, int));
}

static int64_t HandleZennyHook(int64_t value, va_list context)
{
    const int source = va_arg(context, int);
    if (source == SOURCE_CASINO && s_casino_payout_scaled)
    {
        s_casino_payout_scaled = false;
        return value;
    }
    int64_t payout = FilterZenny(value);
    if (source == SOURCE_BATTLE && s_battle_difficulty_pct > sc::kPercent && payout > 0)
    {
        payout = sc::ScalePercentRound(payout, s_battle_difficulty_pct, sc::kSafeRewardCeiling);
    }
    return payout;
}

static int64_t HandleItemCountHook(int64_t value, va_list context)
{
    const int source = va_arg(context, int);
    const int category = va_arg(context, int);
    const int item_id = va_arg(context, int);
    if (source == SOURCE_STEAL && s_last_steal_slot >= 0 && s_last_steal_slot < kStealEnemySlots)
    {
        s_steal_misses[s_last_steal_slot] = 0;
    }
    if (source == SOURCE_BATTLE && s_last_drop_enemy_type >= 0 &&
        s_last_drop_enemy_type < kDropEnemyTypes)
    {
        s_drop_misses[s_last_drop_enemy_type] = 0;
    }
    if (source == SOURCE_FISHING)
    {
        if (s_options.fish_multiplier <= 0)
        {
            return 0;
        }
        if (s_options.fish_multiplier > 1)
        {
            const int64_t scaled =
                sc::MultiplyCapped(value, s_options.fish_multiplier, sc::kItemStackCeiling);
            return ClampScaledItemCount(value, scaled, category, item_id);
        }
    }
    return FilterItemCount(value, category, item_id);
}

static int64_t HandleDropChanceHook(int64_t value, va_list context)
{
    const int enemy_type = va_arg(context, int);
    return FilterDropChance(value, enemy_type);
}

static int64_t HandleEncounterHook(int64_t value, va_list context)
{
    (void)context;
    return FilterEncounter(value);
}

static int64_t HandleLearnChanceHook(int64_t value, va_list context)
{
    (void)va_arg(context, int);
    return FilterLearnChance(value, va_arg(context, int));
}

static int64_t HandleStealChanceHook(int64_t value, va_list context)
{
    return FilterStealChance(value, va_arg(context, int));
}

static int64_t HandleEscapeChanceHook(int64_t value, va_list context)
{
    const int attempts = va_arg(context, int);
    return FilterEscapeChance(value, attempts);
}

namespace
{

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
        .raw_evasion = value,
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
        return sc::EvalPhysicalHitChancePct({
            .raw_accuracy = value,
            .atk_agi = atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->agility) : 0,
            .def_agi = def_stats != nullptr ? static_cast<std::int64_t>(def_stats->agility) : 0,
            .def_evasion = def_stats != nullptr ? static_cast<std::int64_t>(def_stats->evasion) : 0,
            .atk_level = CombatantLevelFor(attacker),
            .def_level = CombatantLevelFor(defender),
            .is_party_attacker = IsPartySlot(attacker),
            .modern_rng = ctx.modern_rng,
            .lucky_rng = ctx.lucky_rng,
            .curve = ActiveScaleCurve(),
        });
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
    {
        const sc::EnemyEncounterTier target_tier = IsPartySlot(defender)
                                                       ? sc::EnemyEncounterTier::Normal
                                                       : ClassifyEnemyTierForSlot(defender);
        return sc::EvalStatChangeDelta({
            .delta = value,
            .atk_int =
                atk_stats != nullptr ? static_cast<std::int64_t>(atk_stats->intelligence) : 0,
            .def_int =
                def_stats != nullptr ? static_cast<std::int64_t>(def_stats->intelligence) : 0,
            .is_party_caster = IsPartySlot(attacker),
            .is_boss_target = sc::IsBossEncounterTier(target_tier),
            .overdrive_scaling = OverdriveScalingActive(),
            .scaling_active = ctx.scaling_active,
            .tier = target_tier,
            .curve = ActiveScaleCurve(),
            .world_tier = EffectiveWorldTier(),
        });
    }
    default:
        return value;
    }
}

} // namespace

static int64_t HandleLevelUpHook(int64_t value, va_list context)
{
    const int char_id = va_arg(context, int);
    (void)va_arg(context, int);
    const int stat = va_arg(context, int);
    if (s_level_up_note_fn != nullptr)
    {
        s_level_up_note_fn(char_id);
    }
    return FilterLevelUp(value, char_id, stat);
}

static int64_t HandleMasterLevelsHook(int64_t value, va_list context)
{
    (void)context;
    return Rewards_MasterLevels(value);
}

static int64_t HandleMasterTeachAgainHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.master_learn_all != 0U ? 1 : value;
}

static int64_t HandleSkillInkFreeHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.free_skill_notes != 0U ? 1 : value;
}

static int64_t HandleApCostHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::ApCost,
        .value = value,
        .percent = s_options.ap_cost_percent,
        .curve_mult = sc::GetScaleCurveProfile(ActiveScaleCurve()).ap_cost_mult,
    });
}

static int64_t HandleDragonApCostHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::DragonApCost,
        .value = value,
        .percent = s_options.dragon_ap_percent,
        .curve_mult = sc::GetScaleCurveProfile(ActiveScaleCurve()).dragon_ap_mult,
    });
}

static int64_t HandleShopBuyHook(int64_t value, va_list context)
{
    (void)context;
    return FilterShopBuy(value);
}

static int64_t HandleShopSellHook(int64_t value, va_list context)
{
    (void)context;
    return FilterShopSell(value);
}

static int64_t HandleEquipRegenHook(int64_t value, va_list context)
{
    const int character_id = va_arg(context, int);
    const int64_t max_hp = FindPartyMaxHpByCharId(character_id);
    const int32_t field_regen_pct = sc::EffectiveFieldRegenPercent(
        s_options.field_step_regen, s_options.field_step_regen_percent);
    return sc::ScaleRegenStep({
        .kind = sc::RegenKind::Equipment,
        .value = value,
        .max_pool = max_hp,
        .percent = field_regen_pct,
        .curve = ActiveScaleCurve(),
        .world_tier = EffectiveWorldTier(),
    });
}

static int64_t HandleFloorDamageHook(int64_t value, va_list context)
{
    const int character_id = va_arg(context, int);
    const int64_t max_hp = FindPartyMaxHpByCharId(character_id);
    const bool active = s_options.monster_level_scaling > sc::kAreaScalingOff ||
                        EffectiveWorldTier() != sc::kWorldTierNeutral;
    return sc::ScaleHazardDamage({
        .value = value,
        .max_hp = max_hp,
        .enemy_scaling_active = active,
        .is_party = true,
        .edge_setting_pct = active ? sc::kPercent : 0,
    });
}

static int64_t HandleInnCostHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::InnCost,
        .value = value,
        .percent = s_options.shop_buy_percent,
    });
}

static int64_t HandleCasinoPayoutHook(int64_t value, va_list context)
{
    (void)context;
    s_casino_payout_scaled = true;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::CasinoPayout,
        .value = value,
        .factor = s_options.zenny_multiplier,
    });
}

static int64_t HandleFairyBuildPowerHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::FairyBuildPower,
        .value = value,
        .factor = s_options.fairy_speed,
    });
}

static int64_t HandleFishingBiteChanceHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::FishingBiteChance,
        .value = value,
        .factor = s_options.fish_multiplier,
    });
}

static int64_t HandleFishingTensionHook(int64_t value, va_list context)
{
    (void)context;
    return FilterFishingTension(value);
}

static int64_t HandleDesertWaterHook(int64_t value, va_list context)
{
    (void)context;
    return FilterDesertWater(value);
}

static int64_t HandleSortOrderHook(int64_t value, va_list context)
{
    const int list = va_arg(context, int);
    EnsureSortOrdersInit();
    if (s_options.always_sort == 0U || list < 0 || list >= HOOK_SORT_LIST_COUNT)
    {
        return value;
    }
    return s_sort_orders[list] >= 0 ? (int64_t)s_sort_orders[list] : value;
}

static int BattleSlotCharacterIndex(int battler_index)
{
    int slot;
    if (battler_index < 0 || battler_index >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return -1;
    }
    slot = CharacterSlotFromID(g_Game.members[battler_index].chr.character_id);
    if (slot >= 0)
    {
        return slot;
    }
    if (g_Game.members[battler_index].character_index < CHAR_INDEX_COUNT)
    {
        return (int)g_Game.members[battler_index].character_index;
    }
    return -1;
}

static int64_t HandleExpRecipientHook(int64_t value, va_list context)
{
    const int battler_index = va_arg(context, int);
    const int char_index = BattleSlotCharacterIndex(battler_index);
    s_current_exp_slot = char_index;
    if (char_index >= 0 && Rewards_LevelLocked(char_index))
    {
        return 0;
    }
    return value;
}

static int64_t HandleLimitExpHook(int64_t value, va_list context)
{
    (void)context;
    if (s_current_exp_slot >= 0 && Rewards_LevelLocked(s_current_exp_slot))
    {
        const auto cap = (int64_t)Rewards_LevelLockExpCap(s_current_exp_slot);
        return cap < value ? cap : value;
    }
    return value;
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

static int64_t HandleElementResistanceHook(int64_t value, va_list context)
{
    const int battler = va_arg(context, int);
    const auto element_mask = static_cast<uint16_t>(va_arg(context, int));
    const bool is_party = IsPartySlot(battler);
    const bool is_boss = !is_party && sc::IsBossEncounterTier(ClassifyEnemyTierForSlot(battler));
    return sc::ScaleElementResistanceRate(value, element_mask, is_party, is_boss,
                                          ActiveScaleCurve());
}

static int64_t HandleDamageHook(int64_t value, va_list context)
{
    const int attacker = va_arg(context, int);
    const int defender = va_arg(context, int);
    (void)va_arg(context, int);
    if (s_active_action.kind != CombatActionKind::None)
    {
        return value;
    }
    if (value <= 0 || !IsValidCombatant(attacker))
    {
        return value;
    }
    int64_t out = value;
    if (s_options.skill_pwr_scaling != 0)
    {
        const sc::CombatantSnapshot atk = SnapshotCombatant(attacker);
        const sc::CombatantSnapshot def = (defender != attacker && IsValidCombatant(defender))
                                              ? SnapshotCombatant(defender)
                                              : sc::CombatantSnapshot{};
        out = sc::ScaleAbilityDamage({
            .value = value,
            .category = sc::AbilityScaleCategory::PhysicalAttack,
            .attacker = atk.ToStatBlock(),
            .defender = def.ToStatBlock(),
            .skill_pwr_scaling = s_options.skill_pwr_scaling,
            .is_party = atk.is_party,
            .overdrive_scaling = OverdriveScalingActive(),
            .curve = ActiveScaleCurve(),
            .extra_edge_pct = ExtraPlayerEdgePct(),
            .comeback_pct = ComebackBonusForSlot(attacker),
        });
    }
    out = ApplyFormationSynergy(out, attacker, defender, sc::FormationBonusKind::Offense);
    return ApplyFormationSynergy(out, attacker, defender, sc::FormationBonusKind::Defense);
}

struct ScaledEnemyLevel
{
    int slot;
    int base_level;
    int effective_level;
};

static std::optional<ScaledEnemyLevel> QueryScaledEnemy(int battler_index) noexcept
{
    if (s_options.monster_level_scaling <= sc::kAreaScalingOff ||
        battler_index < BATTLE_PARTY_CHARACTERS_COUNT || battler_index >= COMBATANT_COUNT)
    {
        return std::nullopt;
    }
    const int slot = battler_index - BATTLE_PARTY_CHARACTERS_COUNT;
    const int base_level = s_enemy_native_level[slot];
    const int effective_level = s_enemy_effective_level[slot];
    if (base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return std::nullopt;
    }
    return ScaledEnemyLevel{
        .slot = slot,
        .base_level = base_level,
        .effective_level = effective_level,
    };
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

static sc::HealScaleRequest MakeHealRequest(int64_t value, int caster, int target) noexcept
{
    const sc::CombatantSnapshot atk = SnapshotCombatant(caster);
    const sc::CombatantSnapshot def = SnapshotCombatant(target);
    const std::optional<ScaledEnemyLevel> enemy = QueryScaledEnemy(caster);
    const sc::EnemyEncounterTier tier = ClassifyCombatantTier(caster);
    return sc::HealScaleRequest{
        .value = value,
        .caster_int = atk.intelligence,
        .target_hp = def.hp,
        .target_max_hp = def.max_hp,
        .healing_int_scaling = s_options.healing_int_scaling,
        .enemy_base_level = enemy.has_value() ? enemy->base_level : 0,
        .enemy_effective_level = enemy.has_value() ? enemy->effective_level : 0,
        .world_tier = EffectiveWorldTier(),
        .is_party = atk.is_party,
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(caster),
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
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
    const std::optional<ScaledEnemyLevel> enemy = QueryScaledEnemy(actor);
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
        .enemy_base_level = enemy.has_value() ? enemy->base_level : 0,
        .enemy_effective_level = enemy.has_value() ? enemy->effective_level : 0,
        .world_tier = EffectiveWorldTier(),
        .is_party = atk.is_party,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
    };
}

static bool IsOffensiveItemAction() noexcept
{
    if (s_active_action.item_category != ITEM_CATEGORY_ITEM || s_active_action.id < 0 ||
        s_active_action.id >= ITEM_COUNT)
    {
        return false;
    }
    return (g_Items[s_active_action.id].flags & ITEM_TARGET_ENEMY_DEFAULT) != 0U;
}

static int64_t ApplyItemHitHpScaling(int64_t value, int actor, int target) noexcept
{
    if (value < 0)
    {
        const bool same_team = IsPartySlot(actor) == IsPartySlot(target);
        const bool absorbed = !same_team || IsOffensiveItemAction();
        if (s_active_action.heal_scaled_in_hook)
        {
            return value;
        }
        return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan(
            MakeItemRequest(value, sc::ItemEffectKind::HealHp, actor, target), absorbed));
    }
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildItemPlan(
        MakeItemRequest(value, sc::ItemEffectKind::Damage, actor, target)));
}

int Rewards_GetEffectiveWorldTier(void)
{
    return EffectiveWorldTier();
}

int Rewards_GetBaselineWorldTier(void)
{
    return s_director_state.baseline_tier;
}

int Rewards_GetDirectorPhase(void)
{
    return static_cast<int>(s_director_state.phase);
}

int Rewards_GetDirectorStompStreak(void)
{
    return s_director_state.stomp_streak;
}

int Rewards_GetDirectorStruggleStreak(void)
{
    return s_director_state.struggle_streak;
}

int Rewards_GetDirectorCooldown(void)
{
    return s_director_state.cooldown_battles;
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
        return sc::kSpellCritModernBonus;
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

static double EvalSpellCritMult(sc::AbilityScaleCategory category, sc::AbilityStatAxis primary_axis,
                                int actor, int target, const sc::CombatantSnapshot& atk,
                                const sc::CombatantSnapshot& def) noexcept
{
    if (s_options.spell_crit_percent <= 0 || !IsSpellCritEligible(category, primary_axis))
    {
        return 1.0;
    }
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
    if (chance >= sc::kPercent ||
        (chance > 0 && NextSpellCritRoll(actor, target) < static_cast<uint64_t>(chance)))
    {
        s_last_hit_spell_crit = true;
        if (!s_active_action.spell_crit_visual_triggered && s_spell_crit_visual_fn != nullptr)
        {
            s_active_action.spell_crit_visual_triggered = true;
            s_spell_crit_visual_fn(actor);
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
    if (s_active_action.heal_scaled_in_hook)
    {
        return value;
    }
    return sc::ScalingSystem::ResolveOnce(
        sc::ScalingSystem::BuildHealPlan(MakeHealRequest(value, actor, target)));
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
    const std::optional<ScaledEnemyLevel> enemy = QueryScaledEnemy(actor);
    const sc::EnemyEncounterTier tier = ClassifyCombatantTier(actor);
    const sc::ScalingPlan base = sc::ScalingSystem::BuildAbilityPlan({
        .value = value,
        .category = category,
        .attacker = atk.ToStatBlock(),
        .defender = def.ToStatBlock(),
        .primary_axis = primary_axis,
        .secondary_axis = ToAbilityStatAxis(info.secondary_stat),
        .magic_int_scaling = EffectiveMagicScaling(),
        .skill_pwr_scaling = s_options.skill_pwr_scaling,
        .enemy_base_level = enemy.has_value() ? enemy->base_level : 0,
        .enemy_effective_level = enemy.has_value() ? enemy->effective_level : 0,
        .world_tier = EffectiveWorldTier(),
        .is_party = atk.is_party,
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    });
    return sc::ScalingSystem::ResolveOnce(
        AttachAbilityModifiers(base, category, primary_axis, actor, target, atk, def));
}

static int64_t HandleHitHpHook(int64_t value, va_list context)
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

static int64_t HandleHitApHook(int64_t value, va_list context)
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
    const std::optional<ScaledEnemyLevel> enemy = QueryScaledEnemy(actor);
    const sc::EnemyEncounterTier tier = ClassifyCombatantTier(actor);
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildAbilityPlan({
        .value = value,
        .category = sc::AbilityScaleCategory::DrainAp,
        .attacker = atk.ToStatBlock(),
        .defender = def.ToStatBlock(),
        .magic_int_scaling = EffectiveMagicScaling(),
        .enemy_base_level = enemy.has_value() ? enemy->base_level : 0,
        .enemy_effective_level = enemy.has_value() ? enemy->effective_level : 0,
        .world_tier = EffectiveWorldTier(),
        .is_party = atk.is_party,
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .overdrive_scaling = OverdriveScalingActive(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .comeback_pct = ComebackBonusForSlot(actor),
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    }));
}

static int64_t HandleHealAmountHook(int64_t value, va_list context)
{
    const int battler_index = va_arg(context, int);
    (void)va_arg(context, int);
    const int caster = s_active_action.actor;
    if (value == 0 || !IsValidCombatant(battler_index) || !IsValidCombatant(caster))
    {
        return value;
    }
    s_active_action.heal_scaled_in_hook = true;
    sc::ScalingPlan plan =
        sc::ScalingSystem::BuildHealPlan(MakeHealRequest(value, caster, battler_index));
    const double form_mult =
        FormationSynergyMult(caster, battler_index, sc::FormationBonusKind::Heal);
    if (form_mult != 1.0)
    {
        plan = plan.WithFormation(form_mult);
    }
    return sc::ScalingSystem::ResolveOnce(plan);
}

static int64_t ScaleCritByAgility(int64_t value, int slot)
{
    // Never grant free crits to enemies/attacks with zero base crit chance.
    if (value <= 0)
    {
        return 0;
    }
    const Stats* stats = BattlerStatsFor(slot);
    if (stats == nullptr)
    {
        return value;
    }
    const double max_bonus_pct = sc::GetScaleCurveProfile(ActiveScaleCurve()).crit_cap_pct;
    const int64_t delta = sc::EvalBoundedStatBonusDelta(
        stats->agility, sc::kCritAgiSoftCap, max_bonus_pct, sc::kCritAgiHalfK,
        s_options.crit_agi_scaling, ActiveScaleCurve(), OverdriveScalingActive());
    const int64_t symmetric = s_options.crit_agi_scaling > 0 ? (value + delta) : (value - delta);
    if (symmetric <= 0)
    {
        return 0;
    }
    return std::min<int64_t>(sc::ApplyPlayerEdge(symmetric, IsPartySlot(slot),
                                                 s_options.crit_agi_scaling, ExtraPlayerEdgePct()),
                             sc::kPercent);
}

static int64_t ApplyOpposedCritAgility(int64_t value, int slot) noexcept
{
    const int defender = (s_active_action.actor == slot && IsValidCombatant(s_active_action.target))
                             ? s_active_action.target
                             : static_cast<int>(g_Battle.target);
    if (defender == slot || !IsValidCombatant(defender))
    {
        return value;
    }
    const Stats* atk_stats = BattlerStatsFor(slot);
    const Stats* def_stats = BattlerStatsFor(defender);
    if (atk_stats == nullptr || def_stats == nullptr)
    {
        return value;
    }
    return sc::ApplyOpposedModifier(value, atk_stats->agility, def_stats->agility,
                                    s_options.crit_agi_scaling, ActiveScaleCurve(), sc::kPercent);
}

static int64_t ApplyPartyCritRngBonus(int64_t result, int slot) noexcept
{
    if (!IsPartySlot(slot) || result <= 0)
    {
        return result;
    }
    int64_t bonus = 0;
    if (s_options.rng_mode == kRngModeLucky)
    {
        bonus = kCritLuckyBonus;
    }
    else if (s_options.rng_mode == kRngModeModern)
    {
        bonus = kCritModernBonus;
    }
    return std::min<int64_t>(result + bonus, sc::kPercent);
}

static int64_t HandleCritChanceHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    const int is_reprisal = va_arg(context, int);
    const bool scale = s_options.crit_agi_scaling != 0 && IsValidCombatant(slot);
    int64_t result = scale ? ScaleCritByAgility(value, slot) : value;
    if (scale && is_reprisal == 0)
    {
        result = ApplyOpposedCritAgility(result, slot);
    }
    if (is_reprisal != 0 && IsPartySlot(slot) && result > 0)
    {
        result = std::clamp<int64_t>(
            result + sc::GetScaleCurveProfile(ActiveScaleCurve()).reprisal_bias_pct, 0,
            sc::kPercent);
    }
    return ApplyPartyCritRngBonus(result, slot);
}

static int64_t HandleTurnSpeedHook(int64_t value, va_list context)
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
    return sc::ScalePercentRoundPositive(
        value,
        sc::EvalBoundedStatBonusPct(stats->agility, sc::kTurnSpeedAgiSoftCap, spd_cap,
                                    sc::kTurnSpeedHalfK, s_options.turn_speed_scaling,
                                    IsPartySlot(index), ActiveScaleCurve(), ExtraPlayerEdgePct(), 0,
                                    OverdriveScalingActive()),
        sc::kBattleStatCap);
}

static int64_t HandleFishingLureKeepHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.keep_fishing_lure != 0U ? 1 : value;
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
        const uint64_t room = pool.max_val - pool.current;
        const auto clamped = static_cast<int64_t>(std::min(amount, room));
        /* Negative turn hp_change/ap_change represents healing in Battle_ApplyTurnDamage. */
        return value - clamped;
    }
    const uint64_t max_drain_u = pool.current - pool.drain_floor;
    const auto clamped = static_cast<int64_t>(std::min(amount, max_drain_u));
    const auto max_drain = static_cast<int64_t>(max_drain_u);
    return std::min(value + clamped, max_drain);
}

static int64_t StepCombatPoolRegen(int slot, bool is_hp, int64_t value)
{
    if (s_options.battle_regen_percent == 0 || !IsValidCombatant(slot))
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
    const bool is_party = IsPartySlot(slot);
    constexpr int kDragonRevertMode = 6;
    constexpr int kDragonRevertStep = 4;
    if (!is_hp && is_party && g_Game.members[slot].header.mode == kDragonRevertMode &&
        g_Game.members[slot].header.step == kDragonRevertStep)
    {
        s_battle_ap_regen_acc[slot] = 0U;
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

static int64_t HandleTurnRegenHpHook(int64_t value, va_list context)
{
    return StepCombatPoolRegen(va_arg(context, int), true, value);
}

static int64_t HandleTurnRegenApHook(int64_t value, va_list context)
{
    return StepCombatPoolRegen(va_arg(context, int), false, value);
}

#ifdef HOOK_NO_CLIP
static int64_t HandleNoClipHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.debug_noclip != 0U ? 1 : value;
}
#endif

#ifdef HOOK_CAN_CHANGE_PARTY
static int64_t HandleCanChangePartyHook(int64_t value, va_list context)
{
    const int area_id = va_arg(context, int);
    return bof3::EvaluateCanChangePartyHook(s_options.party_change_anywhere, value, area_id);
}
#endif

#ifdef HOOK_PARTY_COMPOSE_ARCHIVE
static int64_t HandlePartyComposeArchiveHook(int64_t value, va_list context)
{
    const auto a = static_cast<std::uint8_t>(va_arg(context, int));
    const auto b = static_cast<std::uint8_t>(va_arg(context, int));
    const auto c = static_cast<std::uint8_t>(va_arg(context, int));
    const std::int64_t slot =
        bof3::EvaluatePartyComposeHook(s_options.party_change_anywhere, a, b, c);
    return slot >= 0 ? slot : value;
}
#endif

using HookValueHandler = int64_t (*)(int64_t value, va_list context);

struct HookValueDispatch
{
    int id;
    HookValueHandler handler;
};

static constexpr std::size_t kValueHandlerCount = 41U
#ifdef HOOK_NO_CLIP
                                                  + 1U
#endif
#ifdef HOOK_CAN_CHANGE_PARTY
                                                  + 1U
#endif
#ifdef HOOK_PARTY_COMPOSE_ARCHIVE
                                                  + 1U
#endif
    ;

static constexpr std::array<HookValueDispatch, kValueHandlerCount> kValueHandlers = {{
    {HOOK_ENEMY_LEVEL, HandleEnemyLevelHook},
    {HOOK_ELEMENT_RESISTANCE, HandleElementResistanceHook},
    {HOOK_ENEMY_STAT, HandleEnemyStatHook},
    {HOOK_ENEMY_EXP, HandleEnemyExpHook},
    {HOOK_REWARD_EXP, HandleExpHook},
    {HOOK_REWARD_ZENNY, HandleZennyHook},
    {HOOK_REWARD_ITEM_COUNT, HandleItemCountHook},
    {HOOK_LIMIT_EXP, HandleLimitExpHook},
    {HOOK_DAMAGE, HandleDamageHook},
    {HOOK_HIT_HP, HandleHitHpHook},
    {HOOK_HIT_AP, HandleHitApHook},
    {HOOK_DROP_CHANCE, HandleDropChanceHook},
    {HOOK_ENCOUNTER, HandleEncounterHook},
    {HOOK_LEARN_CHANCE, HandleLearnChanceHook},
    {HOOK_STEAL_CHANCE, HandleStealChanceHook},
    {HOOK_ESCAPE_CHANCE, HandleEscapeChanceHook},
    {HOOK_HIT_CHANCE, HandleHitChanceHook},
    {HOOK_LEVEL_UP, HandleLevelUpHook},
    {HOOK_MASTER_LEVELS, HandleMasterLevelsHook},
    {HOOK_MASTER_TEACH_AGAIN, HandleMasterTeachAgainHook},
    {HOOK_SKILL_INK_FREE, HandleSkillInkFreeHook},
    {HOOK_AP_COST, HandleApCostHook},
    {HOOK_DRAGON_AP_COST, HandleDragonApCostHook},
    {HOOK_PRICE_BUY, HandleShopBuyHook},
    {HOOK_PRICE_SELL, HandleShopSellHook},
    {HOOK_INN_COST, HandleInnCostHook},
    {HOOK_EQUIP_REGEN, HandleEquipRegenHook},
    {HOOK_FLOOR_DAMAGE, HandleFloorDamageHook},
    {HOOK_CASINO_PAYOUT, HandleCasinoPayoutHook},
    {HOOK_FAIRY_BUILD_POWER, HandleFairyBuildPowerHook},
    {HOOK_FISHING_BITE_CHANCE, HandleFishingBiteChanceHook},
    {HOOK_FISHING_TENSION, HandleFishingTensionHook},
    {HOOK_FISHING_LURE_KEEP, HandleFishingLureKeepHook},
    {HOOK_DESERT_WATER, HandleDesertWaterHook},
    {HOOK_EXP_RECIPIENT, HandleExpRecipientHook},
    {HOOK_SORT_ORDER, HandleSortOrderHook},
    {HOOK_TURN_REGEN_HP, HandleTurnRegenHpHook},
    {HOOK_TURN_REGEN_AP, HandleTurnRegenApHook},
    {HOOK_HEAL_AMOUNT, HandleHealAmountHook},
    {HOOK_CRIT_CHANCE, HandleCritChanceHook},
    {HOOK_TURN_SPEED, HandleTurnSpeedHook},
#ifdef HOOK_NO_CLIP
    {HOOK_NO_CLIP, HandleNoClipHook},
#endif
#ifdef HOOK_CAN_CHANGE_PARTY
    {HOOK_CAN_CHANGE_PARTY, HandleCanChangePartyHook},
#endif
#ifdef HOOK_PARTY_COMPOSE_ARCHIVE
    {HOOK_PARTY_COMPOSE_ARCHIVE, HandlePartyComposeArchiveHook},
#endif
}};

int64_t Rewards_FilterValue(int id, int64_t value, va_list context)
{
    for (const HookValueDispatch& entry : kValueHandlers)
    {
        if (entry.id == id)
        {
            return entry.handler(value, context);
        }
    }
    return value;
}

static Character* FindSavedCharacter(u8 character_id)
{
    unsigned i;
    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* saved = &g_SaveData.characters[i];
        if (saved->character_id == character_id && saved->stats.max_hp > 0)
        {
            return saved;
        }
    }
    return nullptr;
}

static void ApplyCleanseToCharacter(Character* target, bool rebuild)
{
    target->status &= static_cast<u16>(~static_cast<u16>(kAllNegativeStatusMask));
    target->fatigue = 0U;
    if ((target->status & STATUS_KO) == 0U)
    {
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
    }
    if (rebuild && s_rebuild_stats_fn != nullptr)
    {
        s_rebuild_stats_fn(target);
    }
    if (target->hp > target->stats.max_hp / kLowHpDivisor)
    {
        target->status &= static_cast<u16>(~STATUS_LOW_HP);
    }
}

static void ApplyRecoveryToCharacter(Character* target, int mode, bool rebuild = true)
{
    if (target == nullptr)
    {
        return;
    }
    if (mode == kRecoveryModeFull)
    {
        target->fatigue = 0U;
        if (rebuild && s_rebuild_stats_fn != nullptr)
        {
            s_rebuild_stats_fn(target);
        }
        target->status = 0U;
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
        target->willpower = target->stats.willpower;
        target->hp = target->stats.max_hp;
        target->ap = target->stats.max_ap;
        return;
    }
    ApplyCleanseToCharacter(target, rebuild);
    if (mode == kRecoveryModeRevive && (target->hp == 0U || (target->status & STATUS_KO) != 0U))
    {
        target->hp = 1U;
        target->status &= static_cast<u16>(~STATUS_KO);
        target->party_flags &= static_cast<u8>(~kPartyFlagKo);
        target->willpower = target->stats.willpower;
    }
}

struct RecoveredIdSet
{
    std::array<u8, CHAR_INDEX_COUNT> ids{};
    size_t count = 0U;

    bool MarkSeen(u8 char_id) noexcept
    {
        for (size_t k = 0U; k < count; ++k)
        {
            if (ids[k] == char_id)
            {
                return true;
            }
        }
        if (count < ids.size())
        {
            ids[count++] = char_id;
        }
        return false;
    }
};

static Character* ResolveSavedCharacterForSlot(unsigned slot, const Character& member) noexcept
{
    Character* by_id = FindSavedCharacter(member.character_id);
    if (slot < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        const u8 char_idx = g_Game.members[slot].character_index;
        if (char_idx < CHAR_INDEX_COUNT && g_SaveData.characters[char_idx].stats.max_hp > 0)
        {
            Character* by_idx = &g_SaveData.characters[char_idx];
            if (by_idx->character_id == member.character_id || member.character_id == CHAR_ID_WHELP)
            {
                return by_idx;
            }
            if (by_id != nullptr)
            {
                return by_id;
            }
            return by_idx;
        }
    }
    return by_id;
}

static void ClearFieldUnionStatusFlags() noexcept
{
    for (PartyMember& pm : g_Game.members)
    {
        pm.u.field.flags = 0U;
        pm.u.field.countdown = 0U;
    }
}

static void ClearBattlePartyStatusVisuals(unsigned slot) noexcept
{
    if (slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return;
    }
    PartyMember& pm = g_Game.members[slot];
    pm.status_counter = 0U;
    pm.palette_fade = 0U;
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        pm.u.field.flags = 0U;
        pm.u.field.countdown = 0U;
    }
}

static void RecoverActiveMember(unsigned slot, Character& member, int mode, RecoveredIdSet& seen)
{
    if (member.stats.max_hp == 0)
    {
        return;
    }
    (void)seen.MarkSeen(member.character_id);
    ApplyRecoveryToCharacter(&member, mode, true);
    ClearBattlePartyStatusVisuals(slot);
    if (Character* saved = ResolveSavedCharacterForSlot(slot, member); saved != nullptr)
    {
        (void)seen.MarkSeen(saved->character_id);
        ApplyRecoveryToCharacter(saved, mode, false);
        saved->stats = member.stats;
    }
}

static void ApplyPostBattleRecovery()
{
    const int mode = s_options.second_wind ? kRecoveryModeFull : s_options.post_battle_recovery;
    if (mode <= 0)
    {
        return;
    }
    RecoveredIdSet seen{};
    const unsigned count = g_Battle.party_count > 0 ? g_Battle.party_count : g_Game.party_size;
    for (unsigned i = 0; i < count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        RecoverActiveMember(i, g_Game.members[i].chr, mode, seen);
    }
    for (Character& saved : g_SaveData.characters)
    {
        if ((saved.party_flags & PARTY_FLAG_JOINED) != 0U && saved.stats.max_hp != 0 &&
            !seen.MarkSeen(saved.character_id))
        {
            ApplyRecoveryToCharacter(&saved, mode, true);
        }
    }
    s_pending_field_flag_clear = (g_GameMode == GAME_MODE_BATTLE);
}

static bool IsBattleDefeatOutcome() noexcept
{
    return s_battle_defeated || (g_Battle.outcome.result & BATTLE_RESULT_DEFEAT) != 0U;
}

static void MaybeFlushPendingPostBattleRecovery()
{
    if (g_GameMode != GAME_MODE_FIELD)
    {
        return;
    }
    if (s_post_battle_recovery_phase == PostBattleRecoveryPhase::PendingWriteBack)
    {
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Completed;
        }
        else
        {
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
        }
    }
    if (s_pending_field_flag_clear)
    {
        ClearFieldUnionStatusFlags();
        s_pending_field_flag_clear = false;
    }
}

static bool IsCharacterInBattle(u8 character_id)
{
    for (unsigned slot = 0; slot < g_Battle.party_count && slot < BATTLE_PARTY_CHARACTERS_COUNT;
         ++slot)
    {
        if (g_Game.members[slot].chr.character_id == character_id)
        {
            return true;
        }
    }
    return false;
}

static int64_t ComputeBenchExpGain(int64_t last_exp, int32_t bench_pct) noexcept
{
    if (bench_pct <= 0 || last_exp <= 0)
    {
        return 0;
    }
    if (last_exp > std::numeric_limits<int64_t>::max() / bench_pct)
    {
        return sc::kSafeRewardCeiling;
    }
    return (last_exp * bench_pct) / sc::kPercent;
}

static void ApplyBenchExpShare()
{
    const int64_t gain = ComputeBenchExpGain(s_last_battle_exp, s_options.bench_exp_percent);
    if (gain <= 0)
    {
        return;
    }
    for (unsigned i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* saved = &g_SaveData.characters[i];
        if (saved->level == 0 || saved->stats.max_hp == 0 || saved->name[0] == 0 ||
            Rewards_LevelLocked(static_cast<int>(i)) || IsCharacterInBattle(saved->character_id))
        {
            continue;
        }
        if (static_cast<int64_t>(saved->exp) + gain >= sc::kSafeRewardCeiling)
        {
            saved->exp = static_cast<u32>(sc::kSafeRewardCeiling);
        }
        else
        {
            saved->exp += static_cast<u32>(gain);
        }
        if (s_level_up_fn != nullptr)
        {
            s_level_up_fn(static_cast<int>(i));
        }
    }
}

static void StepFieldPool(u16& value, u16 max_val, uint64_t& acc, uint64_t base_rate,
                          uint64_t base_flat, uint64_t mag, bool healing, uint64_t drain_floor)
{
    const uint64_t base_fp = (static_cast<uint64_t>(max_val) * base_rate) + base_flat;
    const uint64_t step_fp = (mag > 0U && base_fp > std::numeric_limits<uint64_t>::max() / mag)
                                 ? (std::numeric_limits<uint64_t>::max() / sc::kPercent)
                                 : ((base_fp * mag) / sc::kPercent);
    const uint64_t delta = sc::StepFixedPointPool(acc, step_fp, sc::kFixedPointScale, value,
                                                  max_val, healing, drain_floor);
    if (delta > 0U)
    {
        value = static_cast<u16>(healing ? (value + delta) : (value - delta));
    }
}

static void StepFieldRegenMember(unsigned slot, uint64_t mag, bool healing)
{
    Character* member = &g_Game.members[slot].chr;
    if (member->hp == 0 || member->stats.max_hp == 0 || (member->status & STATUS_KO) != 0U)
    {
        s_hp_regen_acc[slot] = 0U;
        s_ap_regen_acc[slot] = 0U;
        return;
    }
    StepFieldPool(member->hp, member->stats.max_hp, s_hp_regen_acc[slot], kFieldRegenBaseHpRate,
                  kFieldRegenBaseHpFlat, mag, healing, 1U);
    StepFieldPool(member->ap, member->stats.max_ap, s_ap_regen_acc[slot], kFieldRegenBaseApRate,
                  kFieldRegenBaseApFlat, mag, healing, 0U);
    const bool clear_low_hp = member->hp > member->stats.max_hp / kLowHpDivisor;
    if (clear_low_hp)
    {
        member->status &= static_cast<u16>(~STATUS_LOW_HP);
    }
    if (Character* saved = ResolveSavedCharacterForSlot(slot, *member); saved != nullptr)
    {
        saved->hp = member->hp;
        saved->ap = member->ap;
        if (clear_low_hp)
        {
            saved->status &= static_cast<u16>(~STATUS_LOW_HP);
        }
    }
}

static void ApplyFieldStepRegen()
{
    SyncAlwaysRunLatch(s_options.always_run != 0U);
    const int32_t effective_pct = sc::EffectiveFieldRegenPercent(
        s_options.field_step_regen, s_options.field_step_regen_percent);
    if (effective_pct == 0)
    {
        return;
    }
    const bool healing = effective_pct > 0;
    const int sign = healing ? 1 : -1;
    if (sign != s_field_regen_sign)
    {
        memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
        memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
        s_field_regen_sign = sign;
    }
    const auto mag = static_cast<uint64_t>(std::abs(static_cast<int64_t>(effective_pct)));
    for (unsigned i = 0; i < g_Game.party_size && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        StepFieldRegenMember(i, mag, healing);
    }
}

static void CaptureBattleDirectorMeta() noexcept
{
    s_battle_turns = 0;
    s_battle_is_boss = false;
    s_battle_is_scripted = false;
    const bool has_boss_hook = g_Battle.boss_event_hook != nullptr;
    const int encounter = static_cast<int>(g_Battle.encounter);
    for (const auto& enemy : g_BattleEnemyBattlers)
    {
        if (enemy.type == GAME_NONE)
        {
            continue;
        }
        const auto tier =
            sc::ClassifyEnemyEncounterTier(encounter, enemy.enemy_id.byte.type, has_boss_hook);
        if (tier == sc::EnemyEncounterTier::ScriptedEvent)
        {
            s_battle_is_scripted = true;
        }
        else if (sc::IsBossEncounterTier(tier))
        {
            s_battle_is_boss = true;
        }
    }
}

static sc::DirectorBattleSample BuildDirectorSample(int result) noexcept
{
    constexpr int kBattleDefeat = 2;
    int alive_or_total = 0;
    int ko_count = 0;
    int hp_pct_sum = 0;
    for (unsigned i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        const auto& chr = g_Game.members[i].chr;
        if (chr.stats.max_hp <= 0)
        {
            continue;
        }
        ++alive_or_total;
        if (chr.hp <= 0 || (chr.status & STATUS_KO) != 0)
        {
            ++ko_count;
            continue;
        }
        hp_pct_sum += std::clamp(
            static_cast<int>((static_cast<int64_t>(chr.hp) * sc::kPercent) / chr.stats.max_hp), 0,
            sc::kPercent);
    }
    const int avg_hp_pct = alive_or_total > 0 ? (hp_pct_sum / alive_or_total) : sc::kPercent;
    return sc::DirectorBattleSample{
        .turns = std::max(s_battle_turns, 1),
        .avg_party_hp_pct = avg_hp_pct,
        .ko_count = ko_count,
        .party_wiped =
            result == kBattleDefeat || (alive_or_total > 0 && ko_count >= alive_or_total),
        .escaped_struggle = result == kBattleEndToArea,
        .is_boss = s_battle_is_boss,
        .is_scripted = s_battle_is_scripted,
    };
}

static void HandleBattleStartEvent(va_list context)
{
    (void)context;
    ResetStealState();
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    s_battle_regen_sign = 0;
    ResetEnemyLevelTracking();
    ApplyEncounterSpawnScaling();
    s_last_battle_exp = 0;
    s_queued_reinforcements_count = 0;
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    s_battle_defeated = false;
    s_pending_field_flag_clear = false;
    s_current_exp_slot = -1;
    CaptureBattleDirectorMeta();
    ClearActiveCombatAction();
}

static void HandleTurnBoundaryEvent(va_list context, bool is_turn_end)
{
    (void)context;
    if (is_turn_end)
    {
        ++s_battle_turns;
    }
    ClearActiveCombatAction();
}

static void HandleAbilityUseEvent(va_list context)
{
    const int attacker = va_arg(context, int);
    const int target = va_arg(context, int);
    const int ability_id = va_arg(context, int);
    if (IsValidCombatant(attacker) && ability_id > 0)
    {
        s_active_action = ActiveCombatAction{
            .kind = CombatActionKind::Ability,
            .actor = attacker,
            .target = target,
            .id = ability_id,
            .item_category = 0,
            .heal_scaled_in_hook = false,
        };
    }
    else
    {
        ClearActiveCombatAction();
    }
}

static void HandleItemUseEvent(va_list context)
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
            .heal_scaled_in_hook = false,
        };
    }
    else
    {
        ClearActiveCombatAction();
    }
}

static void HandleFairyTickEvent(va_list context)
{
    int tick;
    (void)context;
    if (s_options.fairy_speed <= 0)
    {
        return;
    }
    for (tick = 1; tick < s_options.fairy_speed; ++tick)
    {
        Game_UpdatePostBattleProgress();
    }
}

static void HandleEnemySpawnEvent(va_list context)
{
    const int slot = va_arg(context, int);
    if ((s_options.monster_level_scaling <= sc::kAreaScalingOff &&
         EffectiveWorldTier() == sc::kWorldTierNeutral &&
         s_options.enemy_pack_scaling <= sc::kEnemyPackOff) ||
        slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return;
    }
    MaybeQueueScalingReinforcements(slot);
    const int base_level = s_enemy_native_level[slot];
    const int effective = s_enemy_effective_level[slot];
    RefreshBattleDifficultyPct(effective - base_level);
    const uint16_t zenny = g_BattleEnemyBattlers[slot].zenny;
    if (zenny == 0U || ((base_level <= 0 || effective == base_level) &&
                        EffectiveWorldTier() == sc::kWorldTierNeutral))
    {
        return;
    }
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    g_BattleEnemyBattlers[slot].zenny = static_cast<uint16_t>(sc::ScaleReward({
        .kind = sc::RewardKind::EnemyZenny,
        .value = zenny,
        .base_level = base_level,
        .effective_level = effective,
        .world_tier = EffectiveWorldTier(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
    }));
}

static void HandleBattleEndEvent(va_list context)
{
    const int result = va_arg(context, int);
    if (s_options.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial &&
        s_options.dragon_trial_director > sc::kDirectorOff &&
        (result == kBattleVictory || result == kBattleDefeat || result == kBattleEndToArea))
    {
        sc::StepDragonTrialDirector(s_director_state, s_options.dragon_trial_director,
                                    BuildDirectorSample(result));
    }
    if (result == kBattleVictory)
    {
        ApplyBenchExpShare();
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::PendingWriteBack;
    }
    else if (result == kBattleDefeat)
    {
        s_battle_defeated = true;
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
    }
    else if (result == kBattleEndToArea)
    {
        s_post_battle_recovery_phase = PostBattleRecoveryPhase::PendingWriteBack;
    }
    else if (result == kBattleWriteBackComplete)
    {
        if (!IsBattleDefeatOutcome())
        {
            ApplyPostBattleRecovery();
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Completed;
        }
        else
        {
            s_post_battle_recovery_phase = PostBattleRecoveryPhase::Idle;
        }
    }
    DispatchAutoSort(HOOK_SORT_LIST_ITEMS, -1, 0);
    ResetStealState();
    ResetEnemyLevelTracking();
    s_reinforcements_queued_for_battle = false;
    s_queued_reinforcements_count = 0;
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_last_battle_exp = 0;
    s_current_exp_slot = -1;
    ClearActiveCombatAction();
}

static void HandleFieldStepEvent(va_list context)
{
    (void)context;
    MaybeFlushPendingPostBattleRecovery();
    ApplyEncounterSpawnScaling();
    ApplyFieldStepRegen();
}

static void HandleItemChangedEvent(va_list context)
{
    const int category = va_arg(context, int);
    if (category >= ITEM_CATEGORY_ITEM && category <= ITEM_CATEGORY_ACCESSORY)
    {
        DispatchAutoSort(category, -1, 0);
    }
}

static void HandleSkillLearnedEvent(va_list context)
{
    const int character = va_arg(context, int);
    const int ability = va_arg(context, int);
    if (ability >= 0 && ability < kLearnAbilitySlots)
    {
        s_learn_attempts[ability] = 0;
    }
    if (character >= 0 && character < CHAR_INDEX_COUNT)
    {
        DispatchAutoSort(-1, character, ability);
    }
}

static void HandleAutoSortAllEvent(va_list context)
{
    (void)context;
    DispatchAutoSort(-1, -1, 0);
}

static void HandleSortSelectedEvent(va_list context)
{
    const int list = va_arg(context, int);
    const int order = va_arg(context, int);
    EnsureSortOrdersInit();
    if (s_options.always_sort != 0U && list >= 0 && list < HOOK_SORT_LIST_COUNT)
    {
        const int32_t stored = (order > HOOK_SORT_ORDER_MANUAL && order <= HOOK_SORT_ORDER_TYPE)
                                   ? (int32_t)order
                                   : HOOK_SORT_ORDER_NONE;
        if (s_sort_orders[list] != stored)
        {
            s_sort_orders[list] = stored;
            s_sort_orders_dirty = 1U;
        }
        DispatchAutoSort(list, -1, 0);
    }
}

int Rewards_OnEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_BATTLE_START:
        HandleBattleStartEvent(context);
        break;
    case HOOK_TURN_START:
        HandleTurnBoundaryEvent(context, false);
        break;
    case HOOK_TURN_END:
        HandleTurnBoundaryEvent(context, true);
        break;
    case HOOK_FAIRY_TICK:
        HandleFairyTickEvent(context);
        break;
    case HOOK_ABILITY_USE:
        HandleAbilityUseEvent(context);
        break;
    case HOOK_ITEM_USE:
        HandleItemUseEvent(context);
        break;
    case HOOK_ENEMY_SPAWN:
        HandleEnemySpawnEvent(context);
        break;
    case HOOK_BATTLE_END:
        HandleBattleEndEvent(context);
        break;
    case HOOK_FIELD_STEP:
        HandleFieldStepEvent(context);
        break;
    case HOOK_FRAME_TICK:
        MaybeFlushPendingPostBattleRecovery();
        break;
    case HOOK_ITEM_GAINED:
    case HOOK_ITEM_REMOVED:
        HandleItemChangedEvent(context);
        break;
    case HOOK_SKILL_LEARNED:
        HandleSkillLearnedEvent(context);
        break;
    case HOOK_MENU_OPEN:
        HandleAutoSortAllEvent(context);
        break;
    case HOOK_GAME_LOADED:
        Rewards_ResetRuntime();
        SyncAlwaysRunLatch(s_options.always_run != 0U);
        if (s_game_loaded_fn != nullptr)
        {
            s_game_loaded_fn();
        }
        HandleAutoSortAllEvent(context);
        break;
    case HOOK_SORT_SELECTED:
        HandleSortSelectedEvent(context);
        break;
    default:
        break;
    }
    return 0;
}
