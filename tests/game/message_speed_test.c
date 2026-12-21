#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
#include "engine/input/pad/pad.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "slus/data.h"
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif

#include "../../src/game/cheats/rewards.h"
#include "../../src/game/cheats/victory.h"
#include "hooks/mods.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

void Bof3ApplyMessageSpeed(int multiplier);
void Bof3CheatsReset(void);

BattleState g_Battle;
EnemyBattler g_BattleEnemyBattlers[8];
u8 g_BattleDropChances[8];
s16 g_EncounterSteps;
GameState g_Game;
GameAreaState g_GameArea;
SaveData g_SaveData;
ScrollActor g_ScrollActor;
MessageState g_UIMessageState;
MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];
PadState g_PadStates[INPUT_PORT_COUNT];
u16 g_InputMasks[INPUT_SLOT_COUNT];

enum
{
    kRun = 0,
    kTick = 1,
    kPage = 3,
    kChoiceTimer = 4,
    kChoice = 5,
    kDraw = 2
};

static int s_script_calls;
static u8 s_next_state;
static u8 s_script;

void UI_MessageRunScript(void)
{
    ++s_script_calls;
    g_UIMessageState.state = s_next_state;
}

static int s_fairy_ticks;

void Game_UpdatePostBattleProgress(void)
{
    ++s_fairy_ticks;
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                     \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int TestVictory(void)
{
    Bof3Victory win = {0};
    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    g_Battle.outcome.reward_exp = 15;
    Bof3CheatSetRewards(1, 1);
    CHECK(g_Battle.outcome.reward_exp == 15);
    CHECK(!Bof3CheatReadVictory(&win));
    g_Battle.outcome.result = BATTLE_RESULT_VICTORY;
    g_Battle.encounter = 7;
    g_Battle.turn_count = 7;
    g_Battle.round = 3;
    g_Battle.party_count = 3;
    g_GameArea.area_id = 42;
    g_SaveData.battle_count = 12;
    g_Game.members[0].chr.hp = 5;
    g_Game.members[0].chr.stats.max_hp = 10;
    g_Game.members[1].chr.hp = 6;
    g_Game.members[1].chr.stats.max_hp = 10;
    g_Game.members[2].chr.hp = 0;
    g_Game.members[2].chr.stats.max_hp = 10;
    CHECK(Bof3CheatReadVictory(0) && Bof3CheatReadVictory(&win));
    CHECK(win.area == 42 && win.encounter == 7 && win.turns == 3 && win.battle_count == 12);
    CHECK(win.wounded == 1 && win.fallen == 1);
    Bof3CheatSetRewards(99, 75);
    CHECK(g_Battle.outcome.reward_exp == 99 && g_Battle.outcome.reward_zenny == 75);
    CHECK(g_Game.members[0].chr.hp == 5 && g_Game.members[2].chr.hp == 0);
    return 0;
}

static int64_t Filter(int id, int64_t value, ...)
{
    va_list context;
    va_start(context, value);
    const int64_t result = Rewards_FilterValue(id, value, context);
    va_end(context);
    return result;
}

static int Event(int id, ...)
{
    va_list context;
    va_start(context, id);
    const int result = Rewards_OnEvent(id, context);
    va_end(context);
    return result;
}

static int TestRewards(void)
{
    RewardOptions options = {
        .zenny_multiplier = 1, .drop_rate_multiplier = 1, .item_multiplier = 1};
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_BATTLE) == 10);
    CHECK(Filter(HOOK_DROP_CHANCE, 3, 0, 0) == 3);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 1);

    options.leveling_speed = 200;
    options.zenny_multiplier = 3;
    options.drop_rate_multiplier = 100;
    options.item_multiplier = 5;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_CHEST) == 20);
    CHECK(Filter(HOOK_REWARD_ZENNY, 10, SOURCE_EVENT) == 30);
    CHECK(Filter(HOOK_REWARD_ZENNY, 9999990, SOURCE_EVENT) == 9999999);
    CHECK(Filter(HOOK_REWARD_ZENNY, 1000000, SOURCE_BATTLE) == 3000000);
    CHECK(Filter(HOOK_REWARD_ZENNY, 5000000, SOURCE_BATTLE) == 9999999);
    CHECK(Filter(HOOK_REWARD_EXP, 5000000, SOURCE_BATTLE) == 9999999);
    CHECK(Filter(HOOK_DROP_CHANCE, 7, 0, 0) == 255);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 5);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 2, SOURCE_BATTLE, ITEM_CATEGORY_WEAPON, 7) == 10);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ARMOR, 4) == 5);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 3, SOURCE_EVENT, ITEM_CATEGORY_ACCESSORY, 9) == 15);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_SEARCH, ITEM_CATEGORY_ITEM, 3) == 5);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 3) == 5);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_EVENT, ITEM_CATEGORY_VITAL, 2) == 1);

    options.item_multiplier = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 99);
    g_SaveData.inventory_ids[ITEM_CATEGORY_ITEM][0] = 3;
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 95;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 4);
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 99;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 99);
    g_SaveData.inventory_ids[ITEM_CATEGORY_ITEM][0] = 0;
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 0;

    options = (RewardOptions){.zenny_multiplier = 1,
                              .drop_rate_multiplier = 1,
                              .item_multiplier = 1,
                              .shared_training = 1,
                              .keep_fishing_lure = 1};
    Rewards_Configure(&options);
    g_SaveData.battle_count = 0;
    g_Battle.outcome.reward_exp = 30;
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_BATTLE) == 30);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_EVENT) == 10);
    CHECK(Filter(HOOK_FISHING_LURE_KEEP, 0, 0) == 1);
    options.keep_fishing_lure = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_FISHING_LURE_KEEP, 0, 0) == 0);

    options = (RewardOptions){
        .zenny_multiplier = 1, .drop_rate_multiplier = 1, .item_multiplier = 1, .second_wind = 1};
    Rewards_Configure(&options);
    g_Battle.party_count = 3;
    for (int i = 0; i < 3; ++i)
    {
        g_Game.members[i].chr.character_id = (u8)(i + 1);
        g_Game.members[i].chr.stats.max_hp = 100;
        g_Game.members[i].chr.stats.max_ap = 20;
        g_Game.members[i].chr.ap = 1;
        g_SaveData.characters[i].character_id = (u8)(i + 1);
        g_SaveData.characters[i].stats.max_hp = 100;
        g_SaveData.characters[i].stats.max_ap = 20;
        g_SaveData.characters[i].hp = 5;
    }
    g_Game.members[0].chr.hp = 5;
    g_Game.members[1].chr.hp = 50;
    g_Game.members[2].chr.hp = 0;
    CHECK(Event(HOOK_BATTLE_END, 2) == 0 && g_Game.members[0].chr.hp == 5);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 100 && g_Game.members[0].chr.ap == 20);
    CHECK(g_Game.members[1].chr.hp == 100 && g_Game.members[2].chr.hp == 100);
    CHECK(g_SaveData.characters[0].hp == 100 && g_SaveData.characters[2].hp == 100);

    options =
        (RewardOptions){.zenny_multiplier = 1, .drop_rate_multiplier = 1, .item_multiplier = 1};
    Rewards_Configure(&options);
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 0);
    options.fairy_speed = 3;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 2);
    options.fairy_speed = 0;
    options.desert_water_mode = 1;
    Rewards_Configure(&options);
    for (u16 clock = 0; clock < 2; ++clock)
    {
        g_SaveData.desert.clock = clock;
        CHECK(Filter(HOOK_DESERT_WATER, 3) == 1 + clock &&
              Filter(HOOK_DESERT_WATER, 3) == 1 + clock);
        CHECK(Filter(HOOK_DESERT_WATER, 1) == clock);
    }
    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_DESERT_WATER, 1) == 1);
    options.desert_water_mode = 0;
    Rewards_Configure(&options);

    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 48);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 48);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 10) == 36);

    options.learn_rate_mode = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 48);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 24);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 12);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 6);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 3);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);

    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 36);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 18);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 9);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 4);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 2);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);

    CHECK(Event(HOOK_SKILL_LEARNED, 0, 10) == 0);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 48);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);

    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 36);

    options.learn_rate_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 24);
    options.learn_rate_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);
    options.learn_rate_mode = 0;
    Rewards_Configure(&options);
    return 0;
}

