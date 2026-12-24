#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "game/game.h"
#include "game/item.h"
#include "game/state.h"

#include "area/map.h"
#include "battle/records.h"
#include "engine/game/00/data.h"
#include "engine/game/00/game_00.h"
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
#include "../../src/game/formulas/calc_abilities.h"
#include "../../src/game/formulas/calc_rules.h"
#include "hooks/mods.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#undef s_EncounterSpawnOffsets

void ApplyMessageSpeed(int multiplier);
void CheatsReset(void);

BattleState g_Battle;
EnemyBattler g_BattleEnemyBattlers[8];
u8 g_BattleDropChances[8];
u8 s_EncounterSpawnChances[ENCOUNTER_ENEMY_COUNT];
EncounterEnemy g_EncounterEnemies[ENCOUNTER_ENEMY_COUNT];
AreaEncounterPlacement g_AreaEncounterPlacement;
Offset2 s_EncounterEnemyOffsets[ENCOUNTER_ENEMY_OFFSET_COUNT] = {
    {TO_COORD(3), 0},
    {TO_COORD(2), TO_COORD_HALF(1)},
    {TO_COORD(2), -TO_COORD_HALF(1)},
    {TO_COORD(3), 0},
    {TO_COORD(1), TO_COORD(3)},
    {TO_COORD(1), -TO_COORD(3)},
    {TO_COORD(4), TO_COORD_HALF(1)},
    {TO_COORD(4), -TO_COORD_HALF(1)},
    {TO_COORD(1), TO_COORD(3)},
    {TO_COORD(1), -TO_COORD(3)},
    {TO_COORD(1), 0},
    {TO_COORD(1), TO_COORD(3)},
    {TO_COORD(1), -TO_COORD(3)},
    {TO_COORD(4), TO_COORD_HALF(1)},
    {TO_COORD(4), -TO_COORD_HALF(1)},
    {TO_COORD(1), 0},
    {TO_COORD(1), TO_COORD(4)},
    {TO_COORD(1), -TO_COORD(4)},
    {TO_COORD(4), 0},
    {TO_COORD(4), TO_COORD(3)},
    {TO_COORD(4), -TO_COORD(3)},
    {COORD_HALF, TO_COORD_HALF(1)},
    {COORD_HALF, -TO_COORD_HALF(1)},
    {COORD_HALF, TO_COORD_HALF(4)},
    {COORD_HALF, -TO_COORD_HALF(4)},
    {TO_COORD_HALF(3), 0},
    {TO_COORD_HALF(3), TO_COORD(3)},
    {TO_COORD_HALF(3), -TO_COORD(3)},
    {COORD_HALF, TO_COORD_HALF(1)},
    {COORD_HALF, -TO_COORD_HALF(1)},
    {COORD_HALF, TO_COORD_HALF(4)},
    {COORD_HALF, -TO_COORD_HALF(4)},
    {TO_COORD_HALF(3), TO_COORD_HALF(1)},
    {TO_COORD_HALF(3), -TO_COORD_HALF(1)},
    {TO_COORD_HALF(3), TO_COORD_HALF(4)},
    {TO_COORD_HALF(3), -TO_COORD_HALF(4)},
};
Step2 s_EncounterSpawnOffsets[ENCOUNTER_SPAWN_OFFSET_COUNT] = {
    {0, 0},   {-1, -1}, {0, -1},  {1, -1},  {1, 0},  {1, 1},  {0, 1},   {-1, 1},  {-1, 0},
    {-2, -2}, {-1, -2}, {0, -2},  {1, -2},  {2, -2}, {2, -1}, {2, 0},   {2, 1},   {2, 2},
    {1, 2},   {0, 2},   {-1, 2},  {-2, 2},  {-2, 1}, {-2, 0}, {-2, -1}, {-3, -3}, {-2, -3},
    {-1, -3}, {0, -3},  {1, -3},  {2, -3},  {3, -3}, {3, -2}, {3, -1},  {3, 0},   {3, 1},
    {3, 2},   {3, 3},   {2, 3},   {1, 3},   {0, 3},  {-1, 3}, {-2, 3},  {-3, 3},  {-3, 2},
    {-3, 1},  {-3, 0},  {-3, -1}, {-3, -2}, {0, 0},
};
static Enemy s_test_enemies[16];
static s32 s_test_area_check_reach_ok = 1;
static s32 s_test_area_can_walk_ok = 1;
static bool s_test_area_on_screen_ok = true;
u32 g_FrameCount;

void* psx_host_ptr(uint32_t address)
{
    (void)address;
    return s_test_enemies;
}

static EncounterFormation s_test_formations[8];

void* Port_HookTableBase(const char* name, const volatile void* default_base)
{
    if (name != NULL && strcmp(name, "enemies") == 0)
    {
        return s_test_enemies;
    }
    if (name != NULL && strcmp(name, "formations") == 0)
    {
        return s_test_formations;
    }
    return (void*)default_base;
}

uint32_t Port_HookTableCount(const char* name, uint32_t default_count)
{
    (void)name;
    return default_count;
}

s32 Area_CheckReach(s32 pos_x, s32 pos_y, s32 reach)
{
    (void)pos_x;
    (void)pos_y;
    (void)reach;
    return s_test_area_check_reach_ok;
}

s32 Area_CanWalkBetween(s16 from_x, s16 from_y, s16 to_x, s16 to_y)
{
    (void)from_x;
    (void)from_y;
    (void)to_x;
    (void)to_y;
    return s_test_area_can_walk_ok;
}

bool Area_IsFootprintOnScreen(s32 x, s32 y, s32 reach, s32 height)
{
    (void)x;
    (void)y;
    (void)reach;
    (void)height;
    return s_test_area_on_screen_ok;
}

s16 g_EncounterSteps;
GameState g_Game;
GameAreaState g_GameArea;
SaveData g_SaveData;
#undef g_Items
Item g_Items[ITEM_COUNT];
#define g_Items ((Item*)HOOK_TABLE_BASE(items, (g_Items)))
ScrollActor g_ScrollActor;
MessageState g_UIMessageState;
MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];
PadState g_PadStates[INPUT_PORT_COUNT];
u16 g_InputMasks[INPUT_SLOT_COUNT];
Thread g_SysThreads[SYS_THREAD_COUNT];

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

static int s_se_play_calls = 0;
static uint16_t s_last_se_id = 0U;
static int s_crit_flash_calls = 0;

uint32_t Battle_AllocEffect__emi_battle_battle_03(int mode, uint32_t effect_type)
{
    (void)mode;
    (void)effect_type;
    ++s_crit_flash_calls;
    return 0U;
}

void SND_SEPlay(uint16_t se_id)
{
    ++s_se_play_calls;
    s_last_se_id = se_id;
}

extern void CheatPlaySpellCritVoice(int actor);
extern void CheatTriggerSpellCritFlash(int actor);
extern void CheatTriggerSpellCritVisual(int actor);

s16 Area_HeightSample(s32 x, s32 y)
{
    (void)x;
    (void)y;
    return 0;
}

u16* Area_ProjectPosition(u16* out, s32 pos_x, s32 pos_y, s32 view_height)
{
    (void)view_height;
    if (out != NULL)
    {
        const s32 dx = pos_x >> 15;
        const s32 dy = pos_y >> 15;
        out[0] = (u16)(160 + (dx - dy) * 8);
        out[1] = (u16)(120 + (dx + dy) * 4);
    }
    return out;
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
    VictoryState win = {0};
    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    g_Battle.outcome.reward_exp = 15;
    CheatSetRewards(1, 1);
    CHECK(g_Battle.outcome.reward_exp == 15);
    CHECK(!CheatReadVictory(&win));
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
    CHECK(CheatReadVictory(0) && CheatReadVictory(&win));
    CHECK(win.area == 42 && win.encounter == 7 && win.turns == 3 && win.battle_count == 12);
    CHECK(win.wounded == 1 && win.fallen == 1);
    CheatSetRewards(99, 75);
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
    CHECK(Filter(HOOK_REWARD_ZENNY, 999999990, SOURCE_EVENT) == 2000000000);
    CHECK(Filter(HOOK_REWARD_ZENNY, 1000000, SOURCE_BATTLE) == 3000000);
    CHECK(Filter(HOOK_REWARD_ZENNY, 800000000, SOURCE_BATTLE) == 2000000000);
    CHECK(Filter(HOOK_REWARD_EXP, 1500000000, SOURCE_BATTLE) == 2000000000);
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
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 2) == 0 && g_Game.members[0].chr.hp == 5);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0 && g_Game.members[0].chr.hp == 5);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 5 && g_Game.members[2].chr.hp == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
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
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 8);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 4);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 2);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);

    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 8);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 4);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 2);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);

    CHECK(Event(HOOK_SKILL_LEARNED, 0, 10) == 0);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 8);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);

    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 8);

    options.learn_rate_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 24);
    options.learn_rate_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);
    options.learn_rate_mode = 4;
    Rewards_ResetRuntime();
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 4);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 2);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 1);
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

