#include "rewards.h"

#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
extern "C"
{
#include "game/character.h"

#include "engine/game/00/game_00.h"
#include "menu/inventory.h"

#include <platform/native/types.h>
}
#include "hooks/mods.h"
#include "menu/save_data.h"

enum
{
    kRewardCeiling = 9999999,
    kChanceCeiling = 255,
    kStealCeiling = 256,
    kStealPitySteps = 4,
    kStealEnemySlots = 8,
    kLearnAbilitySlots = 256,
    kLearnPityMaxShift = 7,
    kEscapeCeiling = 64,
    kApCostCeiling = 255,
    kItemStackCeiling = 99,
    kEncounterDisableThreshold = 0x7FFFFFFF,
    kFishingNoSnapThreshold = 0x7FFFFFFF,
    kBattleVictory = 1,
    kPercent = 100,
    kEnemyHpCap = 65534,
    kEnemyHpSentinel = 65535,
    kEnemyApCap = 65535,
    kEnemyExpCap = 65535,
    kEnemyLevelCap = 999,
    kEnemyStatCap = 999,
    kAreaScalingOff = 0,
    kAreaScalingUnder = 1,
    kAreaScalingClose = 2,
    kAreaScalingEqual = 3,
    kAreaScalingOver = 4,
    kAreaScalingHard = 5,
    kAreaScalingUnderOffset = -2,
    kAreaScalingCloseOffset = -1,
    kAreaScalingEqualOffset = 0,
    kAreaScalingOverOffset = 2,
    kAreaScalingHardOffset = 4,
    kLevelingSpeedMax = 1000,
    kApCostPercentMax = 200,
    kDamageCapUncapped = 32767,
    kMagicIntDivisor = 200,
    kMagicIntMaxBonusPct = 400,
    kHealIntDivisor = 220,
    kHealIntMaxBonusPct = 150,
    kSkillAgiHalfDivisor = 2,
    kSkillPwrDivisor = 360,
    kSkillPwrMaxBonusPct = 120,
    kCritAgiDivisor = 600,
    kCritAgiMaxBonus = 45,
    kTurnSpeedDivisor = 350,
    kTurnSpeedMaxBonusPct = 60,
    kCleanseStatusMask = STATUS_AILMENT_MASK,
    kLearnModePity = 1,
    kLearnModeDouble = 2,
    kLearnModeGuaranteed = 3,
    kStealModePity = 1,
    kStealModeDouble = 2,
    kStealModeTriple = 3,
    kStealModeGuaranteed = 4,
    kStealTripleMultiplier = 3,
    kFishingModeForgiving = 1,
    kFishingModeRelaxed = 2,
    kFishingModeNoSnap = 3,
    kFishingWindowNumerator = 3,
    kFishingWindowDenominator = 2,
    kRecoveryModeCleanse = 1,
    kRecoveryModeRevive = 2,
    kRecoveryModeFull = 3,
    kBattleEndToArea = 3,
    kCharacterStatCount = 6,
    kTurnRegenScale = 10000U,
    kTurnRegenBaseBp = 400U,
    kTurnRegenDefenseCap = 200U,
    kPecoRegenPercent = 125U,
    kFieldRegenLightHpRate = 12U,
    kFieldRegenLightHpBase = 400U,
    kFieldRegenLightApRate = 7U,
    kFieldRegenLightApBase = 200U,
    kFieldRegenMediumHpRate = 25U,
    kFieldRegenMediumHpBase = 800U,
    kFieldRegenMediumApRate = 15U,
    kFieldRegenMediumApBase = 400U,
    kFieldRegenStrongHpRate = 60U,
    kFieldRegenStrongHpBase = 1500U,
    kFieldRegenStrongApRate = 35U,
    kFieldRegenStrongApBase = 800U,
    kFieldRegenModeLight = 1,
    kFieldRegenModeMedium = 2,
    kFieldRegenModeStrong = 3
};

static RewardOptions s_options = {
    .leveling_speed = kPercent,
    .zenny_multiplier = 1,
    .drop_rate_multiplier = 1,
    .item_multiplier = 1,
    .encounter_rate_percent = kPercent,
    .ap_cost_percent = kPercent,
    .dragon_ap_percent = kPercent,
    .shop_buy_percent = kPercent,
    .shop_sell_percent = kPercent,
    .fairy_speed = 1,
};