static int TestLevelLock(void)
{
    RewardOptions options = {
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .encounter_rate_percent = 100,
        .bench_exp_percent = 50,
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
        .level_lock = (1U << CHAR_INDEX_RYU) | (1U << CHAR_INDEX_WHELP),
    };
    Rewards_ResetRuntime();
    Rewards_Configure(&options);
    CHECK(Rewards_LevelLocked(CHAR_INDEX_RYU));
    CHECK(!Rewards_LevelLocked(CHAR_INDEX_NINA));
    CHECK(Rewards_LevelLocked(CHAR_INDEX_WHELP));
    CHECK(!Rewards_LevelLocked(-1) && !Rewards_LevelLocked(CHAR_INDEX_COUNT));

    memset(&g_Game, 0, sizeof(g_Game));
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_YOUNG;
    g_Game.members[1].chr.character_id = CHAR_ID_NINA_ADULT;
    g_Game.members[2].chr.character_id = CHAR_ID_WHELP;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 1) == 1);
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 2) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);

    Rewards_SetLevelLocked(CHAR_INDEX_NINA, true);
    Rewards_SetLevelLocked(CHAR_INDEX_RYU, false);
    Rewards_Configure(&options);
    CHECK(Rewards_LevelLocked(CHAR_INDEX_NINA));
    CHECK(!Rewards_LevelLocked(CHAR_INDEX_RYU));
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_YOUNG;
    g_Game.members[1].chr.character_id = CHAR_ID_NINA_YOUNG;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 1);
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 1) == 0);

    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    g_Battle.party_count = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_RYU].character_id = CHAR_ID_RYU_YOUNG;
    g_SaveData.characters[CHAR_INDEX_RYU].level = 5;
    g_SaveData.characters[CHAR_INDEX_RYU].stats.max_hp = 50;
    g_SaveData.characters[CHAR_INDEX_RYU].name[0] = 'R';
    g_SaveData.characters[CHAR_INDEX_NINA].character_id = CHAR_ID_NINA_YOUNG;
    g_SaveData.characters[CHAR_INDEX_NINA].level = 5;
    g_SaveData.characters[CHAR_INDEX_NINA].stats.max_hp = 40;
    g_SaveData.characters[CHAR_INDEX_NINA].name[0] = 'N';
    g_SaveData.characters[CHAR_INDEX_GARR].character_id = CHAR_ID_GARR;
    g_SaveData.characters[CHAR_INDEX_GARR].level = 5;
    g_SaveData.characters[CHAR_INDEX_GARR].stats.max_hp = 60;
    g_SaveData.characters[CHAR_INDEX_GARR].name[0] = 'G';

    CHECK(Filter(HOOK_REWARD_EXP, 200, SOURCE_BATTLE) == 200);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_SaveData.characters[CHAR_INDEX_NINA].exp == 0);
    CHECK(g_SaveData.characters[CHAR_INDEX_GARR].exp == 100);

    Rewards_ResetRuntime();
    CHECK(Rewards_LevelLocked(CHAR_INDEX_RYU));
    CHECK(!Rewards_LevelLocked(CHAR_INDEX_NINA));
    options.level_lock = 0U;
    options.bench_exp_percent = 0;
    Rewards_Configure(&options);
    return 0;
}