static int TestAbilityCategory(int ability_id)
{
    switch (ability_id)
    {
    case 42:
        return 17; /* CALC_VALUE_MAGIC_ATTACK */
    case 7:
        return 26; /* CALC_VALUE_HYBRID_PHYSICAL */
    case 10:
        return 18; /* CALC_VALUE_HEAL */
    case 55:
        return 25; /* CALC_VALUE_BREATH */
    default:
        return 19; /* CALC_VALUE_STATUS */
    }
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
    const int kLevelUpFuncID = Rewards_CharApplyLevelUpsFuncId();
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
        CHECK(CallLevelUpFunc(kLevelUpFuncID, i) == 1);
        const int unlocked = (i + 1) % 7;
        g_Game.members[0].chr.character_id = (u8)kPlayableIds[unlocked];
        CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 1);
        CHECK(Filter(HOOK_LIMIT_EXP, 9999999) == 9999999);
        CHECK(CallLevelUpFunc(kLevelUpFuncID, unlocked) == 0);
    }

    // Max-level characters have no next level: lock must not cap their EXP to zero.
    Rewards_SetNextLevelExpFn(&TestMaxLevelExp);
    options.level_lock = (1U << CHAR_INDEX_RYU);
    Rewards_Configure(&options);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);
    CHECK(Rewards_LevelLockExpCap(CHAR_INDEX_RYU) == 2000000000U);
    CHECK(Filter(HOOK_LIMIT_EXP, 5000000) == 5000000);
    CHECK(Filter(HOOK_LIMIT_EXP, 2100000000LL) == 2000000000LL);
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

    // Late-game magic INT scaling boost (symmetric with +10% party edge, soft-capped at 200)
    memset(&g_Game, 0, sizeof(g_Game));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_Game.members[0].chr.stats.intelligence = 200;
    g_BattleEnemyBattlers[0].stats.intelligence = 200;
    options.magic_int_scaling = 0;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) == 1000);

    options.magic_int_scaling = 100;
    Rewards_Configure(&options);
    // Player offensive magic on enemy: additive Classic curve (+16% INT bonus, +4% edge -> 120%)
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t party_magic_eq = Filter(HOOK_HIT_HP, 1000, 3);
    CHECK(party_magic_eq == 1200);
    // Physical ability ignored when skill_pwr_scaling == 0
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) == 1000);
    // Enemy caster avoids triple-dipping: unscaled same-level spell with equal INT stays 1000.
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 0) == 1000);
    // Healing (negative hp_change) ignored
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, -500, 3) == -500);
    // Hyperbolic bounded curve with tightened opposed INT (500 vs 200 -> 118% cap on Classic):
    g_Game.members[0].chr.stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 9000, 3) > 12500);
    // High-INT defender resists magic cleanly (200 vs 500 -> < 100% opposed factor):
    g_Game.members[0].chr.stats.intelligence = 200;
    g_BattleEnemyBattlers[0].stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 1000, 3) < party_magic_eq);
    g_BattleEnemyBattlers[0].stats.intelligence = 200;
    g_Game.members[0].chr.stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 25000, 3) == 32767);

    // Fairy Village speed 5x -> 4 additional ticks per battle
    s_fairy_ticks = 0;
    options.magic_int_scaling = 0;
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

    // Escape chance: 2x, guaranteed, and smart pity
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 32);
    options.escape_rate_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 64);
    options.escape_rate_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 42);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 2) == 56);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 3) == 64);

    // Master penalties (half / none / floor >= 1) & master lessons (half / 1 / faster -1) &
    // teach again
    g_SaveData.characters[CHAR_INDEX_RYU].level_up_modifiers[0] = -4;
    CHECK(Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 12);
    options.master_penalty_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 14);
    options.master_penalty_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEVEL_UP, 0, CHAR_INDEX_RYU, 5, 0) == 1);
    CHECK(Filter(HOOK_LEVEL_UP, -2, CHAR_INDEX_RYU, 5, 0) == 1);
    CHECK(Filter(HOOK_LEVEL_UP, 3, CHAR_INDEX_RYU, 5, 0) == 3);
    CHECK(Filter(HOOK_MASTER_LEVELS, 5) == 3);
    options.master_level_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_MASTER_LEVELS, 5) == 1);
    options.master_level_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_MASTER_LEVELS, 5) == 4);
    CHECK(Filter(HOOK_MASTER_LEVELS, 1) == 1);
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

    // Post-battle recovery mode 2 (Revive only, preserves poison), mode 3 (Revive + Cleanse), and
    // mode 4 (Full Restore + Cleanse + Revive)
    g_Battle.party_count = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 100;
    g_Game.members[0].chr.stats.max_ap = 40;
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.ap = 0;
    g_Game.members[0].chr.status = STATUS_KO | STATUS_POISONED;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 0 && (g_Game.members[0].chr.status & STATUS_KO) != 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 1 && (g_Game.members[0].chr.status & STATUS_KO) == 0 &&
          (g_Game.members[0].chr.status & STATUS_POISONED) != 0);
    options.post_battle_recovery = 3;
    Rewards_Configure(&options);
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.ap = 0;
    g_Game.members[0].chr.status = STATUS_KO | STATUS_POISONED;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 0 && (g_Game.members[0].chr.status & STATUS_KO) != 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 1 && g_Game.members[0].chr.status == 0);
    options.post_battle_recovery = 4;
    Rewards_Configure(&options);
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.ap = 0;
    g_Game.members[0].chr.status = STATUS_KO | STATUS_POISONED;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 0 && (g_Game.members[0].chr.status & STATUS_KO) != 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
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
    /* Strong (3 = 200%): HP += (100*25 + 800)*2/10000 = 0.66/step -> +6 HP in 10 steps;
     * AP += (40*15 + 400)*2/10000 = 0.20/step -> +2 AP in 10 steps. */
    CHECK(g_SaveData.auto_run == 1 && g_Game.members[0].chr.hp == 16 &&
          g_Game.members[0].chr.ap == 7);
    /* Negative custom field drain (-200%): HP stops at non-lethal 1, AP stops at 0. */
    options.field_step_regen = 4; /* custom */
    options.field_step_regen_percent = -200;
    Rewards_Configure(&options);
    g_Game.members[0].chr.hp = 5;
    g_Game.members[0].chr.ap = 2;
    for (int step = 0; step < 10; ++step)
    {
        CHECK(Event(HOOK_FIELD_STEP) == 0);
    }
    CHECK(g_Game.members[0].chr.hp == 1 && g_Game.members[0].chr.ap == 0);
    options.field_step_regen = 3;
    options.field_step_regen_percent = 0;
    Rewards_Configure(&options);

    // In-combat HP/AP regeneration (HOOK_TURN_REGEN_HP / HOOK_TURN_REGEN_AP)
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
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
    g_BattleEnemyBattlers[0].stats = g_Game.members[0].chr.stats;
    g_BattleEnemyBattlers[0].hp = 100;
    g_BattleEnemyBattlers[0].ap = 50;
    /* Ryu HP: (200 + 50) * 1.10 = 275 bp -> 5.5/round (5 then 6); AP: (225+50)*1.10 = 303 bp -> 3
     */
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -5);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -6);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == -3);
    /* Enemy with identical stats heals symmetrically without +10% party edge (5.0 HP, 2.75 AP) */
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 3) == -5);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 3) == -5);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 3) == -2);
    /* Infinite HP/AP sentinel (65535) never regenerates */
    g_BattleEnemyBattlers[1].stats.max_hp = 65535;
    g_BattleEnemyBattlers[1].stats.max_ap = 65535;
    g_BattleEnemyBattlers[1].hp = 100;
    g_BattleEnemyBattlers[1].ap = 50;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 4) == 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 4) == 0);
    /* Cleanse clears all STATUS_AILMENT_MASK bits (including Paralyze/Silence/Petrify/Egg) */
    options.post_battle_recovery = 1;
    Rewards_Configure(&options);
    g_Game.members[0].chr.status = STATUS_AILMENT_MASK;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_AILMENT_MASK) == STATUS_AILMENT_MASK);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_AILMENT_MASK) == 0);
    /* Peco gets extra +10% innate HP regen synergy over Ryu with identical stats */
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[1].chr = g_Game.members[0].chr;
    g_Game.members[1].chr.character_id = CHAR_ID_PECO;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 1) == -6);

    /* Dragon AP upkeep + battle AP regen/drain synchronization (no bounce or post-revert regen) */
    g_GameMode = GAME_MODE_BATTLE;
    options.dragon_ap_percent = 100;
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.stats.intelligence = 100;
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].u.turn.action_flags.value = BATTLER_ACTION_DRAGON_FORM;
    /* 1. Positive AP regen (+3) + ap < upkeep (2 < 5): reverts cleanly, no AP regen after */
    g_Battle.round = 1;
    g_Game.members[0].chr.ap = 2;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 5);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    /* 2. Positive AP regen (+3) + ap >= upkeep (20 >= 5) + upkeep > regen: single net drain (2) */
    g_Battle.round = 2;
    g_Game.members[0].chr.ap = 20;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 2);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    /* 3. Positive AP regen (+3) + ap >= upkeep (20 >= 2) + regen >= upkeep: single net gain (-1) */
    g_Battle.round = 3;
    g_Game.members[0].chr.ap = 20;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 2, 0) == 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == -1);
    /* 4. Negative AP regen (drain) + ap < upkeep + drain: reverts cleanly, no extra drain */
    options.battle_regen_percent = -100;
    Rewards_Configure(&options);
    g_Battle.round = 4;
    g_Game.members[0].chr.ap = 6;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) > 6);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Game.members[0].u.turn.action_flags.value = 0;
    g_GameMode = GAME_MODE_FIELD;
    options.dragon_ap_percent = 25;
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -5);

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
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    Rewards_ResetRuntime();
    Rewards_SetAbilityMagicFn(&TestAbilityIsMagic);
    Rewards_SetAbilityCategoryFn(&TestAbilityCategory);

    // HOOK_HEAL_AMOUNT: hyperbolic INT scaling (Classic), Heal vs undead, enemy no triple-dip
    g_Game.members[0].chr.stats.intelligence = 110;
    g_BattleEnemyBattlers[0].stats.intelligence = 110;
    options.healing_int_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0);
    const int64_t heal_party_110 = Filter(HOOK_HEAL_AMOUNT, 200, 1, 10);
    CHECK(heal_party_110 == 230);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 3, 10) == 230); // party caster targeting enemy
    CHECK(Filter(HOOK_HEAL_AMOUNT, -200, 3, 10) == -230); // negative Heal vs undead preserves sign
    CHECK(Filter(HOOK_HEAL_AMOUNT, 0, 1, 10) == 0);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 0, 10) == 200); // enemy unscaled caster avoids triple-dip
    g_Game.members[0].chr.stats.intelligence = 300;
    g_BattleEnemyBattlers[0].stats.intelligence = 300;
    options.healing_int_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 258);
    CHECK(Event(HOOK_ABILITY_USE, 3, 3, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 3, 10) == 200);

    // HOOK_DAMAGE & HOOK_HIT_HP: physical attacks/skills/breath, semantic categories, item reset
    g_Game.members[0].chr.stats.power = 150;
    g_Game.members[0].chr.stats.agility = 60;
    g_BattleEnemyBattlers[0].stats.power = 150;
    g_BattleEnemyBattlers[0].stats.agility = 60;
    options.skill_pwr_scaling = 100;
    options.magic_int_scaling = 0;
    Rewards_Configure(&options);
    // Physical skill via HOOK_HIT_HP (hyperbolic Classic curve)
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0);
    CHECK(Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 200); // skipped while ability is active
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 234);
    // Basic attack via HOOK_DAMAGE after turn boundary clears active ability
    CHECK(Event(HOOK_TURN_END, 0) == 0);
    CHECK(Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 234);
    CHECK(Filter(HOOK_DAMAGE, 200, 3, 0, 0) == 200);
    // Breath category scales via max_hp (HP-normalized, never double-scaled); magic untouched at 0
    g_Game.members[0].chr.stats.max_hp = 1200;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 55) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) > 200);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 200);
    // Enemy physical skill avoids double-dipping (stays 200 at equal stats)
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 0) == 200);
    // HOOK_ITEM_USE clears active ability context
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0);
    CHECK(Event(HOOK_ITEM_USE, 0, 3, 0, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 200);
    // Hyperbolic bounded curve at +200% setting (setting factor capped at 1.5x)
    g_Game.members[0].chr.stats.power = 250;
    g_Game.members[0].chr.stats.agility = 100;
    g_BattleEnemyBattlers[0].stats.power = 250;
    g_BattleEnemyBattlers[0].stats.agility = 100;
    options.skill_pwr_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) > 234);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 7) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 0) == 200);

    // HOOK_CRIT_CHANCE: hyperbolic AGI bonus (crit & reprisal), clamped 0..100, +10% edge
    g_Game.members[0].chr.stats.agility = 120;
    g_BattleEnemyBattlers[0].stats.agility = 120;
    options.crit_agi_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 19);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 1) == 19);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 3, 0) == 17);
    // Zero base crit stays strictly 0 (never grants free crits to enemies).
    CHECK(Filter(HOOK_CRIT_CHANCE, 0, 3, 0) == 0);
    g_Game.members[0].chr.stats.agility = 200;
    g_BattleEnemyBattlers[0].stats.agility = 200;
    options.crit_agi_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 20);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 3, 0) == 18);
    CHECK(Filter(HOOK_CRIT_CHANCE, 95, 0, 0) == 100); // clamped to 100%

    // HOOK_TURN_SPEED: hyperbolic AGI priority scaling, party edge, INT16_MAX cap
    g_Game.members[0].chr.stats.agility = 120;
    g_BattleEnemyBattlers[0].stats.agility = 120;
    options.turn_speed_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 0) == 111);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 3) == 107);
    g_Game.members[0].chr.stats.agility = 200;
    g_BattleEnemyBattlers[0].stats.agility = 200;
    options.turn_speed_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 0) == 116);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 3) == 112);
    CHECK(Filter(HOOK_TURN_SPEED, 30000, 0) == INT16_MAX);

    // Negative scaling (-100%) across magic, healing, physical, crit, turn speed, and combat drain
    options.magic_int_scaling = -100;
    options.healing_int_scaling = -100;
    options.skill_pwr_scaling = -100;
    options.crit_agi_scaling = -100;
    options.turn_speed_scaling = -100;
    options.battle_regen_percent = -100;
    Rewards_Configure(&options);
    g_Game.members[0].chr.stats.intelligence = 200;
    g_BattleEnemyBattlers[0].stats.intelligence = 200;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) == 168);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 0) == 200);

    g_Game.members[0].chr.stats.intelligence = 110;
    g_BattleEnemyBattlers[0].stats.intelligence = 110;
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 178);
    CHECK(Filter(HOOK_HEAL_AMOUNT, -200, 3, 10) == -178);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 10) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 200, 0, 10) == 200);
    CHECK(Filter(HOOK_HIT_HP, -200, 0) == -200); // never double-scales after heal
    CHECK(Event(HOOK_TURN_END, 3) == 0);

    g_Game.members[0].chr.stats.power = 150;
    g_Game.members[0].chr.stats.agility = 60;
    g_BattleEnemyBattlers[0].stats.power = 150;
    g_BattleEnemyBattlers[0].stats.agility = 60;
    CHECK(Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 174);
    CHECK(Filter(HOOK_DAMAGE, 200, 3, 0, 0) == 200);

    g_Game.members[0].chr.stats.agility = 120;
    g_BattleEnemyBattlers[0].stats.agility = 120;
    CHECK(Filter(HOOK_CRIT_CHANCE, 25, 0, 0) == 23);
    CHECK(Filter(HOOK_CRIT_CHANCE, 25, 3, 0) == 23);
    CHECK(Filter(HOOK_CRIT_CHANCE, 10, 0, 0) == 8);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 0) == 93);
    CHECK(Filter(HOOK_TURN_SPEED, 100, 3) == 93);

    // Negative combat regen (drain): zero party edge on negative setting, Peco innate bonus, floors
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.stats.defense = 100;
    g_Game.members[0].chr.stats.intelligence = 100;
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.ap = 50;
    g_Game.members[1].chr = g_Game.members[0].chr;
    g_Game.members[1].chr.character_id = CHAR_ID_PECO;
    g_BattleEnemyBattlers[0].stats = g_Game.members[0].chr.stats;
    g_BattleEnemyBattlers[0].hp = 100;
    g_BattleEnemyBattlers[0].ap = 50;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 5);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 5);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 1) == 4);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 3) == 5);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 2);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 3);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 3) == 2);
    g_Game.members[0].chr.hp = 3;
    g_Game.members[0].chr.ap = 1;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 2); // leaves at least 1 HP
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 1); // stops at 0 AP
    // Dragon mid-revert (header.mode == 6 && header.step == 4) skips AP regen/drain completely.
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    g_Game.members[0].chr.ap = 5;
    g_Game.members[0].header.mode = 6;
    g_Game.members[0].header.step = 4;
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Game.members[0].header.mode = 0;
    g_Game.members[0].header.step = 0;
    options.battle_regen_percent = -100;
    Rewards_Configure(&options);

    // Extreme negative (-1000%) floors at 1% (non-zero >= 1 output); extreme positive (+1000%)
    // never overflows and caps at 32767.
    options.magic_int_scaling = -1000;
    Rewards_Configure(&options);
    g_Game.members[0].chr.stats.intelligence = 500;
    g_BattleEnemyBattlers[0].stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) > 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) < 200);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 0) == 200);
    options.magic_int_scaling = 1000;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    CHECK(Filter(HOOK_HIT_HP, 20000, 3) > 20000);
    CHECK(Filter(HOOK_HIT_HP, 30000, 3) == 32767);

    // Soft-capped combat regen with DEF=500 / INT=500 scales smoothly past the old 200 hard cap.
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.stats.defense = 500;
    g_Game.members[0].chr.stats.intelligence = 500;
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.ap = 10;
    g_BattleEnemyBattlers[0].stats = g_Game.members[0].chr.stats;
    g_BattleEnemyBattlers[0].hp = 10;
    g_BattleEnemyBattlers[0].ap = 10;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -8); // 8.26/round vs old 6.6 max
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 3) == -7); // 7.50/round vs old 6.0 max
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == -4); // 4.40/round with 225 bp AP base
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 3) == -4); // 4.00/round with 225 bp AP base

    Rewards_SetAbilityCategoryFn(NULL);
    Rewards_SetAbilityMagicFn(NULL);
    options.magic_int_scaling = 0;
    options.healing_int_scaling = 0;
    options.skill_pwr_scaling = 0;
    options.crit_agi_scaling = 0;
    options.turn_speed_scaling = 0;
    options.battle_regen_percent = 0;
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
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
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
    // Bidirectional: higher-level enemy scales DOWN to party target (24)
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 24);
    options.monster_level_scaling = 6; // custom offset
    options.monster_level_offset = -15;
    options.monster_level_target = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 5);
    options.monster_level_target = 200; // custom exact target within practical 255 cap
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 200);
    options.monster_level_target = 255; // matches kMaxLevelUnlocked
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 255);
    options.monster_level_target = 0;
    options.monster_level_scaling = 0; // off
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 4);

    // Anchored ratio (L+2)/(L0+2) and Normal tier exponents (HP 1.18, AP 0.88, PWR 0.90, AGI 0.58)
    CHECK(Filter(HOOK_ENEMY_STAT, 10, 0, 0, STAT_HP, 20, 4, 42) == 41);
    CHECK(Filter(HOOK_ENEMY_STAT, 8, 0, 0, STAT_POWER, 20, 4, 42) == 24);
    CHECK(Filter(HOOK_ENEMY_STAT, 7, 0, 0, STAT_DEFENSE, 4, 4, 42) == 7);
    CHECK(Filter(HOOK_ENEMY_STAT, 0, 0, 0, STAT_AGILITY, 20, 4, 42) == 0);
    CHECK(Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_HP, 40, 4, 42) == 32767);
    CHECK(Filter(HOOK_ENEMY_STAT, 65535, 0, 0, STAT_HP, 20, 4, 42) == 65535);
    CHECK(Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_AP, 40, 4, 42) == 32767);
    CHECK(Filter(HOOK_ENEMY_STAT, 65535, 0, 0, STAT_AP, 20, 4, 42) == 65535);
    CHECK(Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_POWER, 20, 4, 42) == 1528);
    CHECK(Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_INTELLIGENCE, 20, 4, 42) == 1414);
    CHECK(Filter(HOOK_ENEMY_STAT, 15000, 0, 0, STAT_POWER, 20, 4, 42) == 32767);
    // Anchored 3x level (14/6): AGI 0.50, AP 0.80, INT 0.80
    CHECK(Filter(HOOK_ENEMY_STAT, 5, 0, 0, STAT_AGILITY, 12, 4, 42) == 8);
    CHECK(Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_AP, 12, 4, 42) == 197);
    CHECK(Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_INTELLIGENCE, 12, 4, 42) == 197);
    // Downscaling keeps positive stats >= 1
    CHECK(Filter(HOOK_ENEMY_STAT, 10, 0, 0, STAT_HP, 1, 25, 42) == 1);
    CHECK(Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_AP, 1, 25, 42) == 17);
    CHECK(Filter(HOOK_ENEMY_STAT, 50, 0, 0, STAT_AGILITY, 1, 25, 42) == 17);

    // Area EXP follows anchored ratio squared + 10% player edge (single-pass), capped at u16
    options.monster_level_scaling = 2; // close: L19 -> round(2*(21/6)^2*1.10) = 27
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 27);
    options.monster_level_scaling = 5; // hard: L24 -> round(2*(26/6)^2*1.10) = 41
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 41);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 20, 42) == 3);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 30, 42) == 1);
    CHECK(Filter(HOOK_ENEMY_EXP, 15000, 0, 0, 1, 42) == 65535);

    // Enemy Zenny scales up (with +10% party edge) and down (no party edge) on HOOK_ENEMY_SPAWN
    options.monster_level_scaling = 2; // close: L4 -> L19
    Rewards_Configure(&options);
    g_BattleEnemyBattlers[0].zenny = 10;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 19);
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(g_BattleEnemyBattlers[0].zenny == 82);
    g_BattleEnemyBattlers[0].zenny = 100;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 19);
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(g_BattleEnemyBattlers[0].zenny == 33);

    // Anomalous ROM records: Dodai/Beyd skipped, Drak floors baseline at L45 (scales both ways)
    g_BattleEnemyBattlers[1].enemy_id.byte.type = ENEMY_ID_DODAI_1;
    g_BattleEnemyBattlers[1].zenny = 100;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 1, 1, 0, 79) == 1);
    CHECK(Filter(HOOK_ENEMY_STAT, 2000, 1, 0, STAT_HP, 19, 1, 79) == 2000);
    CHECK(Filter(HOOK_ENEMY_EXP, 50, 1, 0, 1, 79) == 50);
    CHECK(Event(HOOK_ENEMY_SPAWN, 1) == 0);
    CHECK(g_BattleEnemyBattlers[1].zenny == 100);

    options.boss_scaling_mode = 2; // Tiered Bosses so SuperBoss Drak scales from baseline 45
    Rewards_Configure(&options);
    g_BattleEnemyBattlers[2].enemy_id.byte.type = (u8)(ENEMY_ID_DRAK & 0xFF);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 2, 0, 125) == 19);
    CHECK(Filter(HOOK_ENEMY_STAT, 340, 2, 0, STAT_HP, 19, 10, 125) == 142);
    g_Game.members[0].chr.level = 50;
    g_Game.members[1].chr.level = 50;
    g_Game.members[2].chr.level = 50;
    options.monster_level_scaling = 3; // equal: L50 -> Drak scales from baseline 45 to 50
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 2, 0, 125) == 50);
    CHECK(Filter(HOOK_ENEMY_STAT, 100, 2, 0, STAT_HP, 50, 10, 125) == 104);
    options.boss_scaling_mode = 0;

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

    // Explicit zero values and extreme 1,000,000 bounds must never divide by zero or overflow.
    options = (RewardOptions){
        .leveling_speed = 0,
        .zenny_multiplier = 0,
        .drop_rate_multiplier = 0,
        .item_multiplier = 0,
        .fish_multiplier = 0,
        .encounter_rate_percent = 0,
        .bench_exp_percent = 0,
        .ap_cost_percent = 0,
        .dragon_ap_percent = 0,
        .shop_buy_percent = 0,
        .shop_sell_percent = 0,
        .fairy_speed = 0,
        .explicit_zeros = 1,
    };
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 100, SOURCE_BATTLE) == 0);
    CHECK(Filter(HOOK_REWARD_ZENNY, 100, SOURCE_BATTLE) == 0);
    CHECK(Filter(HOOK_DROP_CHANCE, 100, 0, 0) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 3) == 0);
    CHECK(Filter(HOOK_AP_COST, 20) == 0);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 20) == 0);
    CHECK(Filter(HOOK_PRICE_BUY, 500) == 50);
    CHECK(Filter(HOOK_PRICE_SELL, 250) == 25);
    s_fairy_ticks = 0;
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 0);

    options.leveling_speed = -10000;
    options.zenny_multiplier = -1000;
    options.drop_rate_multiplier = -1000;
    options.item_multiplier = -1000;
    options.fish_multiplier = -1000;
    options.encounter_rate_percent = -10000;
    options.bench_exp_percent = -10000;
    options.ap_cost_percent = -10000;
    options.dragon_ap_percent = -10000;
    options.shop_buy_percent = -10000;
    options.shop_sell_percent = -10000;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 100, SOURCE_BATTLE) == 0);
    CHECK(Filter(HOOK_REWARD_ZENNY, 100, SOURCE_BATTLE) == 0);
    CHECK(Filter(HOOK_DROP_CHANCE, 100, 0, 0) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 0);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 3) == 0);
    CHECK(Filter(HOOK_ENCOUNTER, 100) == 0x7FFFFFFF);
    CHECK(Filter(HOOK_AP_COST, 20) == 0);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 20) == 0);
    CHECK(Filter(HOOK_PRICE_BUY, 500) == 50);
    CHECK(Filter(HOOK_PRICE_SELL, 250) == 25);

    options.leveling_speed = 500;
    options.zenny_multiplier = 10;
    options.drop_rate_multiplier = 10;
    options.item_multiplier = 10;
    options.fish_multiplier = 10;
    options.encounter_rate_percent = 400;
    options.bench_exp_percent = 200;
    options.ap_cost_percent = 300;
    options.dragon_ap_percent = 300;
    options.shop_buy_percent = 300;
    options.shop_sell_percent = 300;
    options.battle_regen_percent = -200;
    options.magic_int_scaling = -200;
    options.healing_int_scaling = 300;
    options.skill_pwr_scaling = 300;
    options.crit_agi_scaling = 300;
    options.turn_speed_scaling = 300;
    options.monster_level_scaling = 6;
    options.monster_level_offset = -50;
    options.monster_level_target = 0;
    options.field_step_regen = 4;
    options.field_step_regen_percent = -200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 10000, SOURCE_BATTLE) == 50000);
    CHECK(Filter(HOOK_REWARD_EXP, 500000000, SOURCE_BATTLE) == 2000000000);
    CHECK(Filter(HOOK_REWARD_ZENNY, 300000000, SOURCE_BATTLE) == 2000000000);
    CHECK(Filter(HOOK_DROP_CHANCE, 30, 0, 0) == 255);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 10);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 3) == 10);
    CHECK(Filter(HOOK_ENCOUNTER, 100) == 25);
    CHECK(Filter(HOOK_AP_COST, 10) == 30);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 10) == 30);
    CHECK(Filter(HOOK_PRICE_BUY, 50000000) == 150000000);
    CHECK(Filter(HOOK_PRICE_SELL, 50000000) == 150000000);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 0, 0, 1) == 1);
    g_Game.members[0].chr.stats.max_hp = 100;
    g_Game.members[0].chr.hp = 50;
    g_Game.members[0].chr.stats.defense = 100;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 5);
    g_Game.members[0].chr.stats.agility = 100;
    CHECK(Filter(HOOK_CRIT_CHANCE, 5, 0, 0) == 9);

    Rewards_ResetRuntime();
    return 0;
}

