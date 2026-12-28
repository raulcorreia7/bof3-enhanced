#include "rewards.h"

#include "../extended_state.h"
#include "../qol/party_swap.h"
#include "../runtime_lifecycle.h"
#include "rewards_internal.h"
#include "runtime/encounter_tier_overrides.h"
#include "scaling/director.h"
#include "scaling/formulas.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
extern "C"
{
#include "game/game.h"

#include "battle/records.h"
#include "slus/exports.h"
}
#include "hooks/mods.h"
#include "match/bss_aliases.h"

namespace bof3
{

RewardOptions s_options = {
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

RewardsLevelUpFn s_level_up_fn = nullptr;
RewardsLevelUpFn s_level_up_note_fn = nullptr;
RewardsExtendedLevelUpFn s_extended_level_up_fn = nullptr;
RewardsAutoSortFn s_auto_sort_fn = nullptr;
RewardsNextLevelExpFn s_next_level_exp_fn = nullptr;
RewardsAbilityMagicFn s_ability_magic_fn = nullptr;
RewardsAbilityCategoryFn s_ability_category_fn = nullptr;
RewardsAbilityInfoFn s_ability_info_fn = nullptr;
RewardsQueueEnemySpawnFn s_queue_enemy_spawn_fn = nullptr;
RewardsRebuildStatsFn s_rebuild_stats_fn = nullptr;
RewardsSpellCritVisualFn s_spell_crit_voice_fn = nullptr;
RewardsSpellCritVisualFn s_spell_crit_flash_fn = nullptr;
RewardsGameLoadedFn s_game_loaded_fn = nullptr;
ActiveCombatAction s_active_action{};
int s_battle_difficulty_pct = sc::kPercent;
bool s_casino_payout_scaled = false;
int64_t s_last_battle_exp = 0;
int s_current_exp_slot = -1;
sc::DragonTrialDirectorState s_director_state{};
int s_enemy_native_level[BATTLE_ENEMY_SLOT_COUNT] = {0};
int s_enemy_effective_level[BATTLE_ENEMY_SLOT_COUNT] = {0};
uint16_t s_enemy_slot_id[BATTLE_ENEMY_SLOT_COUNT] = {0};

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
    const sc::DifficultyScalingState diff = sc::NormalizeDifficultyScalingState({
        .mode = out.difficulty_scaling_mode,
        .world_tier = out.world_tier,
        .director = out.dragon_trial_director,
        .monster_level_scaling = out.monster_level_scaling,
        .monster_level_offset = out.monster_level_offset,
        .monster_level_target = out.monster_level_target,
    });
    out.difficulty_scaling_mode = diff.mode;
    out.world_tier = diff.world_tier;
    out.dragon_trial_director = diff.director;
    out.monster_level_scaling = diff.monster_level_scaling;
    out.monster_level_offset = diff.monster_level_offset;
    out.monster_level_target = diff.monster_level_target;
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

static int ResolveNativeEnemyLevel(int slot, const EnemyBattler& battler, int prev_native,
                                   uint16_t prev_id, int effective_level) noexcept
{
    (void)slot;
    if (battler.type != GAME_NONE && battler.type < ENCOUNTER_ENEMY_COUNT)
    {
        const Enemy* const records = ENCOUNTER_ENEMIES;
        if (records != nullptr && records[battler.type].enemy_id.value == battler.enemy_id.value &&
            records[battler.type].level > 0)
        {
            return static_cast<int>(records[battler.type].level);
        }
    }
    if (prev_native > 0 && prev_id == battler.enemy_id.value)
    {
        return prev_native;
    }
    return effective_level;
}

static void ResyncEnemyLevelsAfterRestore(const int prev_native[BATTLE_ENEMY_SLOT_COUNT],
                                          const uint16_t prev_ids[BATTLE_ENEMY_SLOT_COUNT]) noexcept
{
    if (g_GameMode != GAME_MODE_BATTLE)
    {
        memset(s_enemy_native_level, 0, sizeof(s_enemy_native_level));
        memset(s_enemy_effective_level, 0, sizeof(s_enemy_effective_level));
        memset(s_enemy_slot_id, 0, sizeof(s_enemy_slot_id));
        return;
    }
    for (int slot = 0; slot < BATTLE_ENEMY_SLOT_COUNT; ++slot)
    {
        const EnemyBattler& battler = g_BattleEnemyBattlers[slot];
        const int effective = static_cast<int>(battler.level);
        if (effective <= 0)
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
            s_enemy_slot_id[slot] = 0U;
            continue;
        }
        const int native_level =
            ResolveNativeEnemyLevel(slot, battler, prev_native[slot], prev_ids[slot], effective);
        s_enemy_native_level[slot] = native_level;
        s_enemy_effective_level[slot] = effective;
        s_enemy_slot_id[slot] = battler.enemy_id.value;
    }
}

static void HandleRewardsStateRestored() noexcept
{
    int prev_native[BATTLE_ENEMY_SLOT_COUNT] = {0};
    uint16_t prev_ids[BATTLE_ENEMY_SLOT_COUNT] = {0};
    memcpy(prev_native, s_enemy_native_level, sizeof(prev_native));
    memcpy(prev_ids, s_enemy_slot_id, sizeof(prev_ids));
    bof3::ActiveExtendedState().ClearPendingSpawns();
    ResetRecoveryRuntime();
    ResetEconomyLootRuntime();
    ResetCombatScalingRuntime();
    ResetEncounterSpawnRuntime();
    bof3::ResetPartySwapState();
    ClearActiveCombatAction();
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_last_battle_exp = 0;
    s_current_exp_slot = -1;
    ResyncEnemyLevelsAfterRestore(prev_native, prev_ids);
}

static void EnsureRewardsRestoreRegistered() noexcept
{
    bof3::ActiveLifecycleRegistry().Register("rewards_restore",
                                             {.on_state_restored = &HandleRewardsStateRestored});
}

extern "C" void Rewards_Configure(const RewardOptions* options)
{
    EnsureRewardsRestoreRegistered();
    if (options == nullptr)
    {
        return;
    }
    const int32_t prev_dragon_ap = s_options.dragon_ap_percent;
    const int32_t prev_battle_regen = s_options.battle_regen_percent;
    s_options = NormalizeOptions(options);
    if (s_options.dragon_ap_percent != prev_dragon_ap ||
        s_options.battle_regen_percent != prev_battle_regen)
    {
        ResetDragonApTurnCache();
    }
    SyncDirectorOptions();
    if (s_options.monster_level_scaling <= sc::kAreaScalingOff &&
        EffectiveWorldTier() == sc::kWorldTierNeutral)
    {
        s_battle_difficulty_pct = sc::kPercent;
    }
    ApplyEncounterSpawnScaling();
    SyncAlwaysRunLatch(s_options.always_run != 0U);
    DispatchAutoSort(-1, -1, 0);
}

extern "C" void Rewards_SetLevelUpFn(RewardsLevelUpFn fn)
{
    s_level_up_fn = fn;
}

extern "C" void Rewards_SetLevelUpNoteFn(RewardsLevelUpFn fn)
{
    s_level_up_note_fn = fn;
}

extern "C" void Rewards_SetExtendedLevelUpFn(RewardsExtendedLevelUpFn fn)
{
    s_extended_level_up_fn = fn;
}

extern "C" void Rewards_SetNextLevelExpFn(RewardsNextLevelExpFn fn)
{
    s_next_level_exp_fn = fn;
}

extern "C" void Rewards_SetAbilityMagicFn(RewardsAbilityMagicFn fn)
{
    s_ability_magic_fn = fn;
}

extern "C" void Rewards_SetAbilityCategoryFn(RewardsAbilityCategoryFn fn)
{
    s_ability_category_fn = fn;
}

extern "C" void Rewards_SetAbilityInfoFn(RewardsAbilityInfoFn fn)
{
    s_ability_info_fn = fn;
}

extern "C" void Rewards_SetQueueEnemySpawnFn(RewardsQueueEnemySpawnFn fn)
{
    s_queue_enemy_spawn_fn = fn;
}

extern "C" void Rewards_SetRebuildStatsFn(RewardsRebuildStatsFn fn)
{
    s_rebuild_stats_fn = fn;
}

extern "C" void Rewards_SetSpellCritVoiceFn(RewardsSpellCritVisualFn fn)
{
    s_spell_crit_voice_fn = fn;
}

extern "C" void Rewards_SetSpellCritFlashFn(RewardsSpellCritVisualFn fn)
{
    s_spell_crit_flash_fn = fn;
}

extern "C" void Rewards_SetGameLoadedFn(RewardsGameLoadedFn fn)
{
    s_game_loaded_fn = fn;
}

void ClearActiveCombatAction() noexcept
{
    s_active_action = {};
    ClearPrerolledSpellCrit();
}

extern "C" void Rewards_ResetRuntime(void)
{
    ResetEconomyLootRuntime();
    ResetCombatScalingRuntime();
    ResetEncounterSpawnRuntime();
    ResetRecoveryRuntime();
    s_last_battle_exp = 0;
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_director_state = {};
    s_director_state.baseline_tier = s_options.world_tier;
    s_director_state.active_tier = s_options.world_tier;
    s_current_exp_slot = -1;
    ClearActiveCombatAction();
}

static int64_t HandleNoClipHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.debug_noclip != 0U ? 1 : value;
}