static int TestStealPityFishAndSkillNotes(void)
{
    RewardOptions options = {
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 5,
        .fish_multiplier = 4,
        .encounter_rate_percent = 100,
        .steal_rate_mode = 1,
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
        .free_skill_notes = 1U,
    };
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    Rewards_ResetRuntime();
    Rewards_Configure(&options);

    // Zero rate or empty steal item must never advance pity
    CHECK(Filter(HOOK_STEAL_CHANCE, 0, 0) == 0);
    g_BattleEnemyBattlers[2].drops[0].rate = 3;
    g_BattleEnemyBattlers[2].drops[0].item = 0;
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 2) == 0);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 2) == 0);

    // Out-of-bounds enemy_slot safely returns base threshold
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, -1) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 8) == 16);

    // Pity ramp within one battle, reset on steal success
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 80);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 160);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 256);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 1) == 5);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 80);

    // Battle end & battle start reset steal pity cleanly across encounters
    CHECK(Event(HOOK_BATTLE_END, 0) == 0);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 80);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 16);

    // Stealing with item_multiplier=5 near 99 stack cap clamps so Item_Add succeeds up to 99
    g_SaveData.inventory_ids[ITEM_CATEGORY_ITEM][0] = 7;
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 95;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 7) == 4);
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 96;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 7) == 3);
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 98;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 7) == 1);
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 99;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 7) == 5);

    // Fishing multiplier clamps near 99 too
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 97;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 7) == 2);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 4);
    CHECK(Filter(HOOK_SKILL_INK_FREE, 0) == 1);
    options.free_skill_notes = 0U;
    options.fish_multiplier = 1;
    options.item_multiplier = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_SKILL_INK_FREE, 0) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 1);
    return 0;
}

