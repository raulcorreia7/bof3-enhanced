#pragma once

#include "game/item.h"
#include "game/state.h"

#include "../formulas/calc_abilities.h"
#include "../formulas/calc_rules.h"
#include "battle/records.h"
#include "rewards.h"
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

namespace bof3
{
namespace sc = runtime::detail;

enum
{
    kStealPitySteps = 4,
    kStealEnemySlots = 8,
    kStealSmoothMissCap = 8,
    kDropEnemyTypes = 256,
    kDropSmoothStep = 6,
    kDropSmoothMissCap = 16,
    kDropLuckyStep = 32,
    kDropLuckyMissCap = 8,
    kStealSmoothStep = 12,
    kStealLuckyStep = 64,
    kEscapeSmoothFloor = 24,
    kEscapeSmoothStep = 6,
    kEscapeLuckyBonus = 16,
    kEscapeLuckyFloor = 48,
    kEscapeLuckyStep = 16,
    kEscapePityBonus1 = 12,
    kEscapePityFloor1 = 42,
    kEscapePityBonus2 = 28,
    kEscapePityFloor2 = 56,
    kCritSmoothBonus = 0,
    kCritLuckyBonus = 3,
    kLuckyExtraEdgePct = 2,
    kEvadeSmoothBonus = 0,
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
    kRecoveryModeOff = 0,
    kRecoveryModeCleanse = 1,
    kRecoveryModeRevive = 2,
    kRecoveryModeReviveCleanse = 3,
    kRecoveryModeFull = 4,
    kBattleDefeat = 2,
    kBattleEndToArea = 3,
    kBattleWriteBackComplete = 4,
    kPartyFlagActive = 0x02U,
    kPartyFlagKo = 0x04U,
    kReviveHp = 1U,
    kRetailKoWillpower = 1U,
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
    uint16_t heal_scaled_target_mask = 0U;
    bool spell_crit_visual_triggered = false;

    [[nodiscard]] bool HasHealScaled(int slot) const noexcept
    {
        return slot >= 0 && slot < COMBATANT_COUNT &&
               (heal_scaled_target_mask & static_cast<uint16_t>(1U << slot)) != 0U;
    }