static int s_ext_lvl_calls = 0;
static int s_ext_lvl_char = -1;
static int s_ext_lvl_max = 0;
static int s_ext_lvl_curve = -1;

static void SpyExtendedLevelUp(int char_id, int max_level, int scaling_curve)
{
    ++s_ext_lvl_calls;
    s_ext_lvl_char = char_id;
    s_ext_lvl_max = max_level;
    s_ext_lvl_curve = scaling_curve;
}

static int TestReworkedRatesRngAndCurves(void)
{
    RewardOptions options = {
        .leveling_speed = 100,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .fish_multiplier = 1,
        .encounter_rate_percent = 100,
        .learn_rate_percent = 100,
        .steal_rate_percent = 100,
        .escape_rate_percent = 100,
        .max_level = 99,
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
        .explicit_zeros = 1U,
    };
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    Rewards_ResetRuntime();

    // Modern (Smooth): monotonic light smoothing across retries, resets on reward
    options.rng_mode = 1;
    Rewards_Configure(&options);
    int64_t l1 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    int64_t l2 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    int64_t l3 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    int64_t l4 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    int64_t l5 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    CHECK(l1 < 48 && l2 < l1 && l3 < l2 && l4 < l3 && l5 == 1);
    int64_t e1 = Filter(HOOK_ESCAPE_CHANCE, 28, 1);
    int64_t e2 = Filter(HOOK_ESCAPE_CHANCE, 28, 2);
    int64_t e3 = Filter(HOOK_ESCAPE_CHANCE, 28, 3);
    CHECK(e1 >= 28 && e2 > e1 && e3 > e2);
    int64_t s1 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    int64_t s2 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    int64_t s3 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    CHECK(s1 >= 16 && s2 > s1 && s3 > s2);
    int64_t d1 = Filter(HOOK_DROP_CHANCE, 16, 5, 0);
    int64_t d2 = Filter(HOOK_DROP_CHANCE, 16, 5, 0);
    CHECK(d1 >= 16 && d2 > d1);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_BATTLE, ITEM_CATEGORY_ITEM, 1) == 1);
    CHECK(Filter(HOOK_DROP_CHANCE, 16, 5, 0) == d1);
    int64_t c_smooth = Filter(HOOK_CRIT_CHANCE, 10, 0, 0);
    CHECK(c_smooth >= 10);
    CHECK(Filter(HOOK_CRIT_CHANCE, 0, 0, 0) == 0);
    CHECK(Filter(HOOK_CRIT_CHANCE, 10, 3, 0) == 10);
    CHECK(Filter(HOOK_HIT_CHANCE, 90, 0, 3, 0) >= 90);
    CHECK(Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) >= 10);
    CHECK(Filter(HOOK_HIT_CHANCE, 75, 0, 1, 2) == 100);
    CHECK(Filter(HOOK_HIT_CHANCE, 0, 0, 3, 3) == 0);
    int64_t st_hit = Filter(HOOK_HIT_CHANCE, 70, 0, 3, 3);
    CHECK(st_hit >= 35 && st_hit <= 95);

    // Lucky: faster learn convergence and >= Modern (Smooth) on escape, steal, drop, crit
    Rewards_ResetRuntime();
    options.rng_mode = 2;
    Rewards_Configure(&options);
    int64_t ll1 = Filter(HOOK_LEARN_CHANCE, 48, 7, 21);
    int64_t ll2 = Filter(HOOK_LEARN_CHANCE, 48, 7, 21);
    int64_t ll3 = Filter(HOOK_LEARN_CHANCE, 48, 7, 21);
    CHECK(ll1 < l1 && ll2 < ll1 && ll3 == 1);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 28, 1) > e1);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 28, 2) > e2);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) > s1);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) > s2);
    CHECK(Filter(HOOK_DROP_CHANCE, 16, 6, 0) > d1);
    CHECK(Filter(HOOK_DROP_CHANCE, 16, 6, 0) > d2);
    CHECK(Filter(HOOK_CRIT_CHANCE, 10, 0, 0) > c_smooth);
    CHECK(Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) > 10);

    // Modern (RawModern): zero automatic smoothing or bonuses
    Rewards_ResetRuntime();
    options.rng_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 22) == 48);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 22) == 48);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 28, 2) == 28);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16);
    CHECK(Filter(HOOK_DROP_CHANCE, 16, 7, 0) == 16);
    CHECK(Filter(HOOK_DROP_CHANCE, 16, 7, 0) == 16);
    CHECK(Filter(HOOK_CRIT_CHANCE, 10, 0, 0) == 10);
    CHECK(Filter(HOOK_HIT_CHANCE, 90, 0, 3, 0) == 90);
    CHECK(Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) == 10);
    CHECK(Filter(HOOK_HIT_CHANCE, 75, 0, 1, 2) == 75);

    // Numeric rate percentages & clamping (<=255 for learn hook!)
    options.rng_mode = 0;
    options.learn_rate_percent = 0;
    options.escape_rate_percent = 0;
    options.steal_rate_percent = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 0);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 28, 1) == -1);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 0);
    options.learn_rate_percent = 200;
    options.escape_rate_percent = 200;
    options.steal_rate_percent = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 24);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 28, 1) == 56);
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 32);
    options.learn_rate_percent = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 255);

    // Revamped & Surge curves boost mid-late INT scaling and low-HP comeback
    g_Game.members[0].chr.stats.intelligence = 200;
    g_Game.members[0].chr.stats.max_hp = 1000;
    g_Game.members[0].chr.hp = 1000;
    options.learn_rate_percent = 100;
    options.escape_rate_percent = 100;
    options.steal_rate_percent = 100;
    options.magic_int_scaling = 100;
    options.scaling_curve = 0;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t classic_dmg = Filter(HOOK_HIT_HP, 1000, 3);
    options.scaling_curve = 1;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t revamped_dmg = Filter(HOOK_HIT_HP, 1000, 3);
    CHECK(revamped_dmg > classic_dmg);
    g_Game.members[0].chr.hp = 100;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t comeback_dmg = Filter(HOOK_HIT_HP, 1000, 3);
    CHECK(comeback_dmg > revamped_dmg);

    // Unlocked max_level dispatches extended level-up callback via HOOK_FUNC_CHAR_APPLY_LEVEL_UPS
    s_ext_lvl_calls = 0;
    Rewards_SetExtendedLevelUpFn(&SpyExtendedLevelUp);
    options.max_level = 255;
    options.scaling_curve = 2;
    Rewards_Configure(&options);
    CHECK(CallLevelUpFunc(Rewards_CharApplyLevelUpsFuncId(), 0) == 1);
    CHECK(s_ext_lvl_calls == 1 && s_ext_lvl_char == 0 && s_ext_lvl_max == 255 &&
          s_ext_lvl_curve == 2);
    Rewards_SetExtendedLevelUpFn(NULL);

    Rewards_ResetRuntime();
    return 0;
}