static uint32_t TestNextLevelExp(int char_index)
{
    if (char_index < 0 || char_index >= CHAR_INDEX_COUNT)
    {
        return 0U;
    }
    return (uint32_t)(1000 + (char_index * 100));
}

static uint32_t TestMaxLevelExp(int char_index)
{
    (void)char_index;
    return 0U;
}

static int TestAbilityIsMagic(int ability_id)
{
    return ability_id == 42 ? 1 : 0;
}

static int CallLevelUpFunc(int id, ...)
{
    int32_t out_ret = 0;
    va_list args;
    va_start(args, id);
    const int intercepted = Rewards_HandleLevelUpFunc(id, &out_ret, args);
    va_end(args);
    return intercepted;
}

static int TestPerCharLevelLockAndQolHooks(void)
{
    RewardOptions options = {
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .encounter_rate_percent = 100,
        .bench_exp_percent = 50,
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
    };
    Rewards_ResetRuntime();
    Rewards_SetNextLevelExpFn(&TestNextLevelExp);
    Rewards_SetAbilityMagicFn(&TestAbilityIsMagic);

    // Per-character Level-Up Lock holds EXP at next_level - 1 across Ryu..Peco (indices 0..6)
    const int kPlayableIds[7] = {
        CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT, CHAR_ID_GARR, CHAR_ID_TEEPO,
        CHAR_ID_REI,       CHAR_ID_MOMO,       CHAR_ID_PECO,
    };
    const int kLevelUpFuncId = Rewards_CharApplyLevelUpsFuncId();
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    for (int i = 0; i < 7; ++i)
    {
        g_SaveData.characters[i].character_id = (u8)kPlayableIds[i];
        g_SaveData.characters[i].level = 5;
        g_SaveData.characters[i].exp = 500;
        g_SaveData.characters[i].stats.max_hp = 80;
        g_SaveData.characters[i].name[0] = (u8)('A' + i);
    }
    for (int i = 0; i < 7; ++i)
    {
        options.level_lock = (uint32_t)(1U << (unsigned)i);
        Rewards_Configure(&options);
        CHECK(Rewards_LevelLocked(i));
        CHECK(Rewards_LevelLockExpCap(i) == TestNextLevelExp(i) - 1U);
        g_Game.members[0].chr.character_id = (u8)kPlayableIds[i];
        CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);
        CHECK(Filter(HOOK_LIMIT_EXP, 9999999) == (int64_t)(TestNextLevelExp(i) - 1U));
        CHECK(CallLevelUpFunc(kLevelUpFuncId, i) == 1);
        const int unlocked = (i + 1) % 7;
        g_Game.members[0].chr.character_id = (u8)kPlayableIds[unlocked];
        CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 1);
        CHECK(Filter(HOOK_LIMIT_EXP, 9999999) == 9999999);
        CHECK(CallLevelUpFunc(kLevelUpFuncId, unlocked) == 0);
    }

    // Max-level characters have no next level: lock must not cap their EXP to zero.
    Rewards_SetNextLevelExpFn(&TestMaxLevelExp);
    options.level_lock = (1U << CHAR_INDEX_RYU);
    Rewards_Configure(&options);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);
    CHECK(Rewards_LevelLockExpCap(CHAR_INDEX_RYU) == 9999999U);
    CHECK(Filter(HOOK_LIMIT_EXP, 5000000) == 5000000);
    CHECK(Filter(HOOK_LIMIT_EXP, 10000000) == 9999999);
    Rewards_SetNextLevelExpFn(&TestNextLevelExp);

    // Bench EXP gives 0 EXP to locked bench character while unlocked gains full bench EXP
    options.level_lock = (1U << CHAR_INDEX_NINA);
    options.bench_exp_percent = 100;
    Rewards_Configure(&options);
    g_Battle.party_count = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[CHAR_INDEX_NINA].exp = 900;
    g_SaveData.characters[CHAR_INDEX_GARR].exp = 900;
    CHECK(Filter(HOOK_REWARD_EXP, 500, SOURCE_BATTLE) == 500);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_SaveData.characters[CHAR_INDEX_NINA].exp == 900U);
    CHECK(g_SaveData.characters[CHAR_INDEX_GARR].exp == 1400U);

    // Encounter rate multiplier: 0x / 0.5x / 1x / 2x (filters step threshold inversely)
    options.level_lock = 0U;
    options.bench_exp_percent = 0;
    options.encounter_rate_percent = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENCOUNTER, 40) == 0x7FFFFFFF);
    options.encounter_rate_percent = 50;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENCOUNTER, 40) == 80);
    options.encounter_rate_percent = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENCOUNTER, 40) == 40);
    options.encounter_rate_percent = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENCOUNTER, 40) == 20);
    options.encounter_rate_percent = 100;

    // Late-game magic INT scaling boost
    memset(&g_Game, 0, sizeof(g_Game));
    g_Game.members[0].chr.stats.intelligence = 200;
    options.magic_int_boost = 0U;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) == 1000);

    options.magic_int_boost = 1U;
    Rewards_Configure(&options);
    // Player offensive magic on enemy: extra_pct = (200*200)/200 = 200% -> 3x damage
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) == 3000);
    // Physical ability ignored
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) == 1000);
    // Enemy caster ignored
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 0) == 1000);
    // Healing (negative hp_change) ignored
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, -500, 3) == -500);
    // Clamped at 32767
    g_Game.members[0].chr.stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 9000, 3) == 32767);

    // Fairy Village speed 5x -> 4 additional ticks per battle
    s_fairy_ticks = 0;
    options.magic_int_boost = 0U;
    options.fairy_speed = 5;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 4);

    // Shop Buy & Sell price percentages: 25%..300% (cheaper or pricier, min 1)
    options.fairy_speed = 1;
    options.shop_buy_percent = 25;
    options.shop_sell_percent = 25;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 50);
    CHECK(Filter(HOOK_PRICE_BUY, 1) == 1);
    CHECK(Filter(HOOK_PRICE_SELL, 200) == 50);
    CHECK(Filter(HOOK_PRICE_SELL, 1) == 1);

    // No arbitrage: sell multiplier cannot exceed buy multiplier.
    options.shop_buy_percent = 25;
    options.shop_sell_percent = 300;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 50);
    CHECK(Filter(HOOK_PRICE_SELL, 200) == 50);

    options.shop_buy_percent = 100;
    options.shop_sell_percent = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 200);
    CHECK(Filter(HOOK_PRICE_SELL, 200) == 200);

    options.shop_buy_percent = 300;
    options.shop_sell_percent = 300;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 600);
    CHECK(Filter(HOOK_PRICE_SELL, 200) == 600);

    options.shop_buy_percent = 100;
    options.shop_sell_percent = 100;
    Rewards_Configure(&options);
    Rewards_SetNextLevelExpFn(NULL);
    Rewards_SetAbilityMagicFn(NULL);
    return 0;
}