static RewardsLevelUpFn s_level_up_fn = nullptr;
static RewardsLevelUpFn s_level_up_note_fn = nullptr;
static RewardsAutoSortFn s_auto_sort_fn = nullptr;
static RewardsNextLevelExpFn s_next_level_exp_fn = nullptr;
static RewardsAbilityMagicFn s_ability_magic_fn = nullptr;
static int s_current_exp_slot = -1;
static int s_active_ability_attacker = -1;
static int s_active_ability_id = 0;
static uint8_t s_steal_misses[kStealEnemySlots] = {0};
static int s_last_steal_slot = -1;
static uint8_t s_learn_attempts[kLearnAbilitySlots] = {0};
static int64_t s_last_battle_exp = 0;
static uint32_t s_hp_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint32_t s_ap_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_battle_hp_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
static uint64_t s_battle_ap_regen_acc[BATTLE_PARTY_CHARACTERS_COUNT] = {0};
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
    if (value < 0)
    {
        return 0;
    }
    return value > kApCostPercentMax ? kApCostPercentMax : value;
}

static RewardOptions NormalizeOptions(const RewardOptions* in)
{
    RewardOptions out = *in;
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
        out.encounter_rate_percent = kPercent;
        out.ap_cost_percent = kPercent;
        out.dragon_ap_percent = kPercent;
        out.shop_buy_percent = kPercent;
        out.shop_sell_percent = kPercent;
        out.fairy_speed = 1;
    }
    if (out.leveling_speed <= 0)
    {
        out.leveling_speed = kPercent;
    }
    out.leveling_speed = std::min<int32_t>(out.leveling_speed, kLevelingSpeedMax);
    out.ap_cost_percent = ClampApCostPercent(out.ap_cost_percent);
    out.dragon_ap_percent = ClampApCostPercent(out.dragon_ap_percent);
    out.monster_level_scaling =
        std::clamp(out.monster_level_scaling, static_cast<int32_t>(kAreaScalingOff),
                   static_cast<int32_t>(kAreaScalingHard));
    out.healing_int_scaling = ClampApCostPercent(out.healing_int_scaling);
    out.skill_pwr_scaling = ClampApCostPercent(out.skill_pwr_scaling);
    out.crit_agi_scaling = ClampApCostPercent(out.crit_agi_scaling);
    out.turn_speed_scaling = ClampApCostPercent(out.turn_speed_scaling);
    out.battle_regen_percent = ClampApCostPercent(out.battle_regen_percent);
    out.fairy_speed = std::max(out.fairy_speed, 1);
    return out;
}

void Rewards_Configure(const RewardOptions* options)
{
    if (options == nullptr)
    {
        return;
    }
    s_options = NormalizeOptions(options);
    if (s_options.always_run)
    {
        g_SaveData.auto_run = 1;
    }
}

void Rewards_SetLevelUpFn(RewardsLevelUpFn fn)
{
    s_level_up_fn = fn;
}

void Rewards_SetLevelUpNoteFn(RewardsLevelUpFn fn)
{
    s_level_up_note_fn = fn;
}

void Rewards_SetNextLevelExpFn(RewardsNextLevelExpFn fn)
{
    s_next_level_exp_fn = fn;
}

void Rewards_SetAbilityMagicFn(RewardsAbilityMagicFn fn)
{
    s_ability_magic_fn = fn;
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
    for (i = 0; i < kLearnAbilitySlots; ++i)
    {
        s_learn_attempts[i] = 0;
    }
    s_last_battle_exp = 0;
    memset(s_hp_regen_acc, 0, sizeof(s_hp_regen_acc));
    memset(s_ap_regen_acc, 0, sizeof(s_ap_regen_acc));
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    s_runtime_level_lock_override = 0U;
    s_runtime_level_lock_value = 0U;
    s_current_exp_slot = -1;
    s_active_ability_attacker = -1;
    s_active_ability_id = 0;
}

static int CharacterSlotFromId(int char_id)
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
        return (uint32_t)kRewardCeiling;
    }
    if (s_next_level_exp_fn != nullptr)
    {
        const uint32_t next_exp = s_next_level_exp_fn(char_index);
        return next_exp > 0U ? next_exp - 1U : (uint32_t)kRewardCeiling;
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
    return Rewards_LevelLocked(char_index) ? 1 : 0;
}

static int64_t Cap(int64_t value, int64_t ceiling)
{
    return value > ceiling ? ceiling : value;
}

static int64_t Multiply(int64_t value, int32_t multiplier, int64_t ceiling)
{
    if (value <= 0)
    {
        return value;
    }
    if (multiplier <= 1)
    {
        return Cap(value, ceiling);
    }
    return Cap(value * multiplier, ceiling);
}

