#include "game/item.h"
#include "game/state.h"

#include "engine/scaling/formulas.h"
#include "rewards.h"
#include "rewards_internal.h"
#include "sdk/runtime/encounter_tier_overrides.h"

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

#include "battle/records.h"
#include "engine/game/00/game_00.h"
#include "menu/inventory.h"

#include <platform/native/types.h>
}
#include "hooks/mods.h"
#include "menu/save_data.h"

namespace bof3
{

static uint8_t s_steal_misses[kStealEnemySlots] = {0};
static int s_last_steal_slot = -1;
static uint8_t s_drop_misses[kDropEnemyTypes] = {0};
static int s_last_drop_enemy_type = -1;
static uint8_t s_learn_attempts[kLearnAbilitySlots] = {0};
static int32_t s_sort_orders[HOOK_SORT_LIST_COUNT];
static uint8_t s_sort_orders_init = 0;
static uint8_t s_sort_orders_dirty = 0;
static uint32_t s_runtime_level_lock_override = 0U;
static uint32_t s_runtime_level_lock_value = 0U;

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

extern "C" void Rewards_SetSortOrders(const int32_t* orders, size_t count)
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
    DispatchAutoSort(-1, -1, 0);
}

void DispatchAutoSort(int list_id, int character_index, int ability_id)
{
    EnsureSortOrdersInit();
    if (s_options.always_sort == 0U || s_auto_sort_fn == nullptr)
    {
        return;
    }
    s_auto_sort_fn(list_id, character_index, ability_id, s_sort_orders, HOOK_SORT_LIST_COUNT);
}

extern "C" void Rewards_SetAutoSortFn(RewardsAutoSortFn fn)
{
    s_auto_sort_fn = fn;
}

extern "C" int Rewards_PollSortOrders(int32_t* out, size_t capacity, size_t* count_out)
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

void ResetStealState()
{
    unsigned i;
    for (i = 0; i < kStealEnemySlots; ++i)
    {
        s_steal_misses[i] = 0;
    }
    s_last_steal_slot = -1;
}

void ResetEconomyLootRuntime()
{
    ResetStealState();
    memset(s_drop_misses, 0, sizeof(s_drop_misses));
    s_last_drop_enemy_type = -1;
    for (unsigned char& attempt : s_learn_attempts)
    {
        attempt = 0;
    }
    s_runtime_level_lock_override = 0U;
    s_runtime_level_lock_value = 0U;
}

int CharacterSlotFromID(int char_id)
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

extern "C" bool Rewards_LevelLocked(int char_index)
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

extern "C" void Rewards_SetLevelLocked(int char_index, bool locked)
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

extern "C" uint32_t Rewards_LevelLockExpCap(int char_index)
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

extern "C" int Rewards_CharApplyLevelUpsFuncId(void)
{
    return HOOK_FUNC_CHAR_APPLY_LEVEL_UPS;
}

// NOLINTNEXTLINE(readability-non-const-parameter)
extern "C" int Rewards_HandleLevelUpFunc(int id, int32_t* out_ret, va_list args)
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

static int64_t FilterExp(int64_t share, int source)
{
    if (source == SOURCE_BATTLE)
    {
        if (s_options.shared_training && std::cmp_greater(g_Battle.outcome.reward_exp, share))
        {
            share = g_Battle.outcome.reward_exp;
        }
        sc::ScalingPlan plan = sc::ScalingSystem::BuildRewardPlan({
            .kind = sc::RewardKind::ExpShare,
            .value = share,
            .factor = s_options.leveling_speed,
        });
        const int reward_pct =
            std::max(s_battle_difficulty_pct, sc::kPercent) + DirectorMomentumBonusPct();
        if (reward_pct > sc::kPercent && share > 0)
        {
            plan = plan.WithDifficultyBonus(static_cast<double>(reward_pct) /
                                            static_cast<double>(sc::kPercent));
        }
        const int64_t final_share =
            std::min<int64_t>(sc::ScalingSystem::ResolveOnce(plan), sc::kSafeRewardCeiling);
        s_last_battle_exp = final_share;
        return final_share;
    }
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildRewardPlan({
        .kind = sc::RewardKind::ExpShare,
        .value = share,
        .factor = s_options.leveling_speed,
    }));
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
        return sc::EvalLearnDenomPity(denom, attempts);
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
        return sc::EvalLearnDenomSmooth(denom, attempts);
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
    const double mult = runtime::HostScalingConfig().Curve(ActiveScaleCurve()).mechanics_rate_mult;
    if (value <= 0 || mult == 1.0)
    {
        return value;
    }
    return sc::SafeScale(value, mult, 1, ceiling);
}