static int s_auto_sort_calls;

static void TestAutoSortCallback(int list_id, int character_index, int ability_id,
                                 const int32_t* orders, size_t count)
{
    (void)list_id;
    (void)character_index;
    (void)ability_id;
    (void)orders;
    (void)count;
    ++s_auto_sort_calls;
}

static int TestAllRemainingHooks(void)
{
    RewardOptions options = {
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .encounter_rate_percent = 100,
        .ap_cost_percent = 50,
        .dragon_ap_percent = 25,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
        .escape_rate_mode = 1,
        .master_penalty_mode = 1,
        .master_level_mode = 1,
        .master_learn_all = 1U,
        .fishing_tension_mode = 1,
        .post_battle_recovery = 2,
        .field_step_regen = 3,
        .always_run = 1U,
        .always_sort = 1U,
    };
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    Rewards_ResetRuntime();
    Rewards_Configure(&options);

    // Escape chance: 2x & guaranteed
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16) == 32);
    options.escape_rate_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16) == 64);

    // Master penalties (half / none) & master lessons (half / 1) & teach again
    g_SaveData.characters[CHAR_INDEX_RYU].level_up_modifiers[0] = -4;
    CHECK(Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 12);
    options.master_penalty_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 14);
    CHECK(Filter(HOOK_MASTER_LEVELS, 5) == 3);
    options.master_level_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_MASTER_LEVELS, 5) == 1);
    CHECK(Filter(HOOK_MASTER_TEACH_AGAIN, 0) == 1);

    // AP & Dragon AP cost scaling, including positive-cost floor
    CHECK(Filter(HOOK_AP_COST, 20) == 10);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 20) == 5);
    CHECK(Filter(HOOK_AP_COST, 1) == 1);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 1) == 1);

    // Fishing tension modes: forgiving / relaxed / no snap
    CHECK(Filter(HOOK_FISHING_TENSION, 100) == 150);
    options.fishing_tension_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_FISHING_TENSION, 100) == 200);
    options.fishing_tension_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_FISHING_TENSION, 100) == 0x7FFFFFFF);

    // Post-battle recovery mode 2 (Cleanse + Revive at 1 HP) & mode 3 (Full Heal + Cleanse +
    // Revive)
    g_Battle.party_count = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 100;
    g_Game.members[0].chr.stats.max_ap = 40;
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.ap = 0;
    g_Game.members[0].chr.status = STATUS_KO | STATUS_POISONED;
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 1 && g_Game.members[0].chr.status == 0);
    options.post_battle_recovery = 3;
    Rewards_Configure(&options);
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.ap = 0;
    g_Game.members[0].chr.status = STATUS_KO | STATUS_POISONED;
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 100 && g_Game.members[0].chr.ap == 40 &&
          g_Game.members[0].chr.status == 0);

    // Field step regen (fractional fixed-point HP/AP curves; AP recovers slower than HP) &
    // always_run
    g_Game.party_size = 1;
    g_Game.members[0].chr.stats.max_ap = 40;
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.ap = 5;
    for (int step = 0; step < 10; ++step)
    {
        CHECK(Event(HOOK_FIELD_STEP) == 0);
    }
    /* Strong (3): HP += (100*60 + 1500)/10000 = 0.75/step -> +7 HP in 10 steps;
     * AP += (40*35 + 800)/10000 = 0.22/step -> +2 AP in 10 steps. */
    CHECK(g_SaveData.auto_run == 1 && g_Game.members[0].chr.hp == 17 &&
          g_Game.members[0].chr.ap == 7);

    // In-combat HP/AP regeneration (HOOK_TURN_REGEN_HP / HOOK_TURN_REGEN_AP)
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.stats.defense = 100;
    g_Game.members[0].chr.stats.intelligence = 100;
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.ap = 50;
    /* Ryu HP: 400 + 100 (100 DEF) = 500 bp -> steady 10 HP healed per round (negative) */
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -10);
    /* Ryu AP: 250 + 75 (100 INT) = 325 bp -> steady 3 AP healed per round (negative) */
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == -3);
    /* Cleanse clears all STATUS_AILMENT_MASK bits (including Paralyze/Silence/Petrify/Egg) */
    options.post_battle_recovery = 1;
    Rewards_Configure(&options);
    g_Game.members[0].chr.status = STATUS_AILMENT_MASK;
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_AILMENT_MASK) == 0);
    /* Peco gets +25% innate HP regen synergy over identical stats */
    g_Game.members[1].chr = g_Game.members[0].chr;
    g_Game.members[1].chr.character_id = CHAR_ID_PECO;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 1) < Filter(HOOK_TURN_REGEN_HP, 0, 0));
    /* Enemy slots (>= 3) are never healed */
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 3) == 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 3) == 0);

    // Sort order, item/menu/load/enemy events
    s_auto_sort_calls = 0;
    Rewards_SetAutoSortFn(TestAutoSortCallback);
    CHECK(Event(HOOK_SORT_SELECTED, 0, HOOK_SORT_ORDER_TYPE) == 0);
    CHECK(Filter(HOOK_SORT_ORDER, HOOK_SORT_ORDER_NONE, 0) == HOOK_SORT_ORDER_TYPE);
    CHECK(Event(HOOK_ITEM_GAINED, ITEM_CATEGORY_ITEM) == 0);
    CHECK(Event(HOOK_ITEM_REMOVED, ITEM_CATEGORY_ITEM) == 0);
    CHECK(Event(HOOK_MENU_OPEN) == 0);
    CHECK(Event(HOOK_GAME_LOADED) == 0);
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(s_auto_sort_calls >= 5);
    Rewards_SetAutoSortFn(NULL);

    options = (RewardOptions){.zenny_multiplier = 1,
                              .drop_rate_multiplier = 1,
                              .item_multiplier = 1,
                              .encounter_rate_percent = 100,
                              .ap_cost_percent = 100,
                              .dragon_ap_percent = 100,
                              .shop_buy_percent = 100,
                              .shop_sell_percent = 100,
                              .fairy_speed = 1};
    Rewards_Configure(&options);
    return 0;
}