static int s_spawn_queue_count;
static uint16_t s_spawn_queue_enemy[8];
static int32_t s_spawn_queue_x[8];
static int32_t s_spawn_queue_y[8];

static void FakeQueueEnemySpawn(uint16_t enemy_index, int32_t x, int32_t y)
{
    if (s_spawn_queue_count < 8)
    {
        s_spawn_queue_enemy[s_spawn_queue_count] = enemy_index;
        s_spawn_queue_x[s_spawn_queue_count] = x;
        s_spawn_queue_y[s_spawn_queue_count] = y;
        ++s_spawn_queue_count;
    }
}

static int TestEncounterPackScaling(void)
{
    static const u8 kRetail[ENCOUNTER_ENEMY_COUNT] = {0x10, 0x10, 0x10, 0x0A,
                                                      0x08, 0x06, 0x04, 0x02};
    RewardOptions options = {
        .leveling_speed = 100,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .monster_level_scaling = 0,
    };
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    memset(g_EncounterEnemies, 0, sizeof(g_EncounterEnemies));
    memset(&g_AreaEncounterPlacement, 0, sizeof(g_AreaEncounterPlacement));
    memset(s_test_enemies, 0, sizeof(s_test_enemies));
    s_test_area_check_reach_ok = 1;
    s_test_area_can_walk_ok = 1;
    s_test_area_on_screen_ok = true;
    s_spawn_queue_count = 0;
    Rewards_ResetRuntime();
    Rewards_SetQueueEnemySpawnFn(FakeQueueEnemySpawn);

    g_Battle.party_count = 1;
    g_Game.party_size = 1;
    g_Game.members[0].chr.level = 20;

    // Off restores exact retail chances.
    CHECK(memcmp(s_EncounterSpawnChances, kRetail, sizeof(kRetail)) == 0);

    // Axis 5: monster_level_scaling alone never mutates pack size when enemy_pack_scaling is Off.
    options.monster_level_scaling = 1; // under (-2)
    options.enemy_pack_scaling = 0;
    Rewards_Configure(&options);
    CHECK(memcmp(s_EncounterSpawnChances, kRetail, sizeof(kRetail)) == 0);

    // Adaptive (4) with negative Dragon Trial shrinks slots 1..7 while keeping slot 0 guaranteed.
    options.enemy_pack_scaling = 4;
    options.world_tier = -2;
    Rewards_Configure(&options);
    CHECK(s_EncounterSpawnChances[0] == 0x10);
    CHECK(s_EncounterSpawnChances[1] < kRetail[1]);
    CHECK(s_EncounterSpawnChances[3] < kRetail[3]);

    // Balanced (2) pack scaling boosts slots 3..7 and queues 2 reinforcements once per battle.
    options.monster_level_scaling = 6;
    options.monster_level_offset = 10;
    options.monster_level_target = 0;
    options.world_tier = 0;
    options.enemy_pack_scaling = 2;
    Rewards_Configure(&options);
    CHECK(s_EncounterSpawnChances[0] == 0x10);
    CHECK(s_EncounterSpawnChances[3] > kRetail[3]);

    g_EncounterEnemies[0].active = 1;
    g_EncounterEnemies[1].active = 1;
    g_Battle.encounter = BATTLE_ENC_RANDOM;
    g_BattleEnemyBattlers[0].type = 2;
    g_BattleEnemyBattlers[0].pos.x.fixed = 1000;
    g_BattleEnemyBattlers[0].pos.y.fixed = 2000;
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(s_spawn_queue_count == 2);
    CHECK(s_spawn_queue_enemy[0] == 2 && s_spawn_queue_enemy[1] == 2);
    CHECK(s_spawn_queue_x[0] != 1000 || s_spawn_queue_y[0] != 2000);
    // Repeated spawn event in same battle must not double-queue.
    CHECK(Event(HOOK_ENEMY_SPAWN, 1) == 0);
    CHECK(s_spawn_queue_count == 2);
    // Reset on battle end allows next random battle to queue again.
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    // Cap at BATTLE_ENEMY_SLOT_COUNT = 8.
    for (int i = 0; i < 7; ++i)
    {
        g_EncounterEnemies[i].active = 1;
    }
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(s_spawn_queue_count == 3);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);

    // Scripted/boss battles never queue reinforcements.
    g_Battle.encounter = 1;
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(s_spawn_queue_count == 3);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);

    // Full-area blocked check must NOT force-spawn reinforcements.
    s_test_area_check_reach_ok = 0;
    CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
    CHECK(s_spawn_queue_count == 3);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    s_test_area_check_reach_ok = 1;

    // Reset restores retail chances cleanly.
    Rewards_ResetRuntime();
    Rewards_SetQueueEnemySpawnFn(NULL);
    CHECK(memcmp(s_EncounterSpawnChances, kRetail, sizeof(kRetail)) == 0);
    return 0;
}

static bool TestFootprintsClearRetail(int32_t ax, int32_t ay, uint8_t ra, int32_t bx, int32_t by,
                                      uint8_t rb)
{
    const int64_t limit = (((int64_t)ra + 1) << 15) + (((int64_t)rb + 1) << 15);
    const int64_t dx = (int64_t)ax - (int64_t)bx;
    const int64_t dy = (int64_t)ay - (int64_t)by;
    const int64_t adx = dx < 0 ? -dx : dx;
    const int64_t ady = dy < 0 ? -dy : dy;
    return adx >= limit || ady >= limit;
}

static bool TestCheckReachAll(void* user, int32_t x, int32_t y, uint8_t reach)
{
    (void)user;
    (void)x;
    (void)y;
    (void)reach;
    return true;
}

static bool TestCheckReachNone(void* user, int32_t x, int32_t y, uint8_t reach)
{
    (void)user;
    (void)x;
    (void)y;
    (void)reach;
    return false;
}

static bool TestWalkAll(void* user, int16_t fx, int16_t fy, int16_t tx, int16_t ty)
{
    (void)user;
    (void)fx;
    (void)fy;
    (void)tx;
    (void)ty;
    return true;
}

static bool TestWalkOnlyFromTileX(void* user, int16_t fx, int16_t fy, int16_t tx, int16_t ty)
{
    const int16_t allowed_x = *(const int16_t*)user;
    (void)fy;
    (void)tx;
    (void)ty;
    return fx == allowed_x;
}

static bool TestOnScreenAll(void* user, int32_t x, int32_t y, uint8_t reach, uint8_t height)
{
    (void)user;
    (void)x;
    (void)y;
    (void)reach;
    (void)height;
    return true;
}

static bool TestOnScreenMinX(void* user, int32_t x, int32_t y, uint8_t reach, uint8_t height)
{
    const int32_t min_x = *(const int32_t*)user;
    (void)y;
    (void)reach;
    (void)height;
    return x >= min_x;
}

static void FillPlacementTables(ReinforcementOffset* out_enemy, ReinforcementStep* out_spawn)
{
    for (size_t i = 0U; i < ENCOUNTER_ENEMY_OFFSET_COUNT; ++i)
    {
        out_enemy[i].x = s_EncounterEnemyOffsets[i].x;
        out_enemy[i].y = s_EncounterEnemyOffsets[i].y;
    }
    for (size_t i = 0U; i < ENTITY_SPAWN_SEARCH_COUNT; ++i)
    {
        out_spawn[i].x = s_EncounterSpawnOffsets[i].x;
        out_spawn[i].y = s_EncounterSpawnOffsets[i].y;
    }
}

static int TestAbilityCategoryMap(int ability_id);