static int64_t HandleCanChangePartyHook(int64_t value, va_list context)
{
    const int area_id = va_arg(context, int);
    return bof3::EvaluateCanChangePartyHook(s_options.party_change_anywhere, value, area_id);
}

static int64_t HandlePartyComposeArchiveHook(int64_t value, va_list context)
{
    const auto a = static_cast<std::uint8_t>(va_arg(context, int));
    const auto b = static_cast<std::uint8_t>(va_arg(context, int));
    const auto c = static_cast<std::uint8_t>(va_arg(context, int));
    const std::int64_t slot =
        bof3::EvaluatePartyComposeHook(s_options.party_change_anywhere, a, b, c);
    return slot >= 0 ? slot : value;
}

extern "C" int64_t Rewards_FilterValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_ENEMY_LEVEL:
        return HandleEnemyLevelHook(value, context);
    case HOOK_ELEMENT_RESISTANCE:
        return HandleElementResistanceHook(value, context);
    case HOOK_ENEMY_STAT:
        return HandleEnemyStatHook(value, context);
    case HOOK_ENEMY_EXP:
        return HandleEnemyExpHook(value, context);
    case HOOK_REWARD_EXP:
        return HandleExpHook(value, context);
    case HOOK_REWARD_ZENNY:
        return HandleZennyHook(value, context);
    case HOOK_REWARD_ITEM_COUNT:
        return HandleItemCountHook(value, context);
    case HOOK_LIMIT_EXP:
        return HandleLimitExpHook(value, context);
    case HOOK_DAMAGE:
        return HandleDamageHook(value, context);
    case HOOK_HIT_HP:
        return HandleHitHpHook(value, context);
    case HOOK_HIT_AP:
        return HandleHitApHook(value, context);
    case HOOK_DROP_CHANCE:
        return HandleDropChanceHook(value, context);
    case HOOK_ENCOUNTER:
        return HandleEncounterHook(value, context);
    case HOOK_LEARN_CHANCE:
        return HandleLearnChanceHook(value, context);
    case HOOK_STEAL_CHANCE:
        return HandleStealChanceHook(value, context);
    case HOOK_ESCAPE_CHANCE:
        return HandleEscapeChanceHook(value, context);
    case HOOK_HIT_CHANCE:
        return HandleHitChanceHook(value, context);
    case HOOK_LEVEL_UP:
        return HandleLevelUpHook(value, context);
    case HOOK_MASTER_LEVELS:
        return HandleMasterLevelsHook(value, context);
    case HOOK_MASTER_TEACH_AGAIN:
        return HandleMasterTeachAgainHook(value, context);
    case HOOK_SKILL_INK_FREE:
        return HandleSkillInkFreeHook(value, context);
    case HOOK_AP_COST:
        return HandleApCostHook(value, context);
    case HOOK_DRAGON_AP_COST:
        return HandleDragonApCostHook(value, context);
    case HOOK_PRICE_BUY:
        return HandleShopBuyHook(value, context);
    case HOOK_PRICE_SELL:
        return HandleShopSellHook(value, context);
    case HOOK_INN_COST:
        return HandleInnCostHook(value, context);
    case HOOK_EQUIP_REGEN:
        return HandleEquipRegenHook(value, context);
    case HOOK_FLOOR_DAMAGE:
        return HandleFloorDamageHook(value, context);
    case HOOK_CASINO_PAYOUT:
        return HandleCasinoPayoutHook(value, context);
    case HOOK_FAIRY_BUILD_POWER:
        return HandleFairyBuildPowerHook(value, context);
    case HOOK_FISHING_BITE_CHANCE:
        return HandleFishingBiteChanceHook(value, context);
    case HOOK_FISHING_TENSION:
        return HandleFishingTensionHook(value, context);
    case HOOK_FISHING_LURE_KEEP:
        return HandleFishingLureKeepHook(value, context);
    case HOOK_DESERT_WATER:
        return HandleDesertWaterHook(value, context);
    case HOOK_EXP_RECIPIENT:
        return HandleExpRecipientHook(value, context);
    case HOOK_SORT_ORDER:
        return HandleSortOrderHook(value, context);
    case HOOK_TURN_REGEN_HP:
        return HandleTurnRegenHpHook(value, context);
    case HOOK_TURN_REGEN_AP:
        return HandleTurnRegenApHook(value, context);
    case HOOK_HEAL_AMOUNT:
        return HandleHealAmountHook(value, context);
    case HOOK_CRIT_CHANCE:
        return HandleCritChanceHook(value, context);
    case HOOK_TURN_SPEED:
        return HandleTurnSpeedHook(value, context);
    case HOOK_NO_CLIP:
        return HandleNoClipHook(value, context);
    case HOOK_CAN_CHANGE_PARTY:
        return HandleCanChangePartyHook(value, context);
    case HOOK_PARTY_COMPOSE_ARCHIVE:
        return HandlePartyComposeArchiveHook(value, context);
    default:
        return value;
    }
}