static int TestCombatScaling(void)
{
    RewardOptions options = {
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
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    Rewards_ResetRuntime();
    Rewards_SetAbilityMagicFn(&TestAbilityIsMagic);

    // HOOK_HEAL_AMOUNT: caster INT scaling, +150% cap, enemy/missing-caster isolation
    g_Game.members[0].chr.stats.intelligence = 110;
    g_Game.members[1].chr.stats.intelligence = 10;
    options.healing_int_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 300);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 3, 10) == 200);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 0, 1, 10) == 0);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 200);
    g_Game.members[0].chr.stats.intelligence = 300;
    options.healing_int_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 500);

    // HOOK_HIT_HP: non-magic party skill_pwr_scaling, +120% cap, magic/enemy isolation
    g_Game.members[0].chr.stats.power = 150;
    g_Game.members[0].chr.stats.agility = 60;
    options.skill_pwr_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 300);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 200);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 0) == 200);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 1) == 200);
    g_Game.members[0].chr.stats.power = 250;
    g_Game.members[0].chr.stats.agility = 100;
    options.skill_pwr_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 440);

    // HOOK_CRIT_CHANCE: party AGI bonus (crit & reprisal), +45 cap, ceiling cap, enemy isolation
    g_Game.members[0].chr.stats.agility = 120;
    options.crit_agi_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 35);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 1) == 35);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 3, 0) == 15);
    g_Game.members[0].chr.stats.agility = 200;
    options.crit_agi_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 60);
    CHECK(Filter(HOOK_CRIT_CHANCE, 250, 0, 0) == 255);

    // HOOK_TURN_SPEED: party AGI turn-order scaling, +60% cap, INT16_MAX cap, enemy isolation
    g_Game.members[0].chr.stats.agility = 140;
    options.turn_speed_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 0) == 140);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 3) == 100);
    g_Game.members[0].chr.stats.agility = 200;
    options.turn_speed_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 0) == 160);
    CHECK(Filter(HOOK_TURN_SPEED, 30000, 0) == INT16_MAX);

    Rewards_SetAbilityMagicFn(NULL);
    options.healing_int_scaling = 0;
    options.skill_pwr_scaling = 0;
    options.crit_agi_scaling = 0;
    options.turn_speed_scaling = 0;
    Rewards_Configure(&options);
    return 0;
}