static int TestReinforcementPlacementLogic(void)
{
    ReinforcementOffset enemy_offsets[ENCOUNTER_ENEMY_OFFSET_COUNT];
    ReinforcementStep spawn_offsets[ENTITY_SPAWN_SEARCH_COUNT];
    FillPlacementTables(enemy_offsets, spawn_offsets);

    // 1. Three large Orcs (reach=2): existing Orc + 2 reinforcements must all clear each other.
    {
        const ReinforcementFootprint obstacles[1] = {{TO_COORD(18), TO_COORD(10), 2U, 0U}};
        const ReinforcementFootprint party[2] = {
            {TO_COORD(10), TO_COORD(10), 1U, 0U}, // Garr
            {TO_COORD(10), TO_COORD(12), 0U, 0U}, // Ryu
        };
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 2,
            .spawn_reach = 2U,
            .spawn_height = 48U,
            .obstacles = obstacles,
            .obstacle_count = 1U,
            .party = party,
            .party_count = 2U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 2);
        for (int32_t i = 0; i < res.placed_count; ++i)
        {
            CHECK(TestFootprintsClearRetail(res.positions[i].x, res.positions[i].y, 2U,
                                            obstacles[0].x, obstacles[0].y, obstacles[0].reach));
            for (size_t p = 0U; p < 2U; ++p)
            {
                CHECK(TestFootprintsClearRetail(res.positions[i].x, res.positions[i].y, 2U,
                                                party[p].x, party[p].y, party[p].reach));
            }
            for (int32_t j = i + 1; j < res.placed_count; ++j)
            {
                CHECK(TestFootprintsClearRetail(res.positions[i].x, res.positions[i].y, 2U,
                                                res.positions[j].x, res.positions[j].y, 2U));
            }
        }
    }

    // 2. Mixed reaches (reach=0, reach=1, reach=2) + spawning reach=1 clears every footprint.
    {
        const ReinforcementFootprint obstacles[3] = {
            {TO_COORD(18), TO_COORD(10), 0U, 0U},
            {TO_COORD(16), TO_COORD(13), 1U, 0U},
            {TO_COORD(16), TO_COORD(7), 2U, 0U},
        };
        const ReinforcementFootprint party[1] = {{TO_COORD(10), TO_COORD(10), 1U, 0U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 3,
            .requested_count = 2,
            .spawn_reach = 1U,
            .spawn_height = 40U,
            .obstacles = obstacles,
            .obstacle_count = 3U,
            .party = party,
            .party_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 2);
        for (int32_t i = 0; i < res.placed_count; ++i)
        {
            for (size_t o = 0U; o < 3U; ++o)
            {
                CHECK(TestFootprintsClearRetail(res.positions[i].x, res.positions[i].y, 1U,
                                                obstacles[o].x, obstacles[o].y,
                                                obstacles[o].reach));
            }
            CHECK(TestFootprintsClearRetail(res.positions[i].x, res.positions[i].y, 1U, party[0].x,
                                            party[0].y, party[0].reach));
        }
    }

    // 3. Party clearance: Garr/Peco (reach=1) pushes spawn further than reach=0 at the same spot.
    {
        const int32_t slot = 1 + ((2 * 1) / 2); // total=2, placed_index=1
        const int32_t anchor_x = TO_COORD(10) + s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
        const int32_t anchor_y = TO_COORD(10) + s_EncounterEnemyOffsets[slot].y;
        const ReinforcementFootprint party_garr[1] = {{anchor_x, anchor_y, 1U, 0U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 1,
            .spawn_reach = 0U,
            .spawn_height = 32U,
            .obstacles = NULL,
            .obstacle_count = 0U,
            .party = party_garr,
            .party_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1);
        CHECK(TestFootprintsClearRetail(res.positions[0].x, res.positions[0].y, 0U, anchor_x,
                                        anchor_y, 1U));
    }

    // 4. All 4 scroll_dir rotations place at the exact retail rotated anchor when unobstructed.
    {
        const int32_t slot = 1 + ((2 * 1) / 2);
        const int32_t raw_x = s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
        const int32_t raw_y = s_EncounterEnemyOffsets[slot].y;
        for (uint8_t dir = 0U; dir < 4U; ++dir)
        {
            int32_t exp_x = raw_x;
            int32_t exp_y = raw_y;
            uint8_t step = dir;
            while (step != 0U)
            {
                const int32_t tmp = exp_x;
                exp_x = exp_y;
                exp_y = -tmp;
                step = (uint8_t)((step + 1U) & 0x3U);
            }
            const ReinforcementPlacementInput input = {
                .origin_x = TO_COORD(20),
                .origin_y = TO_COORD(30),
                .scroll_dir = dir,
                .existing_enemy_count = 1,
                .requested_count = 1,
                .spawn_reach = 0U,
                .spawn_height = 32U,
                .obstacles = NULL,
                .obstacle_count = 0U,
                .party = NULL,
                .party_count = 0U,
                .enemy_offsets = enemy_offsets,
                .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
                .spawn_offsets = spawn_offsets,
                .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
                .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
            };
            const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
            CHECK(res.placed_count == 1);
            CHECK(res.positions[0].x == TO_COORD(20) + exp_x);
            CHECK(res.positions[0].y == TO_COORD(30) + exp_y);
        }
    }

    // 5. Walkability from at least one party member & on-screen check are enforced.
    {
        int16_t walkable_party_x = 12;
        int32_t min_screen_x = TO_COORD(18);
        const ReinforcementFootprint party[2] = {
            {TO_COORD(10), TO_COORD(10), 0U, 0U},
            {TO_COORD(12), TO_COORD(10), 0U, 0U},
        };
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 1,
            .spawn_reach = 1U,
            .spawn_height = 32U,
            .obstacles = NULL,
            .obstacle_count = 0U,
            .party = party,
            .party_count = 2U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {&min_screen_x, TestCheckReachAll, TestWalkAll, TestOnScreenMinX, NULL},
        };
        const ReinforcementPlacementResult on_screen = Rewards_PlanReinforcementSpawns(&input);
        CHECK(on_screen.placed_count == 1);
        CHECK(on_screen.positions[0].x >= min_screen_x);

        ReinforcementPlacementInput walk_input = input;
        walk_input.callbacks.user = &walkable_party_x;
        walk_input.callbacks.can_walk_between = TestWalkOnlyFromTileX;
        walk_input.callbacks.is_footprint_on_screen = TestOnScreenAll;
        CHECK(Rewards_PlanReinforcementSpawns(&walk_input).placed_count == 1);
        walkable_party_x = 99;
        CHECK(Rewards_PlanReinforcementSpawns(&walk_input).placed_count == 0);
    }

    // 6. Full-area blocked check never force-spawns.
    {
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 3,
            .spawn_reach = 2U,
            .spawn_height = 48U,
            .obstacles = NULL,
            .obstacle_count = 0U,
            .party = NULL,
            .party_count = 0U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachNone, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 0);
    }

    // 7. Spell crit runtime hook (guaranteed 100%, consume flag, non-spell excluded).
    {
        RewardOptions opts = {
            .leveling_speed = 100,
            .zenny_multiplier = 1,
            .drop_rate_multiplier = 1,
            .item_multiplier = 1,
            .spell_crit_percent = 100,
        };
        memset(&g_Battle, 0, sizeof(g_Battle));
        memset(&g_Game, 0, sizeof(g_Game));
        memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
        Rewards_ResetRuntime();
        Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
        Rewards_SetAbilityMagicFn(NULL);
        Rewards_Configure(&opts);
        g_Battle.party_count = 1;
        g_Game.party_size = 1;
        g_Game.members[0].chr.stats.intelligence = 50;
        g_BattleEnemyBattlers[0].stats.intelligence = 50;
        g_FrameCount = 123U;
        // Category 1 = MagicAttack -> guaranteed 1.5x crit + consumed once.
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0);
        CHECK(Filter(HOOK_HIT_HP, 200, 3) == 300);
        CHECK(Rewards_ConsumeLastSpellCrit());
        CHECK(!Rewards_ConsumeLastSpellCrit());
        // Category 3 = PhysicalAttack -> excluded from spell crit.
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 3) == 0);
        CHECK(Filter(HOOK_HIT_HP, 200, 3) == 200);
        CHECK(!Rewards_ConsumeLastSpellCrit());
        // 0% disables spell crit.
        opts.spell_crit_percent = 0;
        Rewards_Configure(&opts);
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0);
        CHECK(Filter(HOOK_HIT_HP, 200, 3) == 200);
        CHECK(!Rewards_ConsumeLastSpellCrit());
        // Field step AP regen check with boosted constants (20 rate, 550 flat).
        opts.field_step_regen = 2; // 100%
        opts.field_step_regen_percent = 100;
        Rewards_Configure(&opts);
        g_Game.members[0].chr.hp = 100;
        g_Game.members[0].chr.stats.max_hp = 200;
        g_Game.members[0].chr.ap = 0;
        g_Game.members[0].chr.stats.max_ap = 100;
        for (int s = 0; s < 10; ++s)
        {
            CHECK(Event(HOOK_FIELD_STEP) == 0);
        }
        // Per step fp = (100 * 20 + 550) * 100 / 100 = 2550; over 10 steps (scale 10000) -> 2 AP
        // (vs old 15/400 -> 1900/step -> 1 AP in 10 steps).
        CHECK(g_Game.members[0].chr.ap == 2);
        Rewards_SetAbilityCategoryFn(NULL);
        Rewards_ResetRuntime();
    }
    // 8. Spell crit visual plays exact caster SE bank (0x0303/0x0403/0x0503) without mutating
    // g_Game.current, skips party voice for enemies and invalid bank slots, and always flashes.
    {
        memset(&g_Battle, 0, sizeof(g_Battle));
        memset(&g_Game, 0, sizeof(g_Game));
        PartyMember sentinel_actor;
        memset(&sentinel_actor, 0, sizeof(sentinel_actor));
        g_Game.current = &sentinel_actor;
        const uint8_t banks[3] = {2U, 0U, 1U};
        const uint16_t expected_se[3] = {0x0503U, 0x0303U, 0x0403U};
        for (int slot = 0; slot < 3; ++slot)
        {
            g_Game.members[slot].script_section.value = banks[slot];
            g_Battle.active_battler = (u8)slot;
            s_se_play_calls = 0;
            s_last_se_id = 0U;
            s_crit_flash_calls = 0;
            CheatTriggerSpellCritVisual(slot);
            CHECK(s_se_play_calls == 1);
            CHECK(s_last_se_id == expected_se[slot]);
            CHECK(s_crit_flash_calls == 1);
            CHECK(g_Game.current == &sentinel_actor);
        }
        // Invalid bank_slot >= 3 skips SND_SEPlay but still flashes.
        g_Game.members[0].script_section.value = 3U;
        g_Battle.active_battler = 0U;
        s_se_play_calls = 0;
        s_crit_flash_calls = 0;
        CheatTriggerSpellCritVisual(0);
        CHECK(s_se_play_calls == 0);
        CHECK(s_crit_flash_calls == 1);
        // Enemy caster (actor >= 3) skips party voice but still flashes.
        g_Battle.active_battler = 3U;
        s_se_play_calls = 0;
        s_crit_flash_calls = 0;
        CheatTriggerSpellCritVisual(3);
        CHECK(s_se_play_calls == 0);
        CHECK(s_crit_flash_calls == 1);
        CHECK(g_Game.current == &sentinel_actor);
        g_Game.current = NULL;
    }
    // 9. Spell crit voice fires immediately on cast SE (HOOK_SE_PLAY) and never replays at impact;
    // impact (HOOK_HIT_HP) triggers only the screen flash and still applies the pre-rolled 1.5x
    // crit.
    {
        RewardOptions opts = {0};
        opts.spell_crit_percent = 100;
        memset(&g_Battle, 0, sizeof(g_Battle));
        memset(&g_Game, 0, sizeof(g_Game));
        memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
        Rewards_ResetRuntime();
        Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
        Rewards_SetAbilityMagicFn(NULL);
        Rewards_SetSpellCritVoiceFn(CheatPlaySpellCritVoice);
        Rewards_SetSpellCritFlashFn(CheatTriggerSpellCritFlash);
        Rewards_Configure(&opts);
        g_GameMode = GAME_MODE_BATTLE;
        g_Battle.party_count = 1;
        g_Battle.round = 2;
        g_Battle.active_battler = 0U;
        g_Battle.action_type = BATTLE_ACTION_ABILITY;
        g_Battle.action_id = 1;
        g_Battle.target = 3;
        g_Game.party_size = 1;
        g_Game.members[0].script_section.value = 1U;
        g_Game.members[0].chr.stats.intelligence = 50;
        g_BattleEnemyBattlers[0].type = 1U;
        g_BattleEnemyBattlers[0].hp = 500;
        g_BattleEnemyBattlers[0].stats.intelligence = 50;
        s_se_play_calls = 0;
        s_last_se_id = 0U;
        s_crit_flash_calls = 0;
        CHECK(Event(HOOK_SE_PLAY, 0x0405) == 0);
        CHECK(s_se_play_calls == 1);
        CHECK(s_last_se_id == 0x0403U);
        CHECK(s_crit_flash_calls == 0);
        // Second SE replay for the same cast must not duplicate voice.
        CHECK(Event(HOOK_SE_PLAY, 0x0405) == 0);
        CHECK(s_se_play_calls == 1);
        // Impact applies pre-rolled 1.5x crit and flashes ONLY (zero delayed voice call).
        s_se_play_calls = 0;
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0);
        CHECK(Filter(HOOK_HIT_HP, 200, 3) == 300);
        CHECK(Rewards_ConsumeLastSpellCrit());
        CHECK(s_se_play_calls == 0);
        CHECK(s_crit_flash_calls == 1);
        Rewards_SetSpellCritVoiceFn(NULL);
        Rewards_SetSpellCritFlashFn(NULL);
        Rewards_SetAbilityCategoryFn(NULL);
        Rewards_ResetRuntime();
    }
    return 0;
}

static int TestAbilityCategoryMap(int ability_id)
{
    switch (ability_id)
    {
    case 1:
        return CALC_VALUE_MAGIC_ATTACK;
    case 2:
        return CALC_VALUE_BREATH;
    case 3:
        return CALC_VALUE_PHYSICAL_ATTACK;
    case 4:
        return CALC_VALUE_UTILITY;
    case 5:
        return CALC_VALUE_HYBRID_PHYSICAL;
    default:
        return CALC_VALUE_MAGIC_ATTACK;
    }
}

static int TestEnemyAbilityAndHealScaling(void)
{
    RewardOptions options = {
        .leveling_speed = 100,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .monster_level_scaling = 6,
        .monster_level_offset = 0,
        .monster_level_target = 40,
    };
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    Rewards_ResetRuntime();
    Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
    Rewards_SetAbilityMagicFn(NULL);
    Rewards_Configure(&options);

    g_Battle.party_count = 1;
    g_Game.party_size = 1;
    g_Game.members[0].chr.level = 10;

    // Enemy slot 0 (combatant index 3) scaled from L10 -> L40.
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 0, 0, 42) == 40);

    // Magic scales up with enemy level; breath, physical, hybrid, and utility are NOT doubled.
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) > 150);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 2) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) == 100);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 4) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) == 100);

    // PWR-derived physical and hybrid-physical attacks are NOT double-scaled.
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 3) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) == 100);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 5) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) == 100);

    // Enemy heal scales magnitude and preserves sign (even with healing_int_scaling == 0).
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 1) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 100, 3, 0) > 150);
    CHECK(Filter(HOOK_HEAL_AMOUNT, -100, 3, 0) < -150);

    // Off leaves enemy abilities and heals untouched.
    options.monster_level_scaling = 0;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) == 100);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 1) == 0);
    CHECK(Filter(HOOK_HEAL_AMOUNT, 100, 3, 0) == 100);

    Rewards_SetAbilityCategoryFn(NULL);
    Rewards_ResetRuntime();
    return 0;
}

static int s_rebuild_stats_calls = 0;

static void TestRebuildStatsSpy(Character* target)
{
    ++s_rebuild_stats_calls;
    if (target != NULL && target->fatigue == 0U && target->stats.max_hp < 400)
    {
        target->stats.max_hp = 400;
        target->stats.willpower = 20;
    }
}

static bool TestFrostAndHealAbilityInfo(int ability_id, CalcAbilityInfo* out)
{
    if (out == NULL)
    {
        return false;
    }
    if (ability_id == ABILITY_FROST_STRIKE)
    {
        out->category = CALC_VALUE_HYBRID_PHYSICAL;
        out->flags = ABILITY_FLAG_DAMAGE;
        out->primary_stat = CALC_SOURCE_POWER;
        out->secondary_stat = CALC_SOURCE_INTELLIGENCE;
        return true;
    }
    if (ability_id == ABILITY_HEAL)
    {
        out->category = CALC_VALUE_HEAL;
        out->flags = ABILITY_FLAG_HEAL;
        out->primary_stat = CALC_SOURCE_INTELLIGENCE;
        out->secondary_stat = CALC_SOURCE_NONE;
        return true;
    }
    if (ability_id == ABILITY_SNOOZE)
    {
        out->category = CALC_VALUE_STATUS;
        out->flags = ABILITY_FLAG_STATUS | ABILITY_FLAG_HEAL;
        out->primary_stat = CALC_SOURCE_INTELLIGENCE;
        out->secondary_stat = CALC_SOURCE_NONE;
        return true;
    }
    return false;
}