static int64_t ScalePercentRound(int64_t value, int32_t percent, int64_t ceiling)
{
    if (value <= 0)
    {
        return value;
    }
    if (percent <= 0 || percent == kPercent)
    {
        return Cap(value, ceiling);
    }
    return Cap((value * (int64_t)percent + kPercent / 2) / kPercent, ceiling);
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

static int AreaScalingLevelOffset(int mode)
{
    switch (mode)
    {
    case kAreaScalingUnder:
        return kAreaScalingUnderOffset;
    case kAreaScalingClose:
        return kAreaScalingCloseOffset;
    case kAreaScalingEqual:
        return kAreaScalingEqualOffset;
    case kAreaScalingOver:
        return kAreaScalingOverOffset;
    case kAreaScalingHard:
        return kAreaScalingHardOffset;
    default:
        return kAreaScalingEqualOffset;
    }
}

static int EffectiveEnemyLevel(int native_level)
{
    int target;
    if (native_level <= 0 || s_options.monster_level_scaling <= kAreaScalingOff)
    {
        return native_level;
    }
    target = PartyAverageLevel() + AreaScalingLevelOffset(s_options.monster_level_scaling);
    target = std::max(target, 1);
    target = std::min<int>(target, kEnemyLevelCap);
    return std::max(target, native_level);
}

static int64_t HandleEnemyLevelHook(int64_t value, va_list context)
{
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0)
    {
        return value;
    }
    return EffectiveEnemyLevel((int)value);
}

static int64_t HandleEnemyStatHook(int64_t value, va_list context)
{
    int stat;
    int64_t level;
    int64_t native_level;
    int64_t scaled;
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    stat = va_arg(context, int);
    level = va_arg(context, int);
    native_level = va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0 || native_level <= 0 || level <= native_level)
    {
        return value;
    }
    if (stat == STAT_HP && value >= kEnemyHpSentinel)
    {
        return value;
    }
    if (stat == STAT_AGILITY || stat == STAT_INTELLIGENCE)
    {
        const double exponent = stat == STAT_AGILITY ? 0.75 : 0.9;
        scaled = static_cast<int64_t>(std::llround(
            static_cast<double>(value) *
            std::pow(static_cast<double>(level) / static_cast<double>(native_level), exponent)));
    }
    else
    {
        scaled = (value * level + native_level / 2) / native_level;
    }
    switch (stat)
    {
    case STAT_HP:
        scaled = Cap(scaled, kEnemyHpCap);
        break;
    case STAT_AP:
        scaled = Cap(scaled, kEnemyApCap);
        break;
    default:
        scaled = Cap(scaled, kEnemyStatCap);
        break;
    }
    return scaled > value ? scaled : value;
}

static int64_t HandleEnemyExpHook(int64_t value, va_list context)
{
    int native_level;
    int effective;
    int64_t numerator;
    int64_t denominator;
    int64_t scaled;
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    native_level = va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0 || native_level <= 0 || s_options.monster_level_scaling <= kAreaScalingOff)
    {
        return value;
    }
    effective = EffectiveEnemyLevel(native_level);
    if (effective <= native_level)
    {
        return value;
    }
    /* Native enemy EXP grows ~level^2.4; square the effective/native ratio, rounding half up. */
    numerator = (int64_t)effective * effective;
    denominator = (int64_t)native_level * native_level;
    scaled = (value * numerator + denominator / 2) / denominator;
    return Cap(scaled > value ? scaled : value, kEnemyExpCap);
}

static int64_t FilterExp(int64_t share, int source)
{
    if (source == SOURCE_BATTLE)
    {
        int64_t final_share;
        if (s_options.shared_training && std::cmp_greater(g_Battle.outcome.reward_exp, share))
        {
            share = g_Battle.outcome.reward_exp;
        }
        final_share = ScalePercentRound(share, s_options.leveling_speed, kRewardCeiling);
        s_last_battle_exp = final_share;
        return final_share;
    }
    return ScalePercentRound(share, s_options.leveling_speed, kRewardCeiling);
}

static int64_t FilterZenny(int64_t zenny)
{
    return Multiply(zenny, s_options.zenny_multiplier, kRewardCeiling);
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
    if (held < kItemStackCeiling && held + scaled > kItemStackCeiling)
    {
        const int64_t room = kItemStackCeiling - held;
        return (room < count && held + count <= kItemStackCeiling) ? count : room;
    }
    return scaled;
}

static int64_t FilterItemCount(int64_t count, int category, int item_id)
{
    int64_t scaled;
    if (count <= 0 || s_options.item_multiplier <= 1 || category < ITEM_CATEGORY_ITEM ||
        category >= ITEM_CATEGORY_VITAL)
    {
        return count;
    }
    scaled = Multiply(count, s_options.item_multiplier, kItemStackCeiling);
    return ClampScaledItemCount(count, scaled, category, item_id);
}