static int64_t EffectiveLootRateBonusPct() noexcept
{
    const int wt_rate_bonus = sc::EvalWorldTierProfile(EffectiveWorldTier(), 1, sc::kMaxLevelRetail,
                                                       &runtime::HostScalingConfig())
                                  .rate_bonus_pct;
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
    const double mech_mult =
        runtime::HostScalingConfig().Curve(ActiveScaleCurve()).mechanics_rate_mult;
    if (filtered > 1 && (total_bonus > 0 || mech_mult != 1.0))
    {
        const double combined_pct = static_cast<double>(sc::kPercent + total_bonus) * mech_mult;
        filtered =
            sc::ApplyLearnRatePercent(filtered, static_cast<int32_t>(std::llround(combined_pct)));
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

static int64_t ApplyStealRollSmoothing(int64_t threshold, int enemy_slot)
{
    const bool lucky = s_options.rng_mode == kRngModeLucky;
    const int64_t base = lucky ? (((threshold * 3) + 1) / 2) : threshold;
    if (enemy_slot < 0 || enemy_slot >= kStealEnemySlots)
    {
        return std::min<int64_t>(base, sc::kStealCeiling);
    }
    const int64_t step = lucky ? kStealLuckyStep : kStealSmoothStep;
    const int64_t bonus = static_cast<int64_t>(s_steal_misses[enemy_slot]) * step;
    if (s_steal_misses[enemy_slot] < (uint8_t)kStealSmoothMissCap)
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
            result = ApplyStealRollSmoothing(threshold, enemy_slot);
        }
        break;
    }
    const int64_t total_bonus = EffectiveLootRateBonusPct();
    const double mech_mult =
        runtime::HostScalingConfig().Curve(ActiveScaleCurve()).mechanics_rate_mult;
    const sc::ScalingPlan plan =
        sc::ScalingPlan{
            .base_value = result,
            .outcome = sc::OutcomeKind::Reward,
            .is_party = true,
            .min_floor = 0,
            .max_ceiling = sc::kStealCeiling,
        }
            .WithStatAxis(static_cast<double>(s_options.steal_rate_percent) /
                          static_cast<double>(sc::kPercent))
            .WithDifficultyBonus(total_bonus > 0 ? static_cast<double>(sc::kPercent + total_bonus) /
                                                       static_cast<double>(sc::kPercent)
                                                 : 1.0)
            .WithBaseTier(mech_mult);
    return sc::ScalingSystem::ResolveOnce(plan);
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
            result = std::clamp<int64_t>(std::max<int64_t>(roll, kEscapeSmoothFloor) +
                                             (extra_attempts * kEscapeSmoothStep),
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

static int64_t ApplyDropRollSmoothing(int64_t scaled, int enemy_type)
{
    const bool lucky = s_options.rng_mode == kRngModeLucky;
    const int64_t base = lucky ? (((scaled * 5) + 2) / 4) : scaled;
    if (enemy_type < 0 || enemy_type >= kDropEnemyTypes)
    {
        return std::min<int64_t>(base, sc::kChanceCeiling);
    }
    const int64_t step = lucky ? kDropLuckyStep : kDropSmoothStep;
    const auto miss_cap = static_cast<uint8_t>(lucky ? kDropLuckyMissCap : kDropSmoothMissCap);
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
        scaled = ApplyDropRollSmoothing(scaled, enemy_type);
    }
    const int64_t total_bonus = EffectiveLootRateBonusPct();
    const double mech_mult =
        runtime::HostScalingConfig().Curve(ActiveScaleCurve()).mechanics_rate_mult;
    const sc::ScalingPlan plan =
        sc::ScalingPlan{
            .base_value = scaled,
            .outcome = sc::OutcomeKind::Reward,
            .is_party = true,
            .min_floor = 0,
            .max_ceiling = sc::kChanceCeiling,
        }
            .WithDifficultyBonus(total_bonus > 0 ? static_cast<double>(sc::kPercent + total_bonus) /
                                                       static_cast<double>(sc::kPercent)
                                                 : 1.0)
            .WithBaseTier(mech_mult);
    return sc::ScalingSystem::ResolveOnce(plan);
}

static int64_t ApplyMasterPenaltyMode(int64_t gain, int char_id, int stat)
{
    if (s_options.master_penalty_mode <= 0 || char_id < 0 || char_id >= CHAR_INDEX_COUNT ||
        stat < 0 || stat >= kCharacterStatCount)
    {
        return gain;
    }
    const s8 mod = g_SaveData.characters[char_id].level_up_modifiers[stat];
    if (mod >= 0)
    {
        return gain;
    }
    constexpr int32_t kMasterPenaltyFloorMode = 3;
    if (s_options.master_penalty_mode == 1)
    {
        /* Half negative master penalties. */
        return gain + (((-mod) + 1) / 2);
    }
    if (s_options.master_penalty_mode == kMasterPenaltyFloorMode)
    {
        /* Keep negative master modifiers, guaranteeing at least 1 growth. */
        return gain < 1 ? 1 : gain;
    }
    /* Remove negative master penalties while keeping positive bonuses. */
    return gain - mod;
}

static int64_t FilterLevelUp(int64_t gain, int char_id, int stat)
{
    int64_t adjusted = ApplyMasterPenaltyMode(gain, char_id, stat);
    const sc::ScaleCurve curve = ActiveScaleCurve();
    if (curve != sc::ScaleCurve::Off || EffectiveWorldTier() > sc::kWorldTierNeutral)
    {
        adjusted = sc::ScalePlayerLevelUpGain(adjusted, curve, EffectiveWorldTier(),
                                              &runtime::HostScalingConfig());
    }
    return adjusted;
}

extern "C" int64_t Rewards_MasterLevels(int64_t required)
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

int64_t HandleExpHook(int64_t value, va_list context)
{
    return FilterExp(value, va_arg(context, int));
}

int64_t HandleZennyHook(int64_t value, va_list context)
{
    const int source = va_arg(context, int);
    if (source == SOURCE_CASINO && s_casino_payout_scaled)
    {
        s_casino_payout_scaled = false;
        return value;
    }
    sc::ScalingPlan plan = sc::ScalingSystem::BuildRewardPlan({
        .kind = sc::RewardKind::ZennyPayout,
        .value = value,
        .factor = s_options.zenny_multiplier,
    });
    const int reward_pct =
        std::max(s_battle_difficulty_pct, sc::kPercent) + DirectorMomentumBonusPct();
    if (source == SOURCE_BATTLE && reward_pct > sc::kPercent && value > 0)
    {
        plan = plan.WithDifficultyBonus(static_cast<double>(reward_pct) /
                                        static_cast<double>(sc::kPercent));
    }
    return std::min<int64_t>(sc::ScalingSystem::ResolveOnce(plan), sc::kSafeRewardCeiling);
}

int64_t HandleItemCountHook(int64_t value, va_list context)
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

int64_t HandleDropChanceHook(int64_t value, va_list context)
{
    const int enemy_type = va_arg(context, int);
    return FilterDropChance(value, enemy_type);
}

int64_t HandleEncounterHook(int64_t value, va_list context)
{
    (void)context;
    return FilterEncounter(value);
}

int64_t HandleLearnChanceHook(int64_t value, va_list context)
{
    (void)va_arg(context, int);
    return FilterLearnChance(value, va_arg(context, int));
}

int64_t HandleStealChanceHook(int64_t value, va_list context)
{
    return FilterStealChance(value, va_arg(context, int));
}

int64_t HandleEscapeChanceHook(int64_t value, va_list context)
{
    const int attempts = va_arg(context, int);
    return FilterEscapeChance(value, attempts);
}

int64_t HandleLevelUpHook(int64_t value, va_list context)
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

int64_t HandleMasterLevelsHook(int64_t value, va_list context)
{
    (void)context;
    return Rewards_MasterLevels(value);
}

int64_t HandleMasterTeachAgainHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.master_learn_all != 0U ? 1 : value;
}