static void HandleBattleStartEvent(va_list context)
{
    (void)context;
    bof3::ActiveExtendedState().ClearPendingSpawns();
    ResetStealState();
    ResetCombatBattleRegen();
    ResetEncounterBattleState();
    s_last_battle_exp = 0;
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    HandleBattleStartRecovery();
    DispatchAutoSort(-1, -1, 0);
    s_current_exp_slot = -1;
    ClearActiveCombatAction();
    bof3::ActiveLifecycleRegistry().Dispatch(bof3::LifecycleEvent::BattleStart);
}

static void HandleBattleEndEvent(va_list context)
{
    const int result = va_arg(context, int);
    if (s_options.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial &&
        s_options.dragon_trial_director > sc::kDirectorOff &&
        (result == kBattleVictory || result == kBattleDefeat || result == kBattleEndToArea))
    {
        sc::StepDragonTrialDirector(s_director_state, s_options.dragon_trial_director,
                                    BuildDirectorSample(result), &runtime::HostScalingConfig());
    }
    HandleBattleEndRecovery(result);
    DispatchAutoSort(-1, -1, 0);
    ResetStealState();
    ResetEncounterBattleEndState();
    bof3::ActiveExtendedState().ClearPendingSpawns();
    s_battle_difficulty_pct = sc::kPercent;
    s_casino_payout_scaled = false;
    s_last_battle_exp = 0;
    s_current_exp_slot = -1;
    ClearActiveCombatAction();
    bof3::ActiveLifecycleRegistry().Dispatch(bof3::LifecycleEvent::BattleEnd);
}