static int64_t FilterEncounter(int64_t threshold)
{
    if (s_options.no_random_encounters || s_options.encounter_rate_percent <= 0)
    {
        return kEncounterDisableThreshold;
    }
    if (s_options.encounter_rate_percent == kPercent || threshold <= 0)
    {
        return threshold;
    }
    {
        const int64_t scaled = (threshold * kPercent) / s_options.encounter_rate_percent;
        return scaled < 1 ? 1 : scaled;
    }
}

static int64_t FilterLearnChance(int64_t denom, int ability)
{
    if (denom <= 1)
    {
        return denom;
    }
    switch (s_options.learn_rate_mode)
    {
    case kLearnModePity:
    {
        unsigned shift = 0;
        if (ability >= 0 && ability < kLearnAbilitySlots)
        {
            shift = s_learn_attempts[ability];
            if (s_learn_attempts[ability] < kLearnPityMaxShift)
            {
                s_learn_attempts[ability]++;
            }
        }
        {
            const int64_t scaled = denom >> shift;
            return scaled > 1 ? scaled : 1;
        }
    }
    case kLearnModeDouble:
        return (denom + 1) / 2;
    case kLearnModeGuaranteed:
        return 1;
    default:
        return denom;
    }
}

static int IsStealSlotEmpty(int enemy_slot)
{
    return enemy_slot >= 0 && enemy_slot < kStealEnemySlots &&
           g_BattleEnemyBattlers[enemy_slot].drops[0].rate != 0 &&
           g_BattleEnemyBattlers[enemy_slot].drops[0].item == 0;
}

static int64_t FilterStealChance(int64_t threshold, int enemy_slot)
{
    if (threshold <= 0 || IsStealSlotEmpty(enemy_slot))
    {
        return 0;
    }
    switch (s_options.steal_rate_mode)
    {
    case kStealModePity:
    {
        static const int64_t s_steal_pity_bonus[kStealPitySteps] = {0, 64, 144, 256};
        int64_t bonus = 0;
        if (enemy_slot >= 0 && enemy_slot < kStealEnemySlots)
        {
            const uint8_t misses = s_steal_misses[enemy_slot];
            const unsigned idx = misses < (uint8_t)kStealPitySteps
                                     ? (unsigned)misses
                                     : (unsigned)(kStealPitySteps - 1);
            bonus = s_steal_pity_bonus[idx];
            if (s_steal_misses[enemy_slot] < (uint8_t)(kStealPitySteps - 1))
            {
                s_steal_misses[enemy_slot]++;
            }
            s_last_steal_slot = enemy_slot;
        }
        return Cap(threshold + bonus, kStealCeiling);
    }
    case kStealModeDouble: /* 2x */
        return Cap(threshold * 2, kStealCeiling);
    case kStealModeTriple: /* 3x */
        return Cap(threshold * kStealTripleMultiplier, kStealCeiling);
    case kStealModeGuaranteed: /* guaranteed */
        return kStealCeiling;
    default:
        return threshold;
    }
}

static int64_t FilterEscapeChance(int64_t roll)
{
    switch (s_options.escape_rate_mode)
    {
    case 1: /* 2x */
        return Cap(roll * 2, kEscapeCeiling);
    case 2: /* guaranteed (non-boss) */
        return kEscapeCeiling;
    default:
        return roll;
    }
}

static int64_t FilterLevelUp(int64_t gain, int char_id, int stat)
{
    s8 mod;
    if (s_options.master_penalty_mode <= 0 || char_id < 0 || char_id >= CHAR_INDEX_COUNT ||
        stat < 0 || stat >= kCharacterStatCount)
    {
        return gain;
    }
    mod = g_SaveData.characters[char_id].level_up_modifiers[stat];
    if (mod >= 0)
    {
        return gain;
    }
    if (s_options.master_penalty_mode == 1)
    {
        /* Half negative master penalties. */
        return gain + (((-mod) + 1) / 2);
    }
    /* Remove negative master penalties while keeping positive bonuses. */
    return gain - mod;
}

int64_t Rewards_MasterLevels(int64_t required)
{
    if (required <= 1)
    {
        return required;
    }
    switch (s_options.master_level_mode)
    {
    case 1: /* half */
        return (required + 1) / 2;
    case 2: /* 1 level */
        return 1;
    default:
        return required;
    }
}

static int64_t FilterApCost(int64_t cost, int32_t percent)
{
    int64_t scaled;
    if (cost <= 0 || percent == kPercent)
    {
        return cost;
    }
    if (percent <= 0)
    {
        return 0;
    }
    scaled = (cost * percent) / kPercent;
    scaled = std::max<int64_t>(scaled, 1);
    return Cap(scaled, kApCostCeiling);
}