static int TestAllMechanicsScalingAndLifecycle(void)
{
    RewardOptions opts = {
        .leveling_speed = 100,
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .fish_multiplier = 1,
        .encounter_rate_percent = 100,
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .fairy_speed = 1,
    };
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    Rewards_ResetRuntime();
    Rewards_Configure(&opts);

    // 100% vanilla parity when Off / 0% / 100% / 1x
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 999;
    g_Game.members[0].chr.stats.max_ap = 500;
    g_Game.members[0].chr.stats.intelligence = 150;
    CHECK(Filter(HOOK_EQUIP_REGEN, 1, CHAR_ID_RYU_ADULT, 2, 1) == 1);
    CHECK(Filter(HOOK_FLOOR_DAMAGE, 10, CHAR_ID_RYU_ADULT) == 10);
    CHECK(Filter(HOOK_INN_COST, 200, 1) == 200);
    CHECK(Filter(HOOK_CASINO_PAYOUT, 500, 0) == 500);
    CHECK(Filter(HOOK_FAIRY_BUILD_POWER, 4, 10) == 4);
    CHECK(Filter(HOOK_FISHING_BITE_CHANCE, 3, 0) == 3);

    // Combat action lifecycle: HOOK_HIT_HP must NOT clear active action before HOOK_HIT_AP!
    opts.healing_int_scaling = 100;
    opts.magic_int_scaling = 100;
    Rewards_Configure(&opts);
    g_Game.members[1].chr.stats.max_hp = 2000;
    g_Game.members[1].chr.stats.max_ap = 2000;
    g_Game.members[1].chr.hp = 1800;
    g_Game.members[1].chr.ap = 1000;
    CHECK(Event(HOOK_ITEM_USE, 0, 1, ITEM_CATEGORY_ITEM, 5) == 0);
    CHECK(Filter(HOOK_HIT_HP, -100, 1) < -100);
    CHECK(Filter(HOOK_HIT_AP, -50, 1) < -50);
    // Turn end clears active action
    CHECK(Event(HOOK_TURN_END, 0) == 0);
    CHECK(Filter(HOOK_HIT_AP, -50, 1) == -50);

    // Offensive item scales with user INT; enemy AP drain scales with dampened INT
    CHECK(Event(HOOK_ITEM_USE, 0, 3, ITEM_CATEGORY_ITEM, 9) == 0);
    CHECK(Filter(HOOK_HIT_HP, 200, 3) > 200);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 78) == 0);
    CHECK(Filter(HOOK_HIT_AP, 100, 3) > 100);

    // Equipment regen, floor hazard, inn, casino (no double-multiply!), fairy, fishing bite
    opts.field_step_regen = 2;
    opts.field_step_regen_percent = 100;
    opts.monster_level_scaling = 3;
    opts.shop_buy_percent = 150;
    opts.zenny_multiplier = 3;
    opts.fairy_speed = 4;
    opts.fish_multiplier = 3;
    g_Game.members[0].chr.stats.max_hp = 2500;
    Rewards_Configure(&opts);
    CHECK(Filter(HOOK_EQUIP_REGEN, 1, CHAR_ID_RYU_ADULT, 2, 1) > 1);
    CHECK(Filter(HOOK_FLOOR_DAMAGE, 20, CHAR_ID_RYU_ADULT) > 20);
    CHECK(Filter(HOOK_INN_COST, 200, 1) == 300);
    CHECK(Filter(HOOK_CASINO_PAYOUT, 500, 0) == 1500);
    CHECK(Filter(HOOK_REWARD_ZENNY, 1500, SOURCE_CASINO) == 1500);
    CHECK(Filter(HOOK_FAIRY_BUILD_POWER, 4, 10) == 16);
    CHECK(Filter(HOOK_FISHING_BITE_CHANCE, 7, 0) == 16);

    // Post-battle recovery & Cleanse: defer until WriteBackComplete (4) so retail EXP KO checks
    // and Battle_WriteBackParty run first; clear all negative bits, fatigue, party_flags bit 0x04,
    // stale status visuals, and field union flags safely on field return.
    s_rebuild_stats_calls = 0;
    Rewards_SetRebuildStatsFn(&TestRebuildStatsSpy);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.outcome.result = 0;
    opts.post_battle_recovery = 1; // Cleanse
    Rewards_Configure(&opts);
    g_Battle.party_count = 1;
    g_Game.members[0].character_index = 0;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.hp = 0;
    g_Game.members[0].chr.fatigue = 5;
    g_Game.members[0].chr.party_flags = PARTY_FLAG_JOINED | 0x04U;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.status =
        (u16)(STATUS_AILMENT_MASK | STATUS_UNK_0 | STATUS_UNK_1 | STATUS_KO);
    g_SaveData.characters[0] = g_Game.members[0].chr;
    // Benched joined character
    g_SaveData.characters[1].character_id = CHAR_ID_NINA_ADULT;
    g_SaveData.characters[1].party_flags = PARTY_FLAG_JOINED | 0x04U;
    g_SaveData.characters[1].hp = 300;
    g_SaveData.characters[1].fatigue = 4;
    g_SaveData.characters[1].stats.max_hp = 200;
    g_SaveData.characters[1].status = (u16)(STATUS_UNK_0 | STATUS_LOW_HP);
    // Defeat (result == 2 followed by result == 4) leaves everything untouched
    CHECK(Event(HOOK_BATTLE_END, 2) == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_UNK_0) != 0 && s_rebuild_stats_calls == 0);
    // Direct BATTLE_RESULT_DEFEAT at result == 4 also blocks recovery
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_UNK_0) != 0 && s_rebuild_stats_calls == 0);
    g_Battle.outcome.result = 0;

    // Victory (result == 1) MUST preserve STATUS_KO & ailments until result == 4 writeback
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_KO) != 0);
    CHECK((g_Game.members[0].chr.status & STATUS_UNK_0) != 0);
    CHECK(s_rebuild_stats_calls == 0);
    // After writeback (result == 4), Cleanse runs once per unique character
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK((g_Game.members[0].chr.status & (STATUS_AILMENT_MASK | STATUS_UNK_0 | STATUS_UNK_1)) ==
          0);
    CHECK((g_Game.members[0].chr.status & STATUS_KO) != 0 && g_Game.members[0].chr.hp == 0);
    CHECK((g_Game.members[0].chr.party_flags & 0x04U) != 0); // KO stays KO in Cleanse
    CHECK(g_Game.members[0].chr.fatigue == 0 && g_Game.members[0].chr.stats.max_hp == 400);
    CHECK(g_SaveData.characters[1].status == 0 && g_SaveData.characters[1].fatigue == 0);
    CHECK((g_SaveData.characters[1].party_flags & 0x04U) == 0);
    CHECK(s_rebuild_stats_calls == 2); // once per unique character!

    // Revive (mode 2) keeps STATUS_KO at result == 1, then restores to 1 HP + clears KO/0x04 at
    // result == 4 while preserving unrelated ailments like STATUS_POISONED.
    opts.post_battle_recovery = 2;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.status |= STATUS_POISONED;
    g_Game.members[0].chr.willpower = 0;
    g_SaveData.characters[0].status |= STATUS_POISONED;
    g_SaveData.characters[0].willpower = 0;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_KO) != 0 && g_Game.members[0].chr.hp == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 1 && (g_Game.members[0].chr.status & STATUS_KO) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_POISONED) != 0);
    CHECK((g_Game.members[0].chr.party_flags & 0x04U) == 0);
    CHECK(g_Game.members[0].chr.willpower == 20);

    // Direct Escape (result == 4 without prior 1/3) + shifted Dragon-form character_id + field
    // union flags cleared on transition to GAME_MODE_FIELD.
    opts.post_battle_recovery = 1;
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    g_Game.members[0].character_index = 0;
    g_Game.members[0].chr.character_id = CHAR_ID_WHELP; // shifted during Dragon form
    g_Game.members[0].chr.stats.max_hp = 400;
    g_Game.members[0].chr.hp = 200;
    g_Game.members[0].chr.status = STATUS_AILMENT_MASK | STATUS_UNK_0 | STATUS_UNK_1;
    g_Game.members[0].chr.fatigue = 3;
    g_Game.members[0].chr.party_flags = PARTY_FLAG_JOINED | 0x04U;
    g_Game.members[0].status_counter = 5;
    g_Game.members[0].palette_fade = 2;
    g_Game.members[0].u.field.flags = 0x0A;
    g_Game.members[0].u.field.countdown = 0x28;
    g_SaveData.characters[0].character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[0].stats.max_hp = 400;
    g_SaveData.characters[0].hp = 200;
    g_SaveData.characters[0].status = STATUS_AILMENT_MASK | STATUS_UNK_0 | STATUS_UNK_1;
    g_SaveData.characters[0].fatigue = 3;
    g_SaveData.characters[0].party_flags = PARTY_FLAG_JOINED | 0x04U;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0); // Escape directly calls WriteBackParty -> 4
    CHECK(g_Game.members[0].chr.status == 0 && g_Game.members[0].chr.fatigue == 0 &&
          g_Game.members[0].status_counter == 0 && g_Game.members[0].palette_fade == 0);
    CHECK((g_Game.members[0].chr.party_flags & 0x04U) == 0);
    CHECK(g_SaveData.characters[0].status == 0 && g_SaveData.characters[0].fatigue == 0 &&
          (g_SaveData.characters[0].party_flags & 0x04U) == 0);
    g_GameMode = GAME_MODE_FIELD;
    CHECK(Event(HOOK_FRAME_TICK) == 0);
    CHECK(g_Game.members[0].u.field.flags == 0 && g_Game.members[0].u.field.countdown == 0);

    // Scripted Battle_EndToArea (3 -> 4) waits for 4 and recovers once.
    g_GameMode = GAME_MODE_BATTLE;
    g_Game.members[0].chr.status = STATUS_CONFUSED | STATUS_SILENCED | STATUS_SLEEPING;
    g_Game.members[0].chr.fatigue = 2;
    g_SaveData.characters[0].status = STATUS_CONFUSED | STATUS_SILENCED | STATUS_SLEEPING;
    g_SaveData.characters[0].fatigue = 2;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 3) == 0);
    CHECK((g_Game.members[0].chr.status & STATUS_CONFUSED) != 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.status == 0 && g_Game.members[0].chr.fatigue == 0);
    CHECK(g_SaveData.characters[0].status == 0 && g_SaveData.characters[0].fatigue == 0);

    // Fallback defensive flush via HOOK_FIELD_STEP if returning to field without result == 4.
    g_GameMode = GAME_MODE_BATTLE;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    g_Game.members[0].chr.status = STATUS_BLIND | STATUS_PARALYZED;
    g_Game.members[0].chr.fatigue = 1;
    g_SaveData.characters[0].status = STATUS_BLIND | STATUS_PARALYZED;
    g_SaveData.characters[0].fatigue = 1;
    g_GameMode = GAME_MODE_FIELD;
    CHECK(Event(HOOK_FIELD_STEP) == 0);
    CHECK(g_Game.members[0].chr.status == 0 && g_Game.members[0].chr.fatigue == 0);
    CHECK(g_SaveData.characters[0].status == 0 && g_SaveData.characters[0].fatigue == 0);

    // Sticky always_run latch restores original g_SaveData.auto_run when disabled.
    g_SaveData.auto_run = 0;
    opts.always_run = 1;
    Rewards_Configure(&opts);
    CHECK(g_SaveData.auto_run == 1);
    opts.always_run = 0;
    Rewards_Configure(&opts);
    CHECK(g_SaveData.auto_run == 0);

    // Field step regen: clears STATUS_LOW_HP above max_hp/4, skips STATUS_KO even if hp > 0,
    // and syncs via ResolveSavedCharacterForSlot (including CHAR_ID_WHELP shifted form).
    opts.field_step_regen = 3; // strong
    opts.field_step_regen_percent = 200;
    Rewards_Configure(&opts);
    g_Game.party_size = 2;
    g_Game.members[0].character_index = 0;
    g_Game.members[0].chr.character_id = CHAR_ID_WHELP;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.hp = 50; // exactly max_hp / 4
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.ap = 50;
    g_Game.members[0].chr.status = STATUS_LOW_HP;
    g_SaveData.characters[0].character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[0].stats.max_hp = 200;
    g_SaveData.characters[0].hp = 50;
    g_SaveData.characters[0].status = STATUS_LOW_HP;
    // Slot 1 has stale nonzero HP with STATUS_KO: must NOT regen
    g_Game.members[1].character_index = 1;
    g_Game.members[1].chr.character_id = CHAR_ID_NINA_ADULT;
    g_Game.members[1].chr.stats.max_hp = 200;
    g_Game.members[1].chr.hp = 20;
    g_Game.members[1].chr.status = STATUS_KO;
    g_SaveData.characters[1].character_id = CHAR_ID_NINA_ADULT;
    g_SaveData.characters[1].stats.max_hp = 200;
    g_SaveData.characters[1].hp = 20;
    g_SaveData.characters[1].status = STATUS_KO;
    CHECK(Event(HOOK_FIELD_STEP) == 0);
    CHECK(g_Game.members[0].chr.hp > 50);
    CHECK((g_Game.members[0].chr.status & STATUS_LOW_HP) == 0);
    CHECK(g_SaveData.characters[0].hp == g_Game.members[0].chr.hp);
    CHECK((g_SaveData.characters[0].status & STATUS_LOW_HP) == 0);
    CHECK(g_Game.members[1].chr.hp == 20 && (g_Game.members[1].chr.status & STATUS_KO) != 0);

    // Menu heal regression: g_SaveData is canonical on the field; stale g_Game.members must never
    // overwrite a menu/inn/camp heal back down on HOOK_FIELD_STEP.
    g_SaveData.characters[0].stats.max_hp = 100;
    g_SaveData.characters[0].hp = 100;
    g_SaveData.characters[0].stats.max_ap = 60;
    g_SaveData.characters[0].ap = 60;
    g_SaveData.characters[0].status = 0;
    g_Game.members[0].chr.stats.max_hp = 100;
    g_Game.members[0].chr.hp = 30;
    g_Game.members[0].chr.stats.max_ap = 60;
    g_Game.members[0].chr.ap = 10;
    g_Game.members[0].chr.status = STATUS_LOW_HP;
    // Menu revive regression: g_SaveData revived member with stale KO in g_Game.members must keep
    // revived HP and clear KO on the mirrored member record.
    g_SaveData.characters[1].stats.max_hp = 200;
    g_SaveData.characters[1].hp = 50;
    g_SaveData.characters[1].stats.max_ap = 80;
    g_SaveData.characters[1].ap = 40;
    g_SaveData.characters[1].status = 0;
    g_Game.members[1].chr.stats.max_hp = 200;
    g_Game.members[1].chr.hp = 0;
    g_Game.members[1].chr.stats.max_ap = 80;
    g_Game.members[1].chr.ap = 0;
    g_Game.members[1].chr.status = STATUS_KO;
    CHECK(Event(HOOK_FIELD_STEP) == 0);
    CHECK(g_SaveData.characters[0].hp == 100 && g_Game.members[0].chr.hp == 100);
    CHECK(g_SaveData.characters[0].ap == 60 && g_Game.members[0].chr.ap == 60);
    CHECK(g_SaveData.characters[1].hp >= 50 &&
          g_Game.members[1].chr.hp == g_SaveData.characters[1].hp);
    CHECK((g_Game.members[1].chr.status & STATUS_KO) == 0);

    // Frost Strike (ability_id = 49, HybridPhysical): normal, weak, resist, immune, absorb, and
    // Dragon Tier; enemy damage never amplified above 100%, and absorb (< 0) MUST NOT route
    // through ScaleHealAmount / triage / BossDragonTrialMult.
    Rewards_ResetRuntime();
    Rewards_SetAbilityInfoFn(&TestFrostAndHealAbilityInfo);
    opts = (RewardOptions){
        .zenny_multiplier = 1,
        .drop_rate_multiplier = 1,
        .item_multiplier = 1,
        .magic_int_scaling = 200,
        .skill_pwr_scaling = 200,
        .healing_int_scaling = 200,
        .world_tier = 3, // Dragon Tier high pressure
        .difficulty_scaling_mode = 2,
        .scaling_curve = 2, // Modern
    };
    Rewards_Configure(&opts);
    g_Battle.party_count = 1;
    g_Game.members[0].character_index = 0;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.level = 30;
    g_Game.members[0].chr.hp = 10; // low HP triggers triage urgency if misrouted!
    g_Game.members[0].chr.stats.max_hp = 400;
    g_Game.members[0].chr.stats.power = 50;
    g_Game.members[0].chr.stats.defense = 50;
    g_Game.members[0].chr.stats.intelligence = 50;
    g_BattleEnemyBattlers[0].type = 1;
    g_BattleEnemyBattlers[0].level = 30;
    g_BattleEnemyBattlers[0].stats.max_hp = 1000;
    g_BattleEnemyBattlers[0].stats.power = 200;
    g_BattleEnemyBattlers[0].stats.defense = 50;
    g_BattleEnemyBattlers[0].stats.intelligence = 150;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    // Enemy slot 3 uses Frost Strike (id 49) on party slot 0
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, ABILITY_FROST_STRIKE) == 0);
    CHECK(Filter(HOOK_HIT_HP, 100, 0) <= 100); // normal: capped <= 100%
    CHECK(Filter(HOOK_HIT_HP, 200, 0) <= 200); // weak: capped <= 100%
    CHECK(Filter(HOOK_HIT_HP, 50, 0) <= 50); // resist: capped <= 100%
    CHECK(Filter(HOOK_HIT_HP, 0, 0) == 0); // immune: untouched
    CHECK(Filter(HOOK_HIT_HP, -100, 0) == -100); // absorb: NOT amplified by heal/triage/DragonTier!

    // Healing sign parity: HandleHealAmountHook (value > 0) matches ApplyAbilityHitHpScaling
    // (CALC_VALUE_HEAL with value < 0), and heal_scaled_in_hook skips double-scaling.
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.stats.intelligence = 120;
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0);
    const int64_t hit_heal_only = Filter(HOOK_HIT_HP, -100, 0);
    CHECK(hit_heal_only < -100);
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0);
    const int64_t hook_heal_pos = Filter(HOOK_HEAL_AMOUNT, 100, 0, 0);
    CHECK(hook_heal_pos == -hit_heal_only);
    CHECK(Filter(HOOK_HIT_HP, -hook_heal_pos, 0) == -hook_heal_pos); // no double-scaling!

    // Heal-on-undead: HOOK_HEAL_AMOUNT with negative value marks target scaled so HOOK_HIT_HP > 0
    // is never scaled a second time.
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, ABILITY_HEAL) == 0);
    const int64_t undead_heal_dmg = Filter(HOOK_HEAL_AMOUNT, -100, 3, 0);
    CHECK(Filter(HOOK_HIT_HP, -undead_heal_dmg, 3) == -undead_heal_dmg);

    // Guaranteed full heals / revives (-value >= max_hp) stay unshrunk under negative scaling.
    opts.healing_int_scaling = -50;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.stats.max_hp = 500;
    CHECK(Event(HOOK_ITEM_USE, 0, 0, ITEM_CATEGORY_ITEM, 1) == 0);
    CHECK(Filter(HOOK_HIT_HP, -500, 0) == -500);
    CHECK(Filter(HOOK_HIT_HP, -10000, 0) == -10000);
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0);
    CHECK(Filter(HOOK_HIT_HP, -500, 0) == -500);
    opts.healing_int_scaling = 125;
    Rewards_Configure(&opts);

    // Snooze (CAT_STATUS | ABILITY_FLAG_HEAL): negative HP still routes into ScaleHealAmount
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_SNOOZE) == 0);
    CHECK(Filter(HOOK_HIT_HP, -20, 0) < -20);

    // Offensive elemental item absorbed (actor=0 -> enemy=3, value < 0) is NOT boosted as HealHp
    CHECK(Event(HOOK_ITEM_USE, 0, 3, ITEM_CATEGORY_ITEM, 9) == 0);
    CHECK(Filter(HOOK_HIT_HP, -100, 3) == -100);
    // Same-team item flagged ITEM_TARGET_ENEMY_DEFAULT with value < 0 is also NOT boosted
    g_Items[10].flags = ITEM_TARGET_ENEMY_DEFAULT;
    CHECK(Event(HOOK_ITEM_USE, 0, 0, ITEM_CATEGORY_ITEM, 10) == 0);
    CHECK(Filter(HOOK_HIT_HP, -100, 0) == -100);
    g_Items[10].flags = 0;

    // AP cost curve multiplier clamps to u8 kApCostCeiling (255), never wrapping
    opts.ap_cost_percent = 300;
    opts.dragon_ap_percent = 300;
    opts.scaling_curve = 3; // Tactical (ap_cost_mult > 1.0)
    Rewards_Configure(&opts);
    CHECK(Filter(HOOK_AP_COST, 255) == 255);
    CHECK(Filter(HOOK_DRAGON_AP_COST, 255) == 255);

    // Non-item AP restore MUST NOT get HP triage urgency boost from low target HP
    // (keep caster slot 1 at full HP so caster comeback bonus does not confound target triage)
    g_Battle.party_count = 2;
    g_Game.members[1].chr.hp = 400;
    g_Game.members[1].chr.stats.max_hp = 400;
    g_Game.members[1].chr.stats.intelligence = 120;
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.stats.max_hp = 400;
    CHECK(Event(HOOK_ABILITY_USE, 1, 0, ABILITY_SNOOZE) == 0);
    const int64_t ap_low_hp = Filter(HOOK_HIT_AP, -50, 0);
    g_Game.members[0].chr.hp = 400;
    CHECK(Event(HOOK_ABILITY_USE, 1, 0, ABILITY_SNOOZE) == 0);
    const int64_t ap_full_hp = Filter(HOOK_HIT_AP, -50, 0);
    CHECK(ap_low_hp == ap_full_hp);

    // HOOK_GAME_LOADED resets stale runtime state (pity, director, latches, phases) while keeping
    // configured options and re-latching always_run against the newly loaded save's auto_run.
    opts.always_run = 1;
    opts.post_battle_recovery = 4;
    Rewards_Configure(&opts);
    g_SaveData.auto_run = 0;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 2) == 0); // sets defeat flag for current battle
    CHECK(Event(HOOK_GAME_LOADED) == 0);
    CHECK(g_SaveData.auto_run == 1);
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.stats.max_hp = 100;
    g_SaveData.characters[0].hp = 10;
    g_SaveData.characters[0].stats.max_hp = 100;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0); // defeat flag MUST be cleared by HOOK_GAME_LOADED
    CHECK(g_Game.members[0].chr.hp == g_Game.members[0].chr.stats.max_hp &&
          g_Game.members[0].chr.hp == 400 && g_SaveData.characters[0].hp == 400);
    opts.always_run = 0;
    Rewards_Configure(&opts);
    CHECK(g_SaveData.auto_run == 0);

    Rewards_SetAbilityInfoFn(NULL);
    Rewards_SetRebuildStatsFn(NULL);
    Rewards_ResetRuntime();
    return 0;
}