static void HandleFieldStepEvent(va_list context)
{
    (void)context;
    MaybeFlushPendingPostBattleRecovery();
    ApplyEncounterSpawnScaling();
    ApplyFieldStepRegen();
}

static bool DispatchBattleOrFieldEvent(int id, va_list context)
{
    switch (id)
    {
    case HOOK_BATTLE_START:
        HandleBattleStartEvent(context);
        return true;
    case HOOK_TURN_START:
        HandleTurnBoundaryEvent(context, false);
        DispatchAutoSort(-1, -1, 0);
        return true;
    case HOOK_TURN_END:
        HandleTurnBoundaryEvent(context, true);
        DispatchAutoSort(-1, -1, 0);
        return true;
    case HOOK_FAIRY_TICK:
        HandleFairyTickEvent(context);
        return true;
    case HOOK_SE_PLAY:
        HandleBattleSePlayEvent(context);
        return true;
    case HOOK_ABILITY_USE:
        HandleAbilityUseEvent(context);
        return true;
    case HOOK_ITEM_USE:
        HandleItemUseEvent(context);
        return true;
    case HOOK_ENEMY_SPAWN:
        HandleEnemySpawnEvent(context);
        return true;
    case HOOK_FORM_CHANGE:
        HandleFormChangeEvent(context);
        return true;
    case HOOK_BATTLE_END:
        HandleBattleEndEvent(context);
        return true;
    case HOOK_FIELD_STEP:
        HandleFieldStepEvent(context);
        return true;
    case HOOK_PARTY_REST:
        if (s_options.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial &&
            s_options.dragon_trial_director > sc::kDirectorOff)
        {
            sc::OnDirectorPartyRest(s_director_state, s_options.dragon_trial_director,
                                    &runtime::HostScalingConfig());
        }
        return true;
    case HOOK_CHAPTER_CHANGE:
        if (s_options.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial &&
            s_options.dragon_trial_director > sc::kDirectorOff)
        {
            sc::OnDirectorChapterChange(s_director_state, s_options.dragon_trial_director,
                                        &runtime::HostScalingConfig());
        }
        return true;
    case HOOK_FRAME_TICK:
        MaybeFlushPendingPostBattleRecovery();
        return true;
    default:
        return false;
    }
}

extern "C" int Rewards_OnEvent(int id, va_list context)
{
    EnsureRewardsRestoreRegistered();
    if (DispatchBattleOrFieldEvent(id, context))
    {
        return 0;
    }
    switch (id)
    {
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

} // namespace bof3