    void MarkHealScaled(int slot) noexcept
    {
        if (slot >= 0 && slot < COMBATANT_COUNT)
        {
            heal_scaled_target_mask =
                static_cast<uint16_t>(heal_scaled_target_mask | static_cast<uint16_t>(1U << slot));
        }
    }
};

struct ScaledEnemyLevel
{
    int slot = 0;
    int base_level = 0;
    int effective_level = 0;
};

// Shared mutable state owned by rewards.cpp.
extern RewardOptions s_options;
extern RewardsLevelUpFn s_level_up_fn;
extern RewardsLevelUpFn s_level_up_note_fn;
extern RewardsExtendedLevelUpFn s_extended_level_up_fn;
extern RewardsAutoSortFn s_auto_sort_fn;
extern RewardsNextLevelExpFn s_next_level_exp_fn;
extern RewardsAbilityMagicFn s_ability_magic_fn;
extern RewardsAbilityCategoryFn s_ability_category_fn;
extern RewardsAbilityInfoFn s_ability_info_fn;
extern RewardsQueueEnemySpawnFn s_queue_enemy_spawn_fn;
extern RewardsRebuildStatsFn s_rebuild_stats_fn;
extern RewardsSpellCritVisualFn s_spell_crit_voice_fn;
extern RewardsSpellCritVisualFn s_spell_crit_flash_fn;
extern RewardsGameLoadedFn s_game_loaded_fn;
extern ActiveCombatAction s_active_action;
extern int s_battle_difficulty_pct;
extern bool s_casino_payout_scaled;
extern int64_t s_last_battle_exp;
extern int s_current_exp_slot;
extern sc::DragonTrialDirectorState s_director_state;
extern int s_enemy_native_level[BATTLE_ENEMY_SLOT_COUNT];
extern int s_enemy_effective_level[BATTLE_ENEMY_SLOT_COUNT];

// Coordinator helpers (rewards.cpp).
void ClearActiveCombatAction() noexcept;

// Encounter, spawn spacing, and Director subsystem (encounter_spawn_system.cpp).
int EffectiveWorldTier() noexcept;
void SyncDirectorOptions() noexcept;
void ResetEnemyLevelTracking();
void ResetEncounterSpawnRuntime();
void ApplyEncounterSpawnScaling();
void RestoreRetailEncounterSpawnChances();
int PartyAverageLevel();
sc::EnemyEncounterTier ClassifyEnemyTierForSlot(int enemy_slot) noexcept;
sc::EnemyEncounterTier ClassifyCombatantTier(int battler_index) noexcept;
std::optional<ScaledEnemyLevel> QueryScaledEnemy(int battler_index) noexcept;
void CaptureBattleDirectorMeta() noexcept;
sc::DirectorBattleSample BuildDirectorSample(int result) noexcept;
int64_t HandleEnemyLevelHook(int64_t value, va_list context);
int64_t HandleEnemyStatHook(int64_t value, va_list context);
int64_t HandleEnemyExpHook(int64_t value, va_list context);
void HandleEnemySpawnEvent(va_list context);

// Combat scaling subsystem (combat_scaling_system.cpp).
bool IsPartySlot(int slot);
bool IsValidCombatant(int slot);
const Stats* BattlerStatsFor(int slot);
sc::CombatantSnapshot SnapshotCombatant(int slot) noexcept;
int64_t FindPartyMaxHpByCharId(int character_id) noexcept;
sc::ScaleCurve ActiveScaleCurve() noexcept;
int32_t ExtraPlayerEdgePct() noexcept;
bool OverdriveScalingActive() noexcept;
int32_t ComebackBonusForSlot(int slot);
int32_t EffectiveMagicScaling();
void ResetCombatScalingRuntime();
void ClearPrerolledSpellCrit() noexcept;
void HandleTurnBoundaryEvent(va_list context, bool is_turn_end);
void HandleBattleSePlayEvent(va_list context);
void HandleAbilityUseEvent(va_list context);
void HandleItemUseEvent(va_list context);
int64_t HandleElementResistanceHook(int64_t value, va_list context);
int64_t HandleDamageHook(int64_t value, va_list context);
int64_t HandleHitHpHook(int64_t value, va_list context);
int64_t HandleHitApHook(int64_t value, va_list context);
int64_t HandleHealAmountHook(int64_t value, va_list context);
int64_t HandleHitChanceHook(int64_t value, va_list context);
int64_t HandleCritChanceHook(int64_t value, va_list context);
int64_t HandleTurnSpeedHook(int64_t value, va_list context);
int64_t HandleTurnRegenHpHook(int64_t value, va_list context);
int64_t HandleTurnRegenApHook(int64_t value, va_list context);

// Economy, loot, level-lock, and sort subsystem (economy_loot_system.cpp).
int CharacterSlotFromID(int char_id);
void ResetStealState();
void ResetEconomyLootRuntime();
void DispatchAutoSort(int list_id, int character_index, int ability_id);
int64_t HandleExpHook(int64_t value, va_list context);
int64_t HandleZennyHook(int64_t value, va_list context);
int64_t HandleItemCountHook(int64_t value, va_list context);
int64_t HandleDropChanceHook(int64_t value, va_list context);
int64_t HandleEncounterHook(int64_t value, va_list context);
int64_t HandleLearnChanceHook(int64_t value, va_list context);
int64_t HandleStealChanceHook(int64_t value, va_list context);
int64_t HandleEscapeChanceHook(int64_t value, va_list context);
int64_t HandleLevelUpHook(int64_t value, va_list context);
int64_t HandleMasterLevelsHook(int64_t value, va_list context);
int64_t HandleMasterTeachAgainHook(int64_t value, va_list context);
int64_t HandleSkillInkFreeHook(int64_t value, va_list context);
int64_t HandleApCostHook(int64_t value, va_list context);
int64_t HandleDragonApCostHook(int64_t value, va_list context);
int64_t ResolveDragonTurnApCost(int slot, int64_t base_upkeep) noexcept;
void HandleFormChangeEvent(va_list context) noexcept;
int64_t HandleShopBuyHook(int64_t value, va_list context);
int64_t HandleShopSellHook(int64_t value, va_list context);
int64_t HandleEquipRegenHook(int64_t value, va_list context);
int64_t HandleFloorDamageHook(int64_t value, va_list context);
int64_t HandleInnCostHook(int64_t value, va_list context);
int64_t HandleCasinoPayoutHook(int64_t value, va_list context);
int64_t HandleFairyBuildPowerHook(int64_t value, va_list context);
int64_t HandleFishingBiteChanceHook(int64_t value, va_list context);
int64_t HandleFishingTensionHook(int64_t value, va_list context);
int64_t HandleFishingLureKeepHook(int64_t value, va_list context);
int64_t HandleDesertWaterHook(int64_t value, va_list context);
int64_t HandleSortOrderHook(int64_t value, va_list context);
int64_t HandleExpRecipientHook(int64_t value, va_list context);
int64_t HandleLimitExpHook(int64_t value, va_list context);
void HandleFairyTickEvent(va_list context);
void HandleItemChangedEvent(va_list context);
void HandleSkillLearnedEvent(va_list context);
void HandleAutoSortAllEvent(va_list context);
void HandleSortSelectedEvent(va_list context);

// Recovery and field regen subsystem (recovery_system.cpp).
void SyncAlwaysRunLatch(bool enable) noexcept;
void ResetRecoveryRuntime() noexcept;
void MaybeFlushPendingPostBattleRecovery();
void ApplyFieldStepRegen();
void HandleBattleStartRecovery() noexcept;
void HandleBattleEndRecovery(int result);

// Cross-subsystem battle lifecycle hooks.
void NoteEncounterTurnEnd() noexcept;
void ResetEncounterBattleState() noexcept;
void ResetEncounterBattleEndState() noexcept;
void ResetCombatBattleRegen() noexcept;

} // namespace bof3