int64_t HandleSkillInkFreeHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.free_skill_notes != 0U ? 1 : value;
}

int64_t HandleApCostHook(int64_t value, va_list context)
{
    (void)context;
    const sc::ScalingConfig& cfg = runtime::HostScalingConfig();
    const double wt_ap =
        sc::EvalWorldTierProfile(EffectiveWorldTier(), 1, sc::kMaxLevelRetail, &cfg)
            .party_ap_cost_mult;
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::ApCost,
        .value = value,
        .percent = s_options.ap_cost_percent,
        .curve_mult = cfg.Curve(ActiveScaleCurve()).ap_cost_mult * wt_ap,
    });
}

int64_t HandleDragonApCostHook(int64_t value, va_list context)
{
    const sc::ScalingConfig& cfg = runtime::HostScalingConfig();
    const double wt_ap =
        sc::EvalWorldTierProfile(EffectiveWorldTier(), 1, sc::kMaxLevelRetail, &cfg)
            .party_ap_cost_mult;
    const int64_t upkeep = sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::DragonApCost,
        .value = value,
        .percent = s_options.dragon_ap_percent,
        .curve_mult = cfg.Curve(ActiveScaleCurve()).dragon_ap_mult * wt_ap,
    });
    if (g_GameMode != GAME_MODE_BATTLE || s_options.battle_regen_percent == 0)
    {
        return upkeep;
    }
    const int slot = va_arg(context, int);
    return ResolveDragonTurnApCost(slot, upkeep);
}

