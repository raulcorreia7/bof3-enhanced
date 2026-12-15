#include "rewards.h"

#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
#include "engine/game/00/game_00.h"
#include "hooks/mods.h"
#include "menu/save_data.h"

enum
{
    kRewardCeiling = 9999999,
    kVictoryPayoutSteps = 30,
    kBattleRewardCeiling = (UINT16_MAX + 1U) * kVictoryPayoutSteps - 1U,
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
    kBountyLateBattle = 80,
    kBountyMidBattle = 40,
    kBountyLatePercent = 200,
    kBountyMidPercent = 150,
    kBountyEarlyPercent = 100,
    kPercent = 100,
    kHookExpGrant = 135,
    kCleanseStatusMask = STATUS_POISONED | STATUS_BLIND | STATUS_SLEEPING | STATUS_CONFUSED
};

static RewardOptions s_options = {
    .exp_multiplier = 1,
    .zenny_multiplier = 1,
    .drop_rate_multiplier = 1,
    .item_multiplier = 1,
    .encounter_rate_percent = 100,
    .ap_cost_percent = 100,
    .dragon_ap_percent = 100,
    .shop_buy_percent = 100,
    .shop_sell_percent = 100,
    .fairy_speed = 1,
};

static RewardsLevelUpFn s_level_up_fn = 0;
static RewardsLevelUpFn s_level_up_note_fn = 0;
static RewardsAutoSortFn s_auto_sort_fn = 0;
static uint8_t s_steal_misses[kStealEnemySlots] = {0};
static int s_last_steal_slot = -1;
static uint8_t s_learn_attempts[kLearnAbilitySlots] = {0};
static int64_t s_last_battle_exp = 0;
static uint32_t s_step_regen_counter = 0;
static int32_t s_sort_orders[HOOK_SORT_LIST_COUNT];
static uint8_t s_sort_orders_init = 0;
static uint8_t s_sort_orders_dirty = 0;

static void EnsureSortOrdersInit(void)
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
        if (orders != 0 && i < count && orders[i] > HOOK_SORT_ORDER_MANUAL &&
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
    if (s_options.always_sort == 0U || s_auto_sort_fn == 0)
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
    if (s_sort_orders_dirty == 0U || out == 0 || capacity < HOOK_SORT_LIST_COUNT)
    {
        return 0;
    }
    for (i = 0; i < HOOK_SORT_LIST_COUNT; ++i)
    {
        out[i] = s_sort_orders[i];
    }
    if (count_out != 0)
    {
        *count_out = HOOK_SORT_LIST_COUNT;
    }
    s_sort_orders_dirty = 0U;
    return 1;
}

static uint32_t s_runtime_level_lock_override = 0U;
static uint32_t s_runtime_level_lock_value = 0U;