static int64_t FilterShopBuy(int64_t price)
{
    if (price <= 0 || s_options.shop_buy_percent == kPercent)
    {
        return price;
    }
    {
        const int64_t scaled = (price * s_options.shop_buy_percent) / kPercent;
        return scaled < 1 ? 1 : Cap(scaled, kRewardCeiling);
    }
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
    const int32_t sell_percent = EffectiveShopSellPercent();
    if (price <= 0 || sell_percent == kPercent)
    {
        return price;
    }
    {
        const int64_t scaled = (price * sell_percent) / kPercent;
        return scaled < 1 ? 1 : Cap(scaled, kRewardCeiling);
    }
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
    (void)va_arg(context, int);
    return FilterZenny(value);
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
    if (source == SOURCE_FISHING && s_options.fish_multiplier > 1)
    {
        const int64_t scaled = Multiply(value, s_options.fish_multiplier, kItemStackCeiling);
        return ClampScaledItemCount(value, scaled, category, item_id);
    }
    return FilterItemCount(value, category, item_id);
}

static int64_t HandleDropChanceHook(int64_t value, va_list context)
{
    (void)context;
    return Multiply(value, s_options.drop_rate_multiplier, kChanceCeiling);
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
    (void)context;
    return FilterEscapeChance(value);
}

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
    return FilterApCost(value, s_options.ap_cost_percent);
}