static bool TestProjectAlwaysOverlap(void* user, int32_t x, int32_t y, int16_t* out_sx,
                                     int16_t* out_sy)
{
    (void)user;
    (void)x;
    (void)y;
    *out_sx = 160;
    *out_sy = 120;
    return true;
}

static bool TestProjectFlankOnly(void* user, int32_t x, int32_t y, int16_t* out_sx, int16_t* out_sy)
{
    const int32_t anchor_y = *(const int32_t*)user;
    (void)x;
    if (y == anchor_y)
    {
        *out_sx = 160;
        *out_sy = 120;
    }
    else
    {
        *out_sx = 220;
        *out_sy = 140;
    }
    return true;
}

static int TestVisualClearanceAndCompanionFallback(void)
{
    ReinforcementOffset enemy_offsets[ENCOUNTER_ENEMY_OFFSET_COUNT];
    ReinforcementStep spawn_offsets[ENTITY_SPAWN_SEARCH_COUNT];
    FillPlacementTables(enemy_offsets, spawn_offsets);

    // (a) project_screen visual sprite overlap rejection moves spawn to a visually clear flank.
    {
        const int32_t slot = 1 + ((2 * 1) / 2);
        const int32_t anchor_x = TO_COORD(10) + s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
        int32_t anchor_y = TO_COORD(10) + s_EncounterEnemyOffsets[slot].y;
        const ReinforcementFootprint obstacles[1] = {{anchor_x + TO_COORD(6), anchor_y, 0U, 36U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 1,
            .spawn_reach = 0U,
            .spawn_height = 36U,
            .obstacles = obstacles,
            .obstacle_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {&anchor_y, TestCheckReachAll, TestWalkAll, TestOnScreenAll,
                          TestProjectFlankOnly},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1);
        CHECK(res.positions[0].y != anchor_y);
    }

    // (b) Pure-math isometric depth-axis overlap rejection without project_screen.
    {
        const int32_t slot = 1 + ((2 * 1) / 2);
        const int32_t anchor_x = TO_COORD(10) + s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
        const int32_t anchor_y = TO_COORD(10) + s_EncounterEnemyOffsets[slot].y;
        const ReinforcementFootprint obstacles[1] = {
            {anchor_x + TO_COORD(1), anchor_y + TO_COORD(1), 0U, 48U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 1,
            .spawn_reach = 0U,
            .spawn_height = 48U,
            .obstacles = obstacles,
            .obstacle_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1);
        CHECK(res.positions[0].x != anchor_x || res.positions[0].y != anchor_y);
        CHECK(TestFootprintsClearRetail(res.positions[0].x, res.positions[0].y, 0U, obstacles[0].x,
                                        obstacles[0].y, obstacles[0].reach));
    }

    // (c) Crowded large enemy (reach=2, height=56) switches to smaller Normal companion (reach=0).
    {
        const ReinforcementEnemyCandidate candidates[2] = {
            {.enemy_type = 10U, .reach = 2U, .height = 56U},
            {.enemy_type = 22U, .reach = 0U, .height = 28U},
        };
        const ReinforcementFootprint obstacles[2] = {
            {TO_COORD(18), TO_COORD(10), 2U, 56U},
            {TO_COORD(15), TO_COORD(14), 2U, 56U},
        };
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 2,
            .requested_count = 1,
            .spawn_reach = 2U,
            .spawn_height = 56U,
            .obstacles = obstacles,
            .obstacle_count = 2U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
            .candidates = candidates,
            .candidate_count = 2U,
            .large_existing_count = 2U,
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1);
        CHECK(res.enemy_types[0] == 22U);
        CHECK(res.reaches[0] == 0U);
        CHECK(res.heights[0] == 28U);
    }

    // (d) Tight max scatter bound: placed spawn stays within 5 half-tiles of a row anchor.
    {
        const int32_t slot = 1 + ((2 * 1) / 2);
        const int32_t anchor_x = TO_COORD(10) + s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
        const int32_t anchor_y = TO_COORD(10) + s_EncounterEnemyOffsets[slot].y;
        const ReinforcementFootprint obstacles[1] = {{anchor_x, anchor_y, 1U, 40U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 1,
            .spawn_reach = 0U,
            .spawn_height = 32U,
            .obstacles = obstacles,
            .obstacle_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1);
        const int32_t base_slot = (2 * 1) >> 1;
        bool within_bound = false;
        for (int32_t s = base_slot; s < base_slot + 2; ++s)
        {
            const int32_t ax = TO_COORD(10) + s_EncounterEnemyOffsets[s].x + TO_COORD(5);
            const int32_t ay = TO_COORD(10) + s_EncounterEnemyOffsets[s].y;
            const int64_t dx = (int64_t)res.positions[0].x - (int64_t)ax;
            const int64_t dy = (int64_t)res.positions[0].y - (int64_t)ay;
            const int64_t dx_half = (dx < 0 ? -dx : dx) >> 15;
            const int64_t dy_half = (dy < 0 ? -dy : dy) >> 15;
            if (dx_half <= 5 && dy_half <= 5)
            {
                within_bound = true;
            }
        }
        CHECK(within_bound);
    }

    // (e) Graceful skip (placed_count == 0) when even smaller companions visually overlap.
    {
        const ReinforcementEnemyCandidate candidates[2] = {
            {.enemy_type = 10U, .reach = 2U, .height = 56U},
            {.enemy_type = 22U, .reach = 0U, .height = 28U},
        };
        const ReinforcementFootprint obstacles[1] = {{TO_COORD(15), TO_COORD(10), 0U, 32U}};
        const ReinforcementPlacementInput input = {
            .origin_x = TO_COORD(10),
            .origin_y = TO_COORD(10),
            .scroll_dir = 0U,
            .existing_enemy_count = 1,
            .requested_count = 2,
            .spawn_reach = 2U,
            .spawn_height = 56U,
            .obstacles = obstacles,
            .obstacle_count = 1U,
            .enemy_offsets = enemy_offsets,
            .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
            .spawn_offsets = spawn_offsets,
            .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
            .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll,
                          TestProjectAlwaysOverlap},
            .candidates = candidates,
            .candidate_count = 2U,
            .large_existing_count = 1U,
        };
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 0);
    }
    return 0;
}