static RewardOptions NormalizeOptions(const RewardOptions* in)
{
    RewardOptions out = *in;
    if (out.exp_multiplier <= 0)
    {
        out.exp_multiplier = 1;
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
    if (out.encounter_rate_percent == 0 && !out.no_random_encounters &&
        in->encounter_rate_percent == 0 && in->ap_cost_percent == 0 && in->shop_buy_percent == 0 &&
        in->shop_sell_percent == 0 && in->fairy_speed == 0)
    {
        /* Zero-initialized legacy tail defaults to vanilla rates. */
        out.encounter_rate_percent = kPercent;
        out.ap_cost_percent = kPercent;
        out.dragon_ap_percent = kPercent;
        out.shop_buy_percent = kPercent;
        out.shop_sell_percent = kPercent;
        out.fairy_speed = 1;
    }
    if (out.fairy_speed < 1)
    {
        out.fairy_speed = 1;
    }
    return out;
}

void Rewards_Configure(const RewardOptions* options)
{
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

void Rewards_ResetRuntime(void)
{
    unsigned i;
    for (i = 0; i < kStealEnemySlots; ++i)
    {
        s_steal_misses[i] = 0;
    }
    s_last_steal_slot = -1;
    for (i = 0; i < kLearnAbilitySlots; ++i)
    {
        s_learn_attempts[i] = 0;
    }
    s_last_battle_exp = 0;
    s_step_regen_counter = 0;
    s_runtime_level_lock_override = 0U;
    s_runtime_level_lock_value = 0U;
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

static int64_t Cap(int64_t value, int64_t ceiling)
{
    return value > ceiling ? ceiling : value;
}

static int64_t Multiply(int64_t value, int32_t multiplier, int64_t ceiling)
{
    if (value <= 0 || multiplier <= 1 || value >= ceiling)
    {
        return value;
    }
    return Cap(value * multiplier, ceiling);
}

static int64_t BountyPercent(void)
{
    if (g_SaveData.battle_count >= kBountyLateBattle)
    {
        return kBountyLatePercent;
    }
    if (g_SaveData.battle_count >= kBountyMidBattle)
    {
        return kBountyMidPercent;
    }
    return kBountyEarlyPercent;
}

static int64_t AddBounty(int64_t value)
{
    if (!s_options.bounty || value <= 0 || value >= kBattleRewardCeiling)
    {
        return value;
    }
    return Cap(value + value * BountyPercent() / kPercent, kBattleRewardCeiling);
}

static int64_t FilterExp(int64_t share, int source)
{
    if (source == SOURCE_BATTLE)
    {
        int64_t final_share;
        if (s_options.shared_training && (int64_t)g_Battle.outcome.reward_exp > share)
        {
            share = g_Battle.outcome.reward_exp;
        }
        final_share = Multiply(AddBounty(share), s_options.exp_multiplier, kBattleRewardCeiling);
        s_last_battle_exp = final_share;
        return final_share;
    }
    return Multiply(share, s_options.exp_multiplier, kRewardCeiling);
}

static int64_t FilterZenny(int64_t zenny, int source)
{
    if (source == SOURCE_BATTLE)
    {
        return Multiply(AddBounty(zenny), s_options.zenny_multiplier, kBattleRewardCeiling);
    }
    return Multiply(zenny, s_options.zenny_multiplier, kRewardCeiling);
}

static int64_t HeldItemCount(int category, int item_id)
{
    const u8 key = (u8)(item_id & 0xFF);
    const u8* keys = g_SaveData.inventory_ids[category];
    const u8* vals = g_SaveData.inventory_counts[category];
    unsigned i;
    if (key == 0)
    {
        return 0;
    }
    for (i = 0; i < INV_SLOTS_PER_CATEGORY; ++i)
    {
        if (keys[i] == key)
        {
            return vals[i];
        }
    }
    return 0;
}

static int64_t FilterItemCount(int64_t count, int category, int item_id)
{
    int64_t scaled;
    int64_t held;
    if (count <= 0 || s_options.item_multiplier <= 1 || category < ITEM_CATEGORY_ITEM ||
        category >= ITEM_CATEGORY_VITAL)
    {
        return count;
    }
    scaled = Multiply(count, s_options.item_multiplier, kItemStackCeiling);
    held = HeldItemCount(category, item_id);
    if (held > 0 && held + count <= kItemStackCeiling && held + scaled > kItemStackCeiling)
    {
        return kItemStackCeiling - held;
    }
    return scaled;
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
    case 1:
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
    case 2:
        return (denom + 1) / 2;
    case 3:
        return 1;
    default:
        return denom;
    }
}

static int64_t FilterStealChance(int64_t threshold, int enemy_slot)
{
    if (threshold <= 0)
    {
        return threshold;
    }
    switch (s_options.steal_rate_mode)
    {
    case 1:
    {
        static const int64_t kStealPityBonus[kStealPitySteps] = {0, 64, 144, 256};
        int64_t bonus = 0;
        if (enemy_slot >= 0 && enemy_slot < kStealEnemySlots)
        {
            const uint8_t misses = s_steal_misses[enemy_slot];
            const unsigned idx = misses < (uint8_t)kStealPitySteps
                                     ? (unsigned)misses
                                     : (unsigned)(kStealPitySteps - 1);
            bonus = kStealPityBonus[idx];
            if (s_steal_misses[enemy_slot] < (uint8_t)(kStealPitySteps - 1))
            {
                s_steal_misses[enemy_slot]++;
            }
            s_last_steal_slot = enemy_slot;
        }
        return Cap(threshold + bonus, kStealCeiling);
    }
    case 2: /* 2x */
        return Cap(threshold * 2, kStealCeiling);
    case 3: /* 3x */
        return Cap(threshold * 3, kStealCeiling);
    case 4: /* guaranteed */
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
        stat < 0 || stat >= 6)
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
        return gain + ((-mod) + 1) / 2;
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
        return scaled < 1 ? 1 : scaled;
    }
}

static int64_t FilterShopSell(int64_t price)
{
    if (price <= 0 || s_options.shop_sell_percent == kPercent)
    {
        return price;
    }
    return Cap((price * s_options.shop_sell_percent) / kPercent, kRewardCeiling);
}

static int64_t FilterFishingTension(int64_t threshold)
{
    if (threshold <= 0)
    {
        return threshold;
    }
    switch (s_options.fishing_tension_mode)
    {
    case 1: /* forgiving (1.5x window) */
        return (threshold * 3 + 1) / 2;
    case 2: /* relaxed (2x window) */
        return threshold * 2;
    case 3: /* no snap */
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

typedef int64_t (*ValueHookHandler)(int64_t value, va_list context);

typedef struct ValueHookEntry
{
    int id;
    ValueHookHandler handler;
} ValueHookEntry;

static int64_t HandleExpHook(int64_t value, va_list context)
{
    return FilterExp(value, va_arg(context, int));
}

static int64_t HandleZennyHook(int64_t value, va_list context)
{
    return FilterZenny(value, va_arg(context, int));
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
        return Multiply(value, s_options.fish_multiplier, kItemStackCeiling);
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
    if (s_level_up_note_fn != 0)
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

static int64_t HandleExpGrantHook(int64_t value, va_list context)
{
    const int slot = CharacterSlotFromId(va_arg(context, int));
    return Rewards_LevelLocked(slot) ? 0 : value;
}

static const ValueHookEntry kValueHooks[] = {
    {HOOK_REWARD_EXP, HandleExpHook},
    {HOOK_REWARD_ZENNY, HandleZennyHook},
    {HOOK_REWARD_ITEM_COUNT, HandleItemCountHook},
    {HOOK_DROP_CHANCE, HandleDropChanceHook},
    {HOOK_ENCOUNTER, HandleEncounterHook},
    {HOOK_LEARN_CHANCE, HandleLearnChanceHook},
    {HOOK_STEAL_CHANCE, HandleStealChanceHook},
    {HOOK_ESCAPE_CHANCE, HandleEscapeChanceHook},
    {HOOK_LEVEL_UP, HandleLevelUpHook},
    {HOOK_MASTER_LEVELS, HandleMasterLevelsHook},
    {HOOK_MASTER_TEACH_AGAIN, HandleMasterTeachAgainHook},
    {HOOK_SKILL_INK_FREE, HandleSkillInkFreeHook},
    {HOOK_AP_COST, HandleApCostHook},
    {HOOK_DRAGON_AP_COST, HandleDragonApCostHook},
    {HOOK_PRICE_BUY, HandleShopBuyHook},
    {HOOK_PRICE_SELL, HandleShopSellHook},
    {HOOK_FISHING_TENSION, HandleFishingTensionHook},
    {HOOK_DESERT_WATER, HandleDesertWaterHook},
    {HOOK_SORT_ORDER, HandleSortOrderHook},
    {kHookExpGrant, HandleExpGrantHook},
};

int64_t Rewards_FilterValue(int id, int64_t value, va_list context)
{
    size_t i;
    for (i = 0; i < sizeof(kValueHooks) / sizeof(kValueHooks[0]); ++i)
    {
        if (kValueHooks[i].id == id)
        {
            return kValueHooks[i].handler(value, context);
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
    return 0;
}

static void ApplyPostBattleRecovery(void)
{
    const int mode = s_options.second_wind ? 3 : s_options.post_battle_recovery;
    unsigned i;
    if (mode <= 0)
    {
        return;
    }
    for (i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        Character* member = &g_Game.members[i].chr;
        Character* saved = FindSavedCharacter(member->character_id);
        if (member->stats.max_hp == 0)
        {
            continue;
        }
        if (mode == 3)
        {
            if (member->hp > 0)
            {
                member->hp = member->stats.max_hp;
                member->ap = member->stats.max_ap;
                if (saved != 0)
                {
                    saved->hp = saved->stats.max_hp;
                    saved->ap = saved->stats.max_ap;
                }
            }
        }
        else if (mode == 2)
        {
            member->status &= (u16)(~kCleanseStatusMask);
            if (member->hp == 0)
            {
                member->hp = 1;
                member->status &= (u16)(~STATUS_KO);
            }
            if (saved != 0)
            {
                saved->status &= (u16)(~kCleanseStatusMask);
                if (saved->hp == 0)
                {
                    saved->hp = 1;
                    saved->status &= (u16)(~STATUS_KO);
                }
            }
        }
        else if (mode == 1)
        {
            if (member->hp > 0)
            {
                member->status &= (u16)(~kCleanseStatusMask);
                if (saved != 0)
                {
                    saved->status &= (u16)(~kCleanseStatusMask);
                }
            }
        }
    }
}

static void ApplyBenchExpShare(void)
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
        if (s_level_up_fn != 0)
        {
            s_level_up_fn((int)i);
        }
    }
}

static void ApplyFieldStepRegen(void)
{
    unsigned interval = 0;
    unsigned percent = 0;
    unsigned i;
    if (s_options.always_run)
    {
        g_SaveData.auto_run = 1;
    }
    switch (s_options.field_step_regen)
    {
    case 1:
        interval = 10;
        percent = 1;
        break;
    case 2:
        interval = 8;
        percent = 2;
        break;
    case 3:
        interval = 5;
        percent = 5;
        break;
    default:
        return;
    }
    s_step_regen_counter++;
    if (s_step_regen_counter < interval)
    {
        return;
    }
    s_step_regen_counter = 0;
    for (i = 0; i < g_Game.party_size && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        Character* member = &g_Game.members[i].chr;
        Character* saved = FindSavedCharacter(member->character_id);
        if (member->hp > 0 && member->stats.max_hp > 0)
        {
            u32 hp_add = (member->stats.max_hp * percent) / kPercent;
            u32 ap_add = (member->stats.max_ap * percent) / kPercent;
            if (hp_add < 1)
            {
                hp_add = 1;
            }
            if (member->stats.max_ap > 0 && ap_add < 1)
            {
                ap_add = 1;
            }
            member->hp =
                (u16)((u32)member->hp + hp_add > member->stats.max_hp ? member->stats.max_hp
                                                                      : (u32)member->hp + hp_add);
            member->ap =
                (u16)((u32)member->ap + ap_add > member->stats.max_ap ? member->stats.max_ap
                                                                      : (u32)member->ap + ap_add);
            if (saved != 0)
            {
                saved->hp = member->hp;
                saved->ap = member->ap;
            }
        }
    }
}

typedef void (*EventHookHandler)(va_list context);

typedef struct EventHookEntry
{
    int id;
    EventHookHandler handler;
} EventHookEntry;

static void HandleBattleStartEvent(va_list context)
{
    (void)context;
    s_last_battle_exp = 0;
}

static void HandleFairyTickEvent(va_list context)
{
    int tick;
    (void)context;
    for (tick = 1; tick < s_options.fairy_speed; ++tick)
    {
        func_801C2018();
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
    DispatchAutoSort(HOOK_SORT_LIST_ITEMS, -1, 0);
    s_last_battle_exp = 0;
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

static const EventHookEntry kEventHooks[] = {
    {HOOK_BATTLE_START, HandleBattleStartEvent},   {HOOK_FAIRY_TICK, HandleFairyTickEvent},
    {HOOK_ENEMY_SPAWN, HandleEnemySpawnEvent},     {HOOK_BATTLE_END, HandleBattleEndEvent},
    {HOOK_FIELD_STEP, HandleFieldStepEvent},       {HOOK_ITEM_GAINED, HandleItemChangedEvent},
    {HOOK_ITEM_REMOVED, HandleItemChangedEvent},   {HOOK_SKILL_LEARNED, HandleSkillLearnedEvent},
    {HOOK_MENU_OPEN, HandleAutoSortAllEvent},      {HOOK_GAME_LOADED, HandleAutoSortAllEvent},
    {HOOK_SORT_SELECTED, HandleSortSelectedEvent},
};

int Rewards_OnEvent(int id, va_list context)
{
    size_t i;
    for (i = 0; i < sizeof(kEventHooks) / sizeof(kEventHooks[0]); ++i)
    {
        if (kEventHooks[i].id == id)
        {
            kEventHooks[i].handler(context);
            break;
        }
    }
    return 0;
}