static int64_t HandleDragonApCostHook(int64_t value, va_list context)
{
    (void)context;
    return FilterApCost(value, s_options.dragon_ap_percent);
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
    slot = CharacterSlotFromId(g_Game.members[battler_index].chr.character_id);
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

static int64_t ScaleMagicHitHp(int64_t value, int attacker)
{
    const int64_t caster_int = g_Game.members[attacker].chr.stats.intelligence;
    const int64_t extra_pct =
        Cap((caster_int * caster_int) / kMagicIntDivisor, kMagicIntMaxBonusPct);
    if (extra_pct <= 0)
    {
        return value;
    }
    if (value >= kDamageCapUncapped)
    {
        return kDamageCapUncapped;
    }
    return Cap((value * (kPercent + extra_pct)) / kPercent, kDamageCapUncapped);
}

static int64_t ScaleSkillPwrHitHp(int64_t value, int attacker)
{
    const Character* c = &g_Game.members[attacker].chr;
    const int64_t stat =
        (int64_t)c->stats.power + ((int64_t)c->stats.agility / kSkillAgiHalfDivisor);
    const int64_t bonus_pct =
        Cap((stat * s_options.skill_pwr_scaling) / kSkillPwrDivisor, kSkillPwrMaxBonusPct);
    if (bonus_pct <= 0)
    {
        return value;
    }
    if (value >= kDamageCapUncapped)
    {
        return kDamageCapUncapped;
    }
    return Cap((value * (kPercent + bonus_pct)) / kPercent, kDamageCapUncapped);
}

static int64_t HandleHitHpHook(int64_t value, va_list context)
{
    const int target = va_arg(context, int);
    const int attacker = s_active_ability_attacker;
    const int ability_id = s_active_ability_id;
    s_active_ability_attacker = -1;
    s_active_ability_id = 0;
    if (value <= 0 || attacker < 0 || attacker >= BATTLE_PARTY_CHARACTERS_COUNT ||
        target < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    const bool ability_is_magic = (s_ability_magic_fn == nullptr)
                                      ? (s_options.magic_int_boost != 0U)
                                      : (s_ability_magic_fn(ability_id) != 0);
    if (ability_is_magic)
    {
        return s_options.magic_int_boost != 0U ? ScaleMagicHitHp(value, attacker) : value;
    }
    if (s_options.skill_pwr_scaling > 0)
    {
        return ScaleSkillPwrHitHp(value, attacker);
    }
    return value;
}

static int64_t HandleHealAmountHook(int64_t value, va_list context)
{
    const int battler_index = va_arg(context, int);
    (void)va_arg(context, int);
    const int caster = s_active_ability_attacker;
    if (s_options.healing_int_scaling <= 0 || value <= 0 || battler_index < 0 ||
        battler_index >= BATTLE_PARTY_CHARACTERS_COUNT || caster < 0 ||
        caster >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    const int64_t caster_int = g_Game.members[caster].chr.stats.intelligence;
    const int64_t bonus_pct =
        Cap((caster_int * s_options.healing_int_scaling) / kHealIntDivisor, kHealIntMaxBonusPct);
    if (bonus_pct <= 0)
    {
        return value;
    }
    if (value >= kDamageCapUncapped)
    {
        return kDamageCapUncapped;
    }
    return Cap((value * (kPercent + bonus_pct)) / kPercent, kDamageCapUncapped);
}

static int64_t HandleCritChanceHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    if (s_options.crit_agi_scaling <= 0 || slot < 0 || slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    const int64_t agi = g_Game.members[slot].chr.stats.agility;
    const int64_t bonus =
        Cap((agi * s_options.crit_agi_scaling) / kCritAgiDivisor, kCritAgiMaxBonus);
    return Cap(value + bonus, kChanceCeiling);
}

static int64_t HandleTurnSpeedHook(int64_t value, va_list context)
{
    const int index = va_arg(context, int);
    if (s_options.turn_speed_scaling <= 0 || value <= 0 || index < 0 ||
        index >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    const int64_t agi = g_Game.members[index].chr.stats.agility;
    const int64_t bonus_pct =
        Cap((agi * s_options.turn_speed_scaling) / kTurnSpeedDivisor, kTurnSpeedMaxBonusPct);
    if (bonus_pct <= 0)
    {
        return value;
    }
    if (value >= INT16_MAX)
    {
        return INT16_MAX;
    }
    return Cap((value * (kPercent + bonus_pct)) / kPercent, INT16_MAX);
}

static int64_t HandleFishingLureKeepHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.keep_fishing_lure != 0U ? 1 : value;
}

static int64_t HandleTurnRegenHpHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (s_options.battle_regen_percent <= 0 || slot < 0 || slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    {
        const Character* c = &g_Game.members[slot].chr;
        const uint64_t max_hp = c->stats.max_hp;
        const uint64_t hp = c->hp;
        if (hp == 0 || max_hp == 0 || hp >= max_hp)
        {
            s_battle_hp_regen_acc[slot] = 0;
            return value;
        }
        /* Deterministic per-round HP regen: steady 4% max-HP base + up to 2% DEF vitality
         * (1/10000 fixed-point, zero RNG, independent of damage variance); Peco gets +25%. */
        const uint64_t missing = max_hp - hp;
        const uint64_t def_cap =
            c->stats.defense > kTurnRegenDefenseCap ? kTurnRegenDefenseCap : c->stats.defense;
        uint64_t rate_bp = kTurnRegenBaseBp + def_cap;
        if (c->character_id == CHAR_ID_PECO)
        {
            rate_bp = (rate_bp * kPecoRegenPercent) / kPercent;
        }
        const uint64_t per_round_fp =
            (max_hp * rate_bp * (uint64_t)s_options.battle_regen_percent) / kPercent;
        s_battle_hp_regen_acc[slot] += per_round_fp;
        uint64_t heal = s_battle_hp_regen_acc[slot] / kTurnRegenScale;
        s_battle_hp_regen_acc[slot] %= kTurnRegenScale;
        heal = std::min(heal, missing);
        /* Negative turn hp_change represents healing in Battle_ApplyTurnDamage. */
        return value - (int64_t)heal;
    }
}

static int64_t HandleTurnRegenApHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    if (s_options.battle_regen_percent <= 0 || slot < 0 || slot >= BATTLE_PARTY_CHARACTERS_COUNT)
    {
        return value;
    }
    {
        const Character* c = &g_Game.members[slot].chr;
        const uint64_t max_ap = c->stats.max_ap;
        const uint64_t ap = c->ap;
        if (c->hp == 0 || max_ap == 0 || ap >= max_ap)
        {
            s_battle_ap_regen_acc[slot] = 0;
            return value;
        }
        /* Deterministic per-round AP regen (~60% of HP rate): steady 2.5% max-AP base + up to
         * 1.5% INT scaling (zero RNG, steady every round). */
        const uint64_t missing = max_ap - ap;
        const uint64_t int_cap = c->stats.intelligence > kTurnRegenDefenseCap
                                     ? kTurnRegenDefenseCap
                                     : c->stats.intelligence;
        const uint64_t rate_bp = 250U + ((int_cap * 150U) / kTurnRegenDefenseCap);
        const uint64_t per_round_fp =
            (max_ap * rate_bp * (uint64_t)s_options.battle_regen_percent) / kPercent;
        s_battle_ap_regen_acc[slot] += per_round_fp;
        uint64_t heal = s_battle_ap_regen_acc[slot] / kTurnRegenScale;
        s_battle_ap_regen_acc[slot] %= kTurnRegenScale;
        heal = std::min(heal, missing);
        return value - (int64_t)heal;
    }
}

// NOLINTNEXTLINE(readability-function-size)
int64_t Rewards_FilterValue(int id, int64_t value, va_list context)
{
    switch (id)
    {
    case HOOK_ENEMY_LEVEL:
        return HandleEnemyLevelHook(value, context);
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
    case HOOK_HIT_HP:
        return HandleHitHpHook(value, context);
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
    default:
        return value;
    }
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

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
static void ApplyPostBattleRecovery()
{
    const int mode = s_options.second_wind ? kRecoveryModeFull : s_options.post_battle_recovery;
    unsigned i;
    if (mode <= 0)
    {
        return;
    }
    const unsigned count = g_Battle.party_count > 0 ? g_Battle.party_count : g_Game.party_size;
    for (i = 0; i < count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        Character* member = &g_Game.members[i].chr;
        Character* saved = FindSavedCharacter(member->character_id);
        if (member->stats.max_hp == 0)
        {
            continue;
        }
        if (mode == kRecoveryModeFull)
        {
            const u16 clear_mask = static_cast<u16>(static_cast<u16>(kCleanseStatusMask) |
                                                    static_cast<u16>(STATUS_KO));
            member->status &= static_cast<u16>(~clear_mask);
            member->hp = member->stats.max_hp;
            member->ap = member->stats.max_ap;
            if (saved != nullptr)
            {
                saved->status &= static_cast<u16>(~clear_mask);
                saved->hp = saved->stats.max_hp;
                saved->ap = saved->stats.max_ap;
            }
        }
        else if (mode == kRecoveryModeRevive)
        {
            member->status &= (u16)(~kCleanseStatusMask);
            if (member->hp == 0)
            {
                member->hp = 1;
                member->status &= (u16)(~STATUS_KO);
            }
            if (saved != nullptr)
            {
                saved->status &= (u16)(~kCleanseStatusMask);
                if (saved->hp == 0)
                {
                    saved->hp = 1;
                    saved->status &= (u16)(~STATUS_KO);
                }
            }
        }
        else if (mode == kRecoveryModeCleanse)
        {
            if (member->hp > 0)
            {
                member->status &= (u16)(~kCleanseStatusMask);
                if (saved != nullptr)
                {
                    saved->status &= (u16)(~kCleanseStatusMask);
                }
            }
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void ApplyBenchExpShare()
{
    int64_t gain;
    unsigned i;
    if (s_options.bench_exp_percent <= 0 || s_last_battle_exp <= 0)
    {
        return;
    }
    gain = (s_last_battle_exp * s_options.bench_exp_percent) / kPercent;
    if (gain <= 0)
    {
        return;
    }
    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* saved = &g_SaveData.characters[i];
        unsigned slot;
        int in_battle = 0;
        if (saved->level == 0 || saved->stats.max_hp == 0 || saved->name[0] == 0)
        {
            continue;
        }
        if (Rewards_LevelLocked((int)i))
        {
            continue;
        }
        for (slot = 0; slot < g_Battle.party_count && slot < BATTLE_PARTY_CHARACTERS_COUNT; ++slot)
        {
            if (g_Game.members[slot].chr.character_id == saved->character_id)
            {
                in_battle = 1;
                break;
            }
        }
        if (in_battle)
        {
            continue;
        }
        if ((int64_t)saved->exp + gain >= kRewardCeiling)
        {
            saved->exp = (u32)kRewardCeiling;
        }
        else
        {
            saved->exp += (u32)gain;
        }
        if (s_level_up_fn != nullptr)
        {
            s_level_up_fn((int)i);
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
static void ApplyFieldStepRegen()
{
    /* Fixed-point 1/10000 per-step accumulators: separate HP and AP curves where AP recovers
     * ~58-60% as fast as HP relative to max, avoiding both floating-point drift and early-game
     * integer-clamp distortion. */

    u32 hp_rate_bp = 0U;
    u32 hp_base_fp = 0U;
    u32 ap_rate_bp = 0U;
    u32 ap_base_fp = 0U;
    unsigned i;
    if (s_options.always_run)
    {
        g_SaveData.auto_run = 1;
    }
    switch (s_options.field_step_regen)
    {
    case kFieldRegenModeLight:
        hp_rate_bp = kFieldRegenLightHpRate;
        hp_base_fp = kFieldRegenLightHpBase;
        ap_rate_bp = kFieldRegenLightApRate;
        ap_base_fp = kFieldRegenLightApBase;
        break;
    case kFieldRegenModeMedium:
        hp_rate_bp = kFieldRegenMediumHpRate;
        hp_base_fp = kFieldRegenMediumHpBase;
        ap_rate_bp = kFieldRegenMediumApRate;
        ap_base_fp = kFieldRegenMediumApBase;
        break;
    case kFieldRegenModeStrong:
        hp_rate_bp = kFieldRegenStrongHpRate;
        hp_base_fp = kFieldRegenStrongHpBase;
        ap_rate_bp = kFieldRegenStrongApRate;
        ap_base_fp = kFieldRegenStrongApBase;
        break;
    default:
        return;
    }
    for (i = 0; i < g_Game.party_size && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        Character* member = &g_Game.members[i].chr;
        Character* saved = FindSavedCharacter(member->character_id);
        if (member->hp == 0 || member->stats.max_hp == 0)
        {
            s_hp_regen_acc[i] = 0U;
            s_ap_regen_acc[i] = 0U;
            continue;
        }
        if (member->hp < member->stats.max_hp)
        {
            const u32 step_fp = ((u32)member->stats.max_hp * hp_rate_bp) + hp_base_fp;
            s_hp_regen_acc[i] += step_fp;
            const u32 add = s_hp_regen_acc[i] / kTurnRegenScale;
            s_hp_regen_acc[i] %= kTurnRegenScale;
            if (add > 0U)
            {
                const u32 next = (u32)member->hp + add;
                member->hp = (u16)(next > member->stats.max_hp ? member->stats.max_hp : next);
            }
        }
        else
        {
            s_hp_regen_acc[i] = 0U;
        }
        if (member->stats.max_ap > 0 && member->ap < member->stats.max_ap)
        {
            const u32 step_fp = ((u32)member->stats.max_ap * ap_rate_bp) + ap_base_fp;
            s_ap_regen_acc[i] += step_fp;
            const u32 add = s_ap_regen_acc[i] / kTurnRegenScale;
            s_ap_regen_acc[i] %= kTurnRegenScale;
            if (add > 0U)
            {
                const u32 next = (u32)member->ap + add;
                member->ap = (u16)(next > member->stats.max_ap ? member->stats.max_ap : next);
            }
        }
        else
        {
            s_ap_regen_acc[i] = 0U;
        }
        if (saved != nullptr)
        {
            saved->hp = member->hp;
            saved->ap = member->ap;
        }
    }
}

static void HandleBattleStartEvent(va_list context)
{
    (void)context;
    ResetStealState();
    memset(s_battle_hp_regen_acc, 0, sizeof(s_battle_hp_regen_acc));
    memset(s_battle_ap_regen_acc, 0, sizeof(s_battle_ap_regen_acc));
    s_last_battle_exp = 0;
    s_current_exp_slot = -1;
    s_active_ability_attacker = -1;
    s_active_ability_id = 0;
}

static void HandleAbilityUseEvent(va_list context)
{
    const int attacker = va_arg(context, int);
    (void)va_arg(context, int);
    const int ability_id = va_arg(context, int);
    if (attacker >= 0 && attacker < BATTLE_PARTY_CHARACTERS_COUNT && ability_id > 0)
    {
        s_active_ability_attacker = attacker;
        s_active_ability_id = ability_id;
    }
    else
    {
        s_active_ability_attacker = -1;
        s_active_ability_id = 0;
    }
}

static void HandleFairyTickEvent(va_list context)
{
    int tick;
    (void)context;
    for (tick = 1; tick < s_options.fairy_speed; ++tick)
    {
        Game_UpdatePostBattleProgress();
    }
}

static void HandleEnemySpawnEvent(va_list context)
{
    (void)va_arg(context, int);
}

static void HandleBattleEndEvent(va_list context)
{
    const int result = va_arg(context, int);
    if (result == kBattleVictory)
    {
        ApplyBenchExpShare();
        ApplyPostBattleRecovery();
    }
    else if (result == kBattleEndToArea)
    {
        ApplyPostBattleRecovery();
    }
    DispatchAutoSort(HOOK_SORT_LIST_ITEMS, -1, 0);
    ResetStealState();
    s_last_battle_exp = 0;
    s_current_exp_slot = -1;
    s_active_ability_attacker = -1;
    s_active_ability_id = 0;
}

static void HandleFieldStepEvent(va_list context)
{
    (void)context;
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
    case HOOK_FAIRY_TICK:
        HandleFairyTickEvent(context);
        break;
    case HOOK_ABILITY_USE:
        HandleAbilityUseEvent(context);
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
    case HOOK_ITEM_GAINED:
    case HOOK_ITEM_REMOVED:
        HandleItemChangedEvent(context);
        break;
    case HOOK_SKILL_LEARNED:
        HandleSkillLearnedEvent(context);
        break;
    case HOOK_MENU_OPEN:
    case HOOK_GAME_LOADED:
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