static int TestAreaScaling(void)
{
    RewardOptions options = {
        .leveling_speed = 100,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .monster_level_scaling = 0,
    };
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(&g_Game, 0, sizeof(g_Game));
    Rewards_ResetRuntime();
    g_Battle.party_count = 3;
    g_Game.party_size = 3;
    g_Game.members[0].chr.level = 20;
    g_Game.members[1].chr.level = 30;
    g_Game.members[2].chr.level = 10;

    // Monster level modes relative to party average P = 20
    options.monster_level_scaling = 1; // under: P - 2
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 18);
    options.monster_level_scaling = 2; // close (default): P - 1
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 19);
    options.monster_level_scaling = 3; // equal: P
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 20);
    options.monster_level_scaling = 4; // over: P + 2
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 22);
    options.monster_level_scaling = 5; // hard: P + 4
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 24);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 40);
    options.monster_level_scaling = 0; // off
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 4);

    // Enemy stat scaling follows effective/native level and clamps per stat type
    CHECK(Filter(HOOK_ENEMY_STAT, 10, 0, 0, STAT_HP, 20, 4, 42) == 50);
    CHECK(Filter(HOOK_ENEMY_STAT, 8, 0, 0, STAT_POWER, 20, 4, 42) == 40);
    CHECK(Filter(HOOK_ENEMY_STAT, 7, 0, 0, STAT_DEFENSE, 4, 4, 42) == 7);
    CHECK(Filter(HOOK_ENEMY_STAT, 0, 0, 0, STAT_AGILITY, 20, 4, 42) == 0);
    CHECK(Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_HP, 40, 4, 42) == 65534);
    CHECK(Filter(HOOK_ENEMY_STAT, 65535, 0, 0, STAT_HP, 20, 4, 42) == 65535);
    CHECK(Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_AP, 40, 4, 42) == 65535);
    CHECK(Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_POWER, 20, 4, 42) == 999);
    CHECK(Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_INTELLIGENCE, 20, 4, 42) == 999);
    // Agility and intelligence scale softer than the linear combat stats
    CHECK(Filter(HOOK_ENEMY_STAT, 5, 0, 0, STAT_AGILITY, 12, 4, 42) == 11);
    CHECK(Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_INTELLIGENCE, 12, 4, 42) == 269);

    // Area EXP follows effective/native level squared, capped at u16
    options.monster_level_scaling = 2; // close: L19 -> (19/4)^2 * 2 = 45
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 45);
    options.monster_level_scaling = 5; // hard: L24 -> (24/4)^2 * 2 = 72
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 72);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 20, 42) == 3);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 30, 42) == 2);
    CHECK(Filter(HOOK_ENEMY_EXP, 15000, 0, 0, 1, 42) == 65535);
    options.monster_level_scaling = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 2);

    // Leveling speed: neutral 100 is retail; 150 rounds half up
    options.leveling_speed = 150;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 3, SOURCE_BATTLE) == 5);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_CHEST) == 15);
    options.leveling_speed = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 3, SOURCE_BATTLE) == 3);

    Rewards_ResetRuntime();
    return 0;
}