int64_t HandleShopBuyHook(int64_t value, va_list context)
{
    (void)context;
    return FilterShopBuy(value);
}

int64_t HandleShopSellHook(int64_t value, va_list context)
{
    (void)context;
    return FilterShopSell(value);
}

int64_t HandleEquipRegenHook(int64_t value, va_list context)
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
        .config = &runtime::HostScalingConfig(),
    });
}

int64_t HandleFloorDamageHook(int64_t value, va_list context)
{
    const int character_id = va_arg(context, int);
    const int64_t max_hp = FindPartyMaxHpByCharId(character_id);
    const bool active = s_options.monster_level_scaling > sc::kAreaScalingOff ||
                        EffectiveWorldTier() != sc::kWorldTierNeutral;
    if (value <= 0 || !active || max_hp <= sc::kFloorDamageRefHp)
    {
        return value;
    }
    const double pool_mult =
        std::sqrt(static_cast<double>(max_hp) / static_cast<double>(sc::kFloorDamageRefHp));
    const double party_mult =
        static_cast<double>(sc::ApplyPartyDrainEdge(sc::kPercent, true, sc::kPercent)) /
        static_cast<double>(sc::kPercent);
    const sc::ScalingPlan plan =
        sc::ScalingPlan{
            .base_value = value,
            .outcome = sc::OutcomeKind::Hazard,
            .is_party = true,
            .min_floor = 1,
            .max_ceiling = sc::kFloorDamageMax,
        }
            .WithBaseTier(pool_mult)
            .WithCurveEdge(party_mult);
    return sc::ScalingSystem::ResolveOnce(plan);
}

int64_t HandleInnCostHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleEconomyPrice({
        .kind = sc::EconomyKind::InnCost,
        .value = value,
        .percent = s_options.shop_buy_percent,
    });
}

int64_t HandleCasinoPayoutHook(int64_t value, va_list context)
{
    (void)context;
    s_casino_payout_scaled = true;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::CasinoPayout,
        .value = value,
        .factor = s_options.zenny_multiplier,
    });
}

int64_t HandleFairyBuildPowerHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::FairyBuildPower,
        .value = value,
        .factor = s_options.fairy_speed,
    });
}

int64_t HandleFishingBiteChanceHook(int64_t value, va_list context)
{
    (void)context;
    return sc::ScaleAdventureRate({
        .kind = sc::AdventureKind::FishingBiteChance,
        .value = value,
        .factor = s_options.fish_multiplier,
    });
}

int64_t HandleFishingTensionHook(int64_t value, va_list context)
{
    (void)context;
    return FilterFishingTension(value);
}

int64_t HandleDesertWaterHook(int64_t value, va_list context)
{
    (void)context;
    return FilterDesertWater(value);
}

int64_t HandleSortOrderHook(int64_t value, va_list context)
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

int64_t HandleExpRecipientHook(int64_t value, va_list context)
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

int64_t HandleLimitExpHook(int64_t value, va_list context)
{
    (void)context;
    if (s_current_exp_slot >= 0 && Rewards_LevelLocked(s_current_exp_slot))
    {
        const auto cap = (int64_t)Rewards_LevelLockExpCap(s_current_exp_slot);
        return cap < value ? cap : value;
    }
    return value;
}

int64_t HandleFishingLureKeepHook(int64_t value, va_list context)
{
    (void)context;
    return s_options.keep_fishing_lure != 0U ? 1 : value;
}

void HandleFairyTickEvent(va_list context)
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

void HandleItemChangedEvent(va_list context)
{
    const int category = va_arg(context, int);
    if (category >= ITEM_CATEGORY_ITEM && category <= ITEM_CATEGORY_ACCESSORY)
    {
        DispatchAutoSort(category, -1, 0);
    }
}

void HandleSkillLearnedEvent(va_list context)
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

void HandleAutoSortAllEvent(va_list context)
{
    (void)context;
    DispatchAutoSort(-1, -1, 0);
}

void HandleSortSelectedEvent(va_list context)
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

} // namespace bof3