static void SeedKoPartyMember(unsigned slot, u8 char_id, u8 fatigue)
{
    Character chr = {0};
    chr.character_id = char_id;
    chr.hp = 0;
    chr.ap = 5;
    chr.willpower = 0;
    chr.fatigue = fatigue;
    chr.party_flags = PARTY_FLAG_JOINED | 0x04U;
    chr.stats.max_hp = 200;
    chr.stats.max_ap = 60;
    chr.stats.willpower = 20;
    chr.status = (u16)(STATUS_KO | STATUS_POISONED);
    g_SaveData.characters[slot] = chr;
    if (slot < BATTLE_PARTY_CHARACTERS_COUNT)
    {
        g_Game.members[slot].character_index = (u8)slot;
        g_Game.members[slot].chr = chr;
    }
}

static int TestReviveOnlyAllParty(void)
{
    RewardOptions opts = {.zenny_multiplier = 1,
                          .drop_rate_multiplier = 1,
                          .item_multiplier = 1,
                          .encounter_rate_percent = 100,
                          .ap_cost_percent = 100,
                          .dragon_ap_percent = 100,
                          .post_battle_recovery = 2};
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    Rewards_ResetRuntime();
    Rewards_SetRebuildStatsFn(&TestRebuildStatsSpy);
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.party_count = 1;
    g_Game.party_size = 1;
    SeedKoPartyMember(0, CHAR_ID_RYU_ADULT, 2U);
    SeedKoPartyMember(2, CHAR_ID_GARR, 3U);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    // Simulate retail Battle_WriteBackParty converting KO'd active member to 1 HP, 1 WP, fatigue+1
    g_Game.members[0].chr.hp = 1;
    g_Game.members[0].chr.willpower = 1;
    g_Game.members[0].chr.fatigue = 3U;
    g_Game.members[0].chr.status = STATUS_POISONED;
    g_Game.members[0].chr.party_flags = PARTY_FLAG_JOINED;
    g_SaveData.characters[0] = g_Game.members[0].chr;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 1 && g_Game.members[0].chr.willpower == 20);
    CHECK(g_Game.members[0].chr.fatigue == 2U && (g_Game.members[0].chr.status & STATUS_POISONED));
    CHECK(g_SaveData.characters[0].willpower == 20 && g_SaveData.characters[0].fatigue == 2U);
    CHECK(g_SaveData.characters[2].hp == 1 && g_SaveData.characters[2].willpower == 20);
    CHECK((g_SaveData.characters[2].status & STATUS_KO) == 0 &&
          (g_SaveData.characters[2].status & STATUS_POISONED) != 0);
    Rewards_SetRebuildStatsFn(NULL);
    return 0;
}

static int TestReviveCleanseAndFullAllParty(void)
{
    RewardOptions opts = {.zenny_multiplier = 1,
                          .drop_rate_multiplier = 1,
                          .item_multiplier = 1,
                          .encounter_rate_percent = 100,
                          .ap_cost_percent = 100,
                          .dragon_ap_percent = 100,
                          .post_battle_recovery = 3};
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    Rewards_ResetRuntime();
    Rewards_SetRebuildStatsFn(&TestRebuildStatsSpy);
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.party_count = 1;
    g_Game.party_size = 3;
    SeedKoPartyMember(0, CHAR_ID_RYU_ADULT, 3U);
    SeedKoPartyMember(1, CHAR_ID_NINA_ADULT, 2U);
    SeedKoPartyMember(2, CHAR_ID_GARR, 4U);
    SeedKoPartyMember(3, CHAR_ID_REI, 5U);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    for (unsigned idx = 0; idx < 4U; ++idx)
    {
        CHECK(g_SaveData.characters[idx].hp == 1 && g_SaveData.characters[idx].status == 0);
        CHECK(g_SaveData.characters[idx].fatigue == 0 &&
              g_SaveData.characters[idx].willpower == 20);
        CHECK((g_SaveData.characters[idx].party_flags & 0x04U) == 0);
    }
    opts.post_battle_recovery = 4;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.fatigue = 3U;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_SaveData.characters[0].stats.max_hp = 200;
    g_SaveData.characters[1].stats.max_hp = 200;
    g_SaveData.characters[2].stats.max_hp = 200;
    g_SaveData.characters[3].stats.max_hp = 200;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    for (unsigned idx = 0; idx < 4U; ++idx)
    {
        CHECK(g_SaveData.characters[idx].hp == 400 && g_SaveData.characters[idx].ap == 60);
        CHECK(g_SaveData.characters[idx].willpower == 20 && g_SaveData.characters[idx].status == 0);
    }
    Rewards_SetRebuildStatsFn(NULL);
    return 0;
}

static int RunDragonApStep(u16 start_ap, int32_t raw_cost, int* out_pending, int* out_count)
{
    PartyMember* m = &g_Game.members[0];
    memset(m, 0, sizeof(*m));
    m->chr.ap = start_ap;
    m->chr.hp = 100;
    m->chr.stats.max_hp = 200;
    m->chr.stats.max_ap = 100;
    *out_pending = 0;
    *out_count = 0;
    HOOK_STEP_DRAGON_AP(m->chr.ap, Filter(HOOK_DRAGON_AP_COST, raw_cost, 0, 1), *m,
                        (*out_pending = 1), *out_count, (void)0);
    return (int)m->chr.ap;
}

static int TestDragonApUpkeepNoUnderflowAndRevert(void)
{
    RewardOptions opts = {.zenny_multiplier = 1,
                          .drop_rate_multiplier = 1,
                          .item_multiplier = 1,
                          .encounter_rate_percent = 100,
                          .ap_cost_percent = 100,
                          .dragon_ap_percent = 100,
                          .battle_regen_percent = 125,
                          .explicit_zeros = 1U};
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    Rewards_ResetRuntime();
    Rewards_Configure(&opts);
    g_Battle.party_count = 1;
    int pending = 0;
    int count = 0;
    CHECK(RunDragonApStep(10U, 8, &pending, &count) == 2 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].u.turn.ap_change == 8 &&
          g_Game.members[0].u.turn.target_flags == BATTLE_HIT_AP);
    CHECK((g_Game.members[0].u.turn.target_flags & BATTLE_HIT_AP_LANDED) == 0);
    CHECK(RunDragonApStep(8U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    // Insufficient AP (7 < 8 and 0 < 8) triggers revert without u16 underflow, and skips AP regen.
    CHECK(RunDragonApStep(7U, 8, &pending, &count) == 7 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4 &&
          g_Game.members[0].sub.sub_step == 4);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    CHECK(RunDragonApStep(0U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4);
    // Zero / negative dragon_ap_percent yields 0 upkeep: no subtraction, no revert.
    opts.dragon_ap_percent = 0;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(5U, 8, &pending, &count) == 5 && pending == 0 && count == 0);
    opts.dragon_ap_percent = -10000;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(5U, 8, &pending, &count) == 5 && pending == 0 && count == 0);
    // Negative combat regen drain never underflows below 1 HP / 0 AP.
    opts.battle_regen_percent = -200;
    Rewards_Configure(&opts);
    g_Game.members[0].header.mode = 0;
    g_Game.members[0].header.step = 0;
    g_Game.members[0].chr.hp = 1U;
    g_Game.members[0].chr.ap = 0U;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    // Battle regen never ticks or revives a KO'd member or a defeated party.
    opts.battle_regen_percent = 100;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.hp = 0U;
    g_Game.members[0].chr.status = STATUS_KO;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Game.members[0].chr.hp = 50U;
    g_Game.members[0].chr.status = 0U;
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Battle.outcome.result = 0U;
    // All-party KO blocks post-battle recovery even without BATTLE_RESULT_DEFEAT (party wipe).
    opts.post_battle_recovery = 4;
    Rewards_Configure(&opts);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Battle.party_count = 2U;
    g_Game.members[0].chr.stats.max_hp = 100U;
    g_Game.members[0].chr.hp = 0U;
    g_Game.members[0].chr.status = STATUS_KO;
    g_Game.members[0].u.turn.action_flags.value = 0U;
    g_Game.members[1].chr.stats.max_hp = 100U;
    g_Game.members[1].chr.hp = 0U;
    g_Game.members[1].chr.status = STATUS_KO;
    g_Game.members[1].u.turn.action_flags.value = 0U;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 0U && g_Game.members[1].chr.hp == 0U);
    // Post-Rei story transition: Rei flagged ko+inactive (hp=0, status=0x6000, party_flags=0x02)
    // alongside living Ryu recovers Ryu without crashing or overflowing.
    g_Game.members[0].character_index = 0U;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200U;
    g_Game.members[0].chr.hp = 120U;
    g_Game.members[0].chr.status = 0U;
    g_SaveData.characters[0] = g_Game.members[0].chr;
    g_Game.members[1].character_index = 1U;
    g_Game.members[1].chr.character_id = CHAR_ID_REI;
    g_Game.members[1].chr.stats.max_hp = 180U;
    g_Game.members[1].chr.hp = 0U;
    g_Game.members[1].chr.status = 0x6000U;
    g_Game.members[1].chr.party_flags = 0x02U;
    g_SaveData.characters[1] = g_Game.members[1].chr;
    CHECK(Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 200U);
    Rewards_ResetRuntime();
    return 0;
}

int main(void)
{
    if (TestRewards() != 0 || TestLevelLock() != 0 || TestStealPityFishAndSkillNotes() != 0 ||
        TestPerCharLevelLockAndQolHooks() != 0 || TestAllRemainingHooks() != 0 ||
        TestCombatScaling() != 0 || TestAreaScaling() != 0 || TestEncounterPackScaling() != 0 ||
        TestReinforcementPlacementLogic() != 0 || TestVisualClearanceAndCompanionFallback() != 0 ||
        TestEnemyAbilityAndHealScaling() != 0 || TestReworkedRatesRngAndCurves() != 0 ||
        TestAllMechanicsScalingAndLifecycle() != 0 || TestReviveOnlyAllParty() != 0 ||
        TestReviveCleanseAndFullAllParty() != 0 || TestDragonApUpkeepNoUnderflowAndRevert() != 0)
    {
        return 1;
    }

    g_SaveData.message_speed = 2;
    g_UIPanelTasks[0].active = 1;
    g_UIPanelTasks[0].state = kDraw;
    g_UIMessageState.cursor = &s_script;
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    ApplyMessageSpeed(1);
    CHECK(g_UIMessageState.count == 6);
    ApplyMessageSpeed(2);
    CHECK(g_UIMessageState.count == 5);
    ApplyMessageSpeed(4);
    CHECK(g_UIMessageState.count == 2);

    g_UIMessageState.state = kRun;
    s_next_state = kPage;
    ApplyMessageSpeed(4);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kPage);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    ApplyMessageSpeed(0);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) != 0);

    g_UIMessageState.state = kRun;
    s_next_state = kChoiceTimer;
    g_UIMessageState.count = 9;
    ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoiceTimer);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    CHECK(g_UIMessageState.count == 9);
    g_UIMessageState.state = kChoice;
    ApplyMessageSpeed(4);
    ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoice);

    g_UIPanelTasks[0].mode = 1;
    g_UIMessageState.state = kRun;
    ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_SaveData.message_speed == 2);
    CHECK(TestVictory() == 0);
    CheatsReset();
    g_UIMessageState.flags |= FRONTEND_FLAG_ADVANCE_REQUEST;
    ApplyMessageSpeed(1);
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
    ApplyMessageSpeed(1);
    CHECK(g_UIMessageState.state == kTick && g_UIMessageState.count == 6);
    g_PadStates[0].pressed = 1;
    s_script_calls = 0;
    s_next_state = kPage;
    ApplyMessageSpeed(1);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kPage);
    g_PadStates[0].pressed = 0;
    g_UIMessageState.state = kPage;
    ApplyMessageSpeed(1);
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    g_PadStates[0].pressed = 1;
    ApplyMessageSpeed(1);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kTick);
    g_PadStates[0].pressed = 1;
    s_next_state = kPage;
    ApplyMessageSpeed(1);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kPage);
    g_PadStates[0].pressed = 0;
    g_UIPanelTasks[0].mode = 1;
    return 0;
}
