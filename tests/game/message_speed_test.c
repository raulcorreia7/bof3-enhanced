#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "battle/records.h"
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
u8 g_BattleDropChances[8];
s16 g_EncounterSteps;
GameState g_Game;
GameAreaState g_GameArea;
SaveData g_SaveData;
ScrollActor g_ScrollActor;
MessageState g_UIMessageState;
MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];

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

void func_801C2018(void)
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
    RewardOptions options = {.exp_multiplier = 1,
                             .zenny_multiplier = 1,
                             .drop_rate_multiplier = 1,
                             .item_multiplier = 1};
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_BATTLE) == 10);
    CHECK(Filter(HOOK_DROP_CHANCE, 3, 0, 0) == 3);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 1);

    options.exp_multiplier = 2;
    options.zenny_multiplier = 3;
    options.drop_rate_multiplier = 100;
    options.item_multiplier = 5;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_CHEST) == 20);
    CHECK(Filter(HOOK_REWARD_ZENNY, 10, SOURCE_EVENT) == 30);
    CHECK(Filter(HOOK_REWARD_ZENNY, 9999990, SOURCE_EVENT) == 9999999);
    CHECK(Filter(HOOK_REWARD_ZENNY, 1000000, SOURCE_BATTLE) == 1966079);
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

    options = (RewardOptions){.exp_multiplier = 1,
                              .zenny_multiplier = 1,
                              .drop_rate_multiplier = 1,
                              .item_multiplier = 1,
                              .bounty = 1,
                              .shared_training = 1};
    Rewards_Configure(&options);
    g_SaveData.battle_count = 0;
    g_Battle.outcome.reward_exp = 30;
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_BATTLE) == 60);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_EVENT) == 10);
    g_SaveData.battle_count = 40;
    CHECK(Filter(HOOK_REWARD_ZENNY, 10, SOURCE_BATTLE) == 25);
    g_SaveData.battle_count = 80;
    CHECK(Filter(HOOK_REWARD_ZENNY, 10, SOURCE_BATTLE) == 30);
    CHECK(Filter(HOOK_REWARD_ZENNY, 10, SOURCE_CHEST) == 10);

    options = (RewardOptions){.exp_multiplier = 1,
                              .zenny_multiplier = 1,
                              .drop_rate_multiplier = 1,
                              .item_multiplier = 1,
                              .second_wind = 1};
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
    CHECK(g_Game.members[1].chr.hp == 100 && g_Game.members[2].chr.hp == 0);
    CHECK(g_SaveData.characters[0].hp == 100 && g_SaveData.characters[2].hp == 5);

    options = (RewardOptions){.exp_multiplier = 1,
                              .zenny_multiplier = 1,
                              .drop_rate_multiplier = 1,
                              .item_multiplier = 1};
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
    const int kHookExpGrant = 135;
    RewardOptions options = {
        .exp_multiplier = 1,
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
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_RYU_YOUNG) == 0);
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_RYU_ADULT) == 0);
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_WHELP) == 0);
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_NINA_ADULT) == 250);

    Rewards_SetLevelLocked(CHAR_INDEX_NINA, true);
    Rewards_SetLevelLocked(CHAR_INDEX_RYU, false);
    Rewards_Configure(&options);
    CHECK(Rewards_LevelLocked(CHAR_INDEX_NINA));
    CHECK(!Rewards_LevelLocked(CHAR_INDEX_RYU));
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_NINA_YOUNG) == 0);
    CHECK(Filter(kHookExpGrant, 250, CHAR_ID_RYU_YOUNG) == 250);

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
        .exp_multiplier = 1,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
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
    Rewards_ResetRuntime();
    Rewards_Configure(&options);

    CHECK(Filter(HOOK_STEAL_CHANCE, 0, 0) == 0);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 80);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 16);
    CHECK(Event(HOOK_BATTLE_END, 0) == 0);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 160);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 256);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 1) == 1);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 1) == 80);

    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 4);
    CHECK(Filter(HOOK_SKILL_INK_FREE, 0) == 1);
    options.free_skill_notes = 0U;
    options.fish_multiplier = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_SKILL_INK_FREE, 0) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 1);
    return 0;
}

int main(void)
{
    if (TestRewards() != 0 || TestLevelLock() != 0 || TestStealPityFishAndSkillNotes() != 0)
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
    return 0;
}