int main(void)
{
    if (TestRewards() != 0 || TestLevelLock() != 0 || TestStealPityFishAndSkillNotes() != 0 ||
        TestPerCharLevelLockAndQolHooks() != 0 || TestAllRemainingHooks() != 0 ||
        TestCombatScaling() != 0 || TestAreaScaling() != 0)
    {
        return 1;
    }

    g_SaveData.message_speed = 2;
    g_UIPanelTasks[0].active = 1;
    g_UIPanelTasks[0].state = kDraw;
    g_UIMessageState.cursor = &s_script;
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    Bof3ApplyMessageSpeed(1);
    CHECK(g_UIMessageState.count == 6);
    Bof3ApplyMessageSpeed(2);
    CHECK(g_UIMessageState.count == 5);
    Bof3ApplyMessageSpeed(4);
    CHECK(g_UIMessageState.count == 2);

    g_UIMessageState.state = kRun;
    s_next_state = kPage;
    Bof3ApplyMessageSpeed(4);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kPage);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    Bof3ApplyMessageSpeed(0);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) != 0);

    g_UIMessageState.state = kRun;
    s_next_state = kChoiceTimer;
    g_UIMessageState.count = 9;
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoiceTimer);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    CHECK(g_UIMessageState.count == 9);
    g_UIMessageState.state = kChoice;
    Bof3ApplyMessageSpeed(4);
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoice);

    g_UIPanelTasks[0].mode = 1;
    g_UIMessageState.state = kRun;
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_SaveData.message_speed == 2);
    CHECK(TestVictory() == 0);
    Bof3CheatsReset();
    g_UIMessageState.flags |= FRONTEND_FLAG_ADVANCE_REQUEST;
    Bof3ApplyMessageSpeed(1);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) != 0);

    // A press during reveal completes the current page instead of being ignored;
    // the first reveal frame ignores the opener press and the next page re-arms.
    g_UIPanelTasks[0].active = 1;
    g_UIPanelTasks[0].mode = 0;
    g_UIPanelTasks[0].state = kDraw;
    g_UIMessageState.cursor = &s_script;
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    g_PadStates[0].pressed = 0;
    Bof3ApplyMessageSpeed(1);
    CHECK(g_UIMessageState.state == kTick && g_UIMessageState.count == 6);
    g_PadStates[0].pressed = 1;
    s_script_calls = 0;
    s_next_state = kPage;
    Bof3ApplyMessageSpeed(1);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kPage);
    g_PadStates[0].pressed = 0;
    g_UIMessageState.state = kPage;
    Bof3ApplyMessageSpeed(1);
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    g_PadStates[0].pressed = 1;
    Bof3ApplyMessageSpeed(1);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kTick);
    g_PadStates[0].pressed = 1;
    s_next_state = kPage;
    Bof3ApplyMessageSpeed(1);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kPage);
    g_PadStates[0].pressed = 0;
    g_UIPanelTasks[0].mode = 1;
    return 0;
}
