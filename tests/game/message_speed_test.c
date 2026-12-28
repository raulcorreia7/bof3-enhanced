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

#include "../../src/games/bof3/cheats/rewards.h"
#include "../../src/games/bof3/cheats/victory.h"
#include "../../src/games/bof3/formulas/calc_abilities.h"
#include "../../src/games/bof3/formulas/calc_rules.h"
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
static AreaMapBundle s_test_area_map_bundle;
static s32 s_test_area_check_reach_ok = 1;
static s32 s_test_area_can_walk_ok = 1;
static bool s_test_area_on_screen_ok = true;
u32 g_FrameCount;

void* psx_host_ptr(uint32_t address)
{
    if (address == PSX_ARENA_MAP_BUNDLE)
    {
        return &s_test_area_map_bundle;
    }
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
AreaMap g_AreaMap;
static u8 s_test_area_cell_codes[16];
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

static RewardOptions DefaultOptions(void)
{
    return (RewardOptions){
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
}

static void ResetTestWorld(void)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_AreaMap.cell_codes = s_test_area_cell_codes;
    g_AreaMapBundle.width = 16;
    g_AreaMapBundle.height = 16;
    Rewards_ResetRuntime();
}

static int TestRewards(void)
{
    RewardOptions options = DefaultOptions();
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
    CHECK(Filter(HOOK_REWARD_EXP, 1500000000, SOURCE_BATTLE) == 2000000000);
    CHECK(Filter(HOOK_DROP_CHANCE, 7, 0, 0) == 255);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 5);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_EVENT, ITEM_CATEGORY_VITAL, 2) == 1);
    options.item_multiplier = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 99);

    options = DefaultOptions();
    options.shared_training = 1;
    options.keep_fishing_lure = 1;
    Rewards_Configure(&options);
    g_SaveData.battle_count = 0;
    g_Battle.outcome.reward_exp = 30;
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_BATTLE) == 30);
    CHECK(Filter(HOOK_REWARD_EXP, 10, SOURCE_EVENT) == 10);
    CHECK(Filter(HOOK_FISHING_LURE_KEEP, 0, 0) == 1);
    options.keep_fishing_lure = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_FISHING_LURE_KEEP, 0, 0) == 0);

    options = DefaultOptions();
    options.second_wind = 1;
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
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_Game.members[0].chr.hp == 5 && g_Game.members[2].chr.hp == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 100 && g_Game.members[0].chr.ap == 20 &&
          g_Game.members[1].chr.hp == 100 && g_Game.members[2].chr.hp == 100 &&
          g_SaveData.characters[0].hp == 100 && g_SaveData.characters[2].hp == 100);

    options = DefaultOptions();
    Rewards_Configure(&options);
    s_fairy_ticks = 0;
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 0);
    options.fairy_speed = 3;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 2);
    options.fairy_speed = 1;
    options.desert_water_mode = 1;
    Rewards_Configure(&options);
    for (u16 clock = 0; clock < 2; ++clock)
    {
        g_SaveData.desert.clock = clock;
        CHECK(Filter(HOOK_DESERT_WATER, 3) == 1 + clock &&
              Filter(HOOK_DESERT_WATER, 3) == 1 + clock && Filter(HOOK_DESERT_WATER, 1) == clock);
    }
    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_DESERT_WATER, 1) == 1);
    options.desert_water_mode = 0;
    Rewards_Configure(&options);

    Rewards_ResetRuntime();
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 48 && Filter(HOOK_LEARN_CHANCE, 36, 7, 10) == 36);
    options.learn_rate_mode = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 8 && Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 4 &&
          Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 2 && Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1 &&
          Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 1);
    CHECK(Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 8 && Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 4 &&
          Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 2 && Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);
    CHECK(Event(HOOK_SKILL_LEARNED, 0, 10) == 0);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 10) == 8 && Filter(HOOK_LEARN_CHANCE, 36, 7, 11) == 1);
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
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 4 && Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 2 &&
          Filter(HOOK_LEARN_CHANCE, 48, 7, 12) == 1);
    options.learn_rate_mode = 0;
    Rewards_Configure(&options);
    return 0;
}

static int TestStealPityFishAndSkillNotes(void)
{
    RewardOptions options = DefaultOptions();
    options.item_multiplier = 5;
    options.fish_multiplier = 4;
    options.steal_rate_mode = 1;
    options.free_skill_notes = 1U;
    ResetTestWorld();
    Rewards_Configure(&options);

    // Zero rate, empty steal item, and OOB enemy_slot never advance pity
    g_BattleEnemyBattlers[2].drops[0].rate = 3;
    g_BattleEnemyBattlers[2].drops[0].item = 0;
    CHECK(Filter(HOOK_STEAL_CHANCE, 0, 0) == 0 && Filter(HOOK_STEAL_CHANCE, 16, 2) == 0 &&
          Filter(HOOK_STEAL_CHANCE, 16, 2) == 0 && Filter(HOOK_STEAL_CHANCE, 16, -1) == 16 &&
          Filter(HOOK_STEAL_CHANCE, 16, 8) == 16);

    // Pity ramp within one battle, reset on steal success, battle end, and battle start
    CHECK(Filter(HOOK_STEAL_CHANCE, 16, 0) == 16 && Filter(HOOK_STEAL_CHANCE, 16, 0) == 80 &&
          Filter(HOOK_STEAL_CHANCE, 16, 1) == 16 && Filter(HOOK_STEAL_CHANCE, 16, 0) == 160 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) == 256 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 1) == 5 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) == 16 && Filter(HOOK_STEAL_CHANCE, 16, 1) == 80 &&
          Event(HOOK_BATTLE_END, 0) == 0 && Filter(HOOK_STEAL_CHANCE, 16, 1) == 16 &&
          Filter(HOOK_STEAL_CHANCE, 16, 1) == 80 && Event(HOOK_BATTLE_START) == 0 &&
          Filter(HOOK_STEAL_CHANCE, 16, 1) == 16);

    // Stealing & fishing multipliers clamp near 99 stack cap
    g_SaveData.inventory_ids[ITEM_CATEGORY_ITEM][0] = 7;
    const u8 kCounts[4] = {95, 96, 98, 99};
    const int64_t kExpected[4] = {4, 3, 1, 5};
    for (int i = 0; i < 4; ++i)
    {
        g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = kCounts[i];
        CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_STEAL, ITEM_CATEGORY_ITEM, 7) ==
              kExpected[i]);
    }
    g_SaveData.inventory_counts[ITEM_CATEGORY_ITEM][0] = 97;
    CHECK(Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 7) == 2 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 4 &&
          Filter(HOOK_SKILL_INK_FREE, 0) == 1);
    options.free_skill_notes = 0U;
    options.fish_multiplier = 1;
    options.item_multiplier = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_SKILL_INK_FREE, 0) == 0 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 1) == 1);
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
    RewardOptions options = DefaultOptions();
    options.bench_exp_percent = 50;
    ResetTestWorld();
    Rewards_SetNextLevelExpFn(&TestNextLevelExp);
    Rewards_SetAbilityMagicFn(&TestAbilityIsMagic);

    // Out-of-bounds guards, runtime override, and Rewards_ResetRuntime retention
    options.level_lock = (1U << CHAR_INDEX_RYU) | (1U << CHAR_INDEX_WHELP);
    Rewards_Configure(&options);
    CHECK(!Rewards_LevelLocked(-1) && !Rewards_LevelLocked(CHAR_INDEX_COUNT));
    Rewards_SetLevelLocked(CHAR_INDEX_NINA, true);
    Rewards_SetLevelLocked(CHAR_INDEX_RYU, false);
    CHECK(Rewards_LevelLocked(CHAR_INDEX_NINA) && !Rewards_LevelLocked(CHAR_INDEX_RYU));
    Rewards_ResetRuntime();
    CHECK(Rewards_LevelLocked(CHAR_INDEX_RYU) && !Rewards_LevelLocked(CHAR_INDEX_NINA));

    // Per-character Level-Up Lock holds EXP at next_level - 1 across Ryu..Peco (indices 0..6)
    const int kPlayableIds[7] = {
        CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT, CHAR_ID_GARR, CHAR_ID_TEEPO,
        CHAR_ID_REI,       CHAR_ID_MOMO,       CHAR_ID_PECO,
    };
    const int kLevelUpFuncID = Rewards_CharApplyLevelUpsFuncId();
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
        CHECK(Rewards_LevelLocked(i) && Rewards_LevelLockExpCap(i) == TestNextLevelExp(i) - 1U);
        g_Game.members[0].chr.character_id = (u8)kPlayableIds[i];
        CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0);
        CHECK(Filter(HOOK_LIMIT_EXP, 9999999) == (int64_t)(TestNextLevelExp(i) - 1U));
        CHECK(CallLevelUpFunc(kLevelUpFuncID, i) == 1);
        const int unlocked = (i + 1) % 7;
        g_Game.members[0].chr.character_id = (u8)kPlayableIds[unlocked];
        CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 1 && Filter(HOOK_LIMIT_EXP, 9999999) == 9999999 &&
              CallLevelUpFunc(kLevelUpFuncID, unlocked) == 0);
    }

    // Max-level characters have no next level: lock must not cap their EXP to zero.
    Rewards_SetNextLevelExpFn(&TestMaxLevelExp);
    options.level_lock = (1U << CHAR_INDEX_RYU);
    Rewards_Configure(&options);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    CHECK(Filter(HOOK_EXP_RECIPIENT, 1, 0) == 0 &&
          Rewards_LevelLockExpCap(CHAR_INDEX_RYU) == 2000000000U &&
          Filter(HOOK_LIMIT_EXP, 5000000) == 5000000 &&
          Filter(HOOK_LIMIT_EXP, 2100000000LL) == 2000000000LL);
    Rewards_SetNextLevelExpFn(&TestNextLevelExp);

    // Bench EXP gives 0 EXP to locked bench character while unlocked gains full bench EXP
    options.level_lock = (1U << CHAR_INDEX_NINA);
    options.bench_exp_percent = 100;
    Rewards_Configure(&options);
    g_Battle.party_count = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_SaveData.characters[CHAR_INDEX_NINA].exp = 900;
    g_SaveData.characters[CHAR_INDEX_GARR].exp = 900;
    CHECK(Filter(HOOK_REWARD_EXP, 500, SOURCE_BATTLE) == 500 && Event(HOOK_BATTLE_END, 1) == 0);
    CHECK(g_SaveData.characters[CHAR_INDEX_NINA].exp == 900U &&
          g_SaveData.characters[CHAR_INDEX_GARR].exp == 1400U);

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

    // Magic INT scaling: opposed INT resistance, non-magic/heal exclusion, and 32767 cap
    memset(&g_Game, 0, sizeof(g_Game));
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_Game.members[0].chr.stats.intelligence = 200;
    g_BattleEnemyBattlers[0].stats.intelligence = 200;
    options.magic_int_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t party_magic_eq = Filter(HOOK_HIT_HP, 1000, 3);
    CHECK(party_magic_eq == 1160);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0 && Filter(HOOK_HIT_HP, 1000, 3) == 1000);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 42) == 0 && Filter(HOOK_HIT_HP, 1000, 0) == 1000);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, -500, 3) == -500);
    g_BattleEnemyBattlers[0].stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 1000, 3) < party_magic_eq);
    g_BattleEnemyBattlers[0].stats.intelligence = 200;
    g_Game.members[0].chr.stats.intelligence = 500;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 25000, 3) == 32767);

    // Shop Buy & Sell price percentages: 25%..300%, min 1, and no-arbitrage cap
    options.magic_int_scaling = 0;
    options.shop_buy_percent = 25;
    options.shop_sell_percent = 25;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 50 && Filter(HOOK_PRICE_BUY, 1) == 1 &&
          Filter(HOOK_PRICE_SELL, 200) == 50 && Filter(HOOK_PRICE_SELL, 1) == 1);
    options.shop_sell_percent = 300;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 50 && Filter(HOOK_PRICE_SELL, 200) == 50);
    options.shop_buy_percent = 300;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_PRICE_BUY, 200) == 600 && Filter(HOOK_PRICE_SELL, 200) == 600);

    Rewards_SetNextLevelExpFn(NULL);
    Rewards_SetAbilityMagicFn(NULL);
    return 0;
}

static int TestAllRemainingHooks(void)
{
    RewardOptions options = DefaultOptions();
    options.ap_cost_percent = 50;
    options.dragon_ap_percent = 25;
    options.escape_rate_mode = 1;
    options.master_penalty_mode = 1;
    options.master_level_mode = 1;
    options.master_learn_all = 1U;
    options.fishing_tension_mode = 1;
    options.field_step_regen = 3;
    options.always_run = 1U;
    ResetTestWorld();
    Rewards_Configure(&options);

    // Escape chance, master penalties/lessons, AP costs, and fishing tension
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 32 && Filter(HOOK_AP_COST, 20) == 10 &&
          Filter(HOOK_DRAGON_AP_COST, 20) == 5 && Filter(HOOK_AP_COST, 1) == 1 &&
          Filter(HOOK_DRAGON_AP_COST, 1) == 1 && Filter(HOOK_FISHING_TENSION, 100) == 150 &&
          Filter(HOOK_MASTER_LEVELS, 5) == 3 && Filter(HOOK_MASTER_TEACH_AGAIN, 0) == 1);
    g_SaveData.characters[CHAR_INDEX_RYU].level_up_modifiers[0] = -4;
    CHECK(Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 12);
    options.escape_rate_mode = 2;
    options.master_penalty_mode = 2;
    options.master_level_mode = 2;
    options.fishing_tension_mode = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 64 &&
          Filter(HOOK_LEVEL_UP, 10, CHAR_INDEX_RYU, 5, 0) == 14 &&
          Filter(HOOK_MASTER_LEVELS, 5) == 1 && Filter(HOOK_FISHING_TENSION, 100) == 200);
    options.escape_rate_mode = 3;
    options.master_penalty_mode = 3;
    options.master_level_mode = 3;
    options.fishing_tension_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ESCAPE_CHANCE, 16, 1) == 42 && Filter(HOOK_ESCAPE_CHANCE, 16, 2) == 56 &&
          Filter(HOOK_ESCAPE_CHANCE, 16, 3) == 64 &&
          Filter(HOOK_LEVEL_UP, 0, CHAR_INDEX_RYU, 5, 0) == 1 &&
          Filter(HOOK_LEVEL_UP, -2, CHAR_INDEX_RYU, 5, 0) == 1 &&
          Filter(HOOK_LEVEL_UP, 3, CHAR_INDEX_RYU, 5, 0) == 3 &&
          Filter(HOOK_MASTER_LEVELS, 5) == 4 && Filter(HOOK_MASTER_LEVELS, 1) == 1 &&
          Filter(HOOK_FISHING_TENSION, 100) == 0x7FFFFFFF);

    // Field step regen (fractional fixed-point HP/AP curves; AP recovers slower than HP) &
    // always_run
    g_Game.party_size = 1;
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 100;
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
    /* Ryu HP/AP regen, anti-sponge normal enemy regen (0.65x), infinite sentinel, and Peco */
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -5 && Filter(HOOK_TURN_REGEN_HP, 0, 0) == -6 &&
          Filter(HOOK_TURN_REGEN_AP, 0, 0) == -3 && Filter(HOOK_TURN_REGEN_HP, 0, 3) == -3 &&
          Filter(HOOK_TURN_REGEN_HP, 0, 3) == -3 && Filter(HOOK_TURN_REGEN_AP, 0, 3) == -2);
    g_BattleEnemyBattlers[1].stats.max_hp = 65535;
    g_BattleEnemyBattlers[1].stats.max_ap = 65535;
    g_BattleEnemyBattlers[1].hp = 100;
    g_BattleEnemyBattlers[1].ap = 50;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 4) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 4) == 0 &&
          Event(HOOK_BATTLE_START) == 0);
    g_Game.members[1].chr = g_Game.members[0].chr;
    g_Game.members[1].chr.character_id = CHAR_ID_PECO;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 1) == -6);

    /* Dragon AP upkeep + battle AP regen/drain synchronization */
    g_GameMode = GAME_MODE_BATTLE;
    options.dragon_ap_percent = 100;
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].u.turn.action_flags.value = BATTLER_ACTION_DRAGON_FORM;
    g_Battle.round = 1;
    g_Game.members[0].chr.ap = 2;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 5 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Battle.round = 2;
    g_Game.members[0].chr.ap = 20;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 2 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Battle.round = 3;
    g_Game.members[0].chr.ap = 20;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 2, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == -1);
    options.battle_regen_percent = -100;
    Rewards_Configure(&options);
    g_Battle.round = 4;
    g_Game.members[0].chr.ap = 6;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 6 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Battle.round = 5;
    g_Game.members[0].chr.ap = 20;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 8 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    options.dragon_ap_percent = 0;
    Rewards_Configure(&options);
    g_Battle.round = 6;
    g_Game.members[0].chr.ap = 2;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 5, 0) == 2 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    options.dragon_ap_percent = 100;
    g_Game.members[0].u.turn.action_flags.value = 0;
    g_GameMode = GAME_MODE_FIELD;
    options.dragon_ap_percent = 25;
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -5);

    options = DefaultOptions();
    Rewards_Configure(&options);
    return 0;
}

static void SetSymmetricStats(u16 pwr, u16 def, u16 agi, u16 intl)
{
    g_Game.members[0].chr.stats.power = pwr;
    g_Game.members[0].chr.stats.defense = def;
    g_Game.members[0].chr.stats.agility = agi;
    g_Game.members[0].chr.stats.intelligence = intl;
    g_BattleEnemyBattlers[0].stats.power = pwr;
    g_BattleEnemyBattlers[0].stats.defense = def;
    g_BattleEnemyBattlers[0].stats.agility = agi;
    g_BattleEnemyBattlers[0].stats.intelligence = intl;
}

static void SeedMirrorMember(unsigned slot, u8 game_char_id, u8 save_char_id, u16 max_hp, u16 hp,
                             u16 max_ap, u16 ap, u16 status, u8 fatigue, u8 party_flags)
{
    Character chr = {0};
    chr.character_id = save_char_id;
    chr.stats.max_hp = max_hp;
    chr.hp = hp;
    chr.stats.max_ap = max_ap;
    chr.ap = ap;
    chr.status = status;
    chr.fatigue = fatigue;
    chr.party_flags = party_flags;
    g_SaveData.characters[slot] = chr;
    chr.character_id = game_char_id;
    g_Game.members[slot].character_index = (u8)slot;
    g_Game.members[slot].chr = chr;
}

static int TestCombatScaling(void)
{
    RewardOptions options = DefaultOptions();
    ResetTestWorld();
    Rewards_SetAbilityMagicFn(&TestAbilityIsMagic);
    Rewards_SetAbilityCategoryFn(&TestAbilityCategory);

    // HOOK_HEAL_AMOUNT: hyperbolic INT scaling (Classic), Heal vs undead, enemy no triple-dip
    SetSymmetricStats(0, 0, 0, 110);
    options.healing_int_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0 && Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 230 &&
          Event(HOOK_ABILITY_USE, 0, 3, 10) == 0 && Filter(HOOK_HEAL_AMOUNT, 200, 3, 10) == 230 &&
          Filter(HOOK_HEAL_AMOUNT, -200, 3, 10) == -230 &&
          Filter(HOOK_HEAL_AMOUNT, 0, 1, 10) == 0 && Event(HOOK_ABILITY_USE, 3, 0, 10) == 0 &&
          Filter(HOOK_HEAL_AMOUNT, 200, 0, 10) == 200);
    SetSymmetricStats(0, 0, 0, 300);
    options.healing_int_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0 && Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 258 &&
          Event(HOOK_ABILITY_USE, 3, 3, 10) == 0 && Filter(HOOK_HEAL_AMOUNT, 200, 3, 10) == 200);

    // HOOK_DAMAGE & HOOK_HIT_HP: physical attacks/skills/breath, semantic categories, item reset
    SetSymmetricStats(150, 0, 60, 300);
    options.skill_pwr_scaling = 100;
    options.magic_int_scaling = 0;
    Rewards_Configure(&options);
    g_Game.members[0].chr.stats.max_hp = 1200;
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0 && Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 200 &&
          Filter(HOOK_HIT_HP, 200, 3) == 236 && Event(HOOK_TURN_END, 0) == 0 &&
          Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 236 && Filter(HOOK_DAMAGE, 200, 3, 0, 0) == 200 &&
          Event(HOOK_ABILITY_USE, 0, 3, 55) == 0 && Filter(HOOK_HIT_HP, 200, 3) > 200 &&
          Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 200 &&
          Event(HOOK_ABILITY_USE, 3, 0, 7) == 0 && Filter(HOOK_HIT_HP, 200, 0) == 200 &&
          Event(HOOK_ABILITY_USE, 0, 3, 7) == 0 && Event(HOOK_ITEM_USE, 0, 3, 0, 1) == 0 &&
          Filter(HOOK_HIT_HP, 200, 3) == 200);
    // Hyperbolic bounded curve at +200% setting (setting factor capped at 1.5x)
    SetSymmetricStats(250, 0, 100, 300);
    options.skill_pwr_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 7) == 0 && Filter(HOOK_HIT_HP, 200, 3) > 234 &&
          Event(HOOK_ABILITY_USE, 3, 0, 7) == 0 && Filter(HOOK_HIT_HP, 200, 0) == 200);

    // HOOK_CRIT_CHANCE & HOOK_TURN_SPEED: hyperbolic AGI scaling, clamped, +10% party edge
    SetSymmetricStats(250, 0, 120, 300);
    options.crit_agi_scaling = 100;
    options.turn_speed_scaling = 100;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 19 && Filter(HOOK_CRIT_CHANCE, 15, 0, 1) == 19 &&
          Filter(HOOK_CRIT_CHANCE, 15, 3, 0) == 17 && Filter(HOOK_CRIT_CHANCE, 0, 3, 0) == 0 &&
          Filter(HOOK_TURN_SPEED, 100, 0) == 111 && Filter(HOOK_TURN_SPEED, 100, 3) == 107);
    SetSymmetricStats(250, 0, 200, 300);
    options.crit_agi_scaling = 200;
    options.turn_speed_scaling = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_CRIT_CHANCE, 15, 0, 0) == 20 && Filter(HOOK_CRIT_CHANCE, 15, 3, 0) == 18 &&
          Filter(HOOK_CRIT_CHANCE, 95, 0, 0) <= 40 && Filter(HOOK_CRIT_CHANCE, 100, 0, 0) == 100 &&
          Filter(HOOK_TURN_SPEED, 100, 0) == 116 && Filter(HOOK_TURN_SPEED, 100, 3) == 112 &&
          Filter(HOOK_TURN_SPEED, 30000, 0) == INT16_MAX);

    // Negative scaling (-100%) across magic, healing, physical, crit, turn speed, and combat drain
    options.magic_int_scaling = -100;
    options.healing_int_scaling = -100;
    options.skill_pwr_scaling = -100;
    options.crit_agi_scaling = -100;
    options.turn_speed_scaling = -100;
    options.battle_regen_percent = -100;
    Rewards_Configure(&options);
    SetSymmetricStats(150, 100, 60, 200);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 176 &&
          Event(HOOK_ABILITY_USE, 3, 0, 42) == 0 && Filter(HOOK_HIT_HP, 200, 0) == 200);
    SetSymmetricStats(150, 0, 60, 110);
    CHECK(Event(HOOK_ABILITY_USE, 0, 1, 10) == 0 && Filter(HOOK_HEAL_AMOUNT, 200, 1, 10) == 178 &&
          Filter(HOOK_HEAL_AMOUNT, -200, 3, 10) == -178 && Event(HOOK_ABILITY_USE, 3, 0, 10) == 0 &&
          Filter(HOOK_HEAL_AMOUNT, 200, 0, 10) == 200 && Filter(HOOK_HIT_HP, -200, 0) == -200 &&
          Event(HOOK_TURN_END, 3) == 0);
    CHECK(Filter(HOOK_DAMAGE, 200, 0, 3, 0) == 172 && Filter(HOOK_DAMAGE, 200, 3, 0, 0) == 200);
    SetSymmetricStats(150, 100, 120, 100);
    CHECK(Filter(HOOK_CRIT_CHANCE, 25, 0, 0) == 23 && Filter(HOOK_CRIT_CHANCE, 25, 3, 0) == 23 &&
          Filter(HOOK_CRIT_CHANCE, 10, 0, 0) == 8 && Filter(HOOK_TURN_SPEED, 100, 0) == 93 &&
          Filter(HOOK_TURN_SPEED, 100, 3) == 93);

    // Negative combat regen (drain): zero party edge on negative setting, Peco innate bonus, floors
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.character_id = CHAR_ID_RYU_ADULT;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.ap = 50;
    g_Game.members[1].chr = g_Game.members[0].chr;
    g_Game.members[1].chr.character_id = CHAR_ID_PECO;
    g_BattleEnemyBattlers[0].stats = g_Game.members[0].chr.stats;
    g_BattleEnemyBattlers[0].hp = 100;
    g_BattleEnemyBattlers[0].ap = 50;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 5 && Filter(HOOK_TURN_REGEN_HP, 0, 0) == 5 &&
          Filter(HOOK_TURN_REGEN_HP, 0, 1) == 4 && Filter(HOOK_TURN_REGEN_HP, 0, 3) == 5 &&
          Filter(HOOK_TURN_REGEN_AP, 0, 0) == 2 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 3 &&
          Filter(HOOK_TURN_REGEN_AP, 0, 3) == 2);
    g_Game.members[0].chr.hp = 3;
    g_Game.members[0].chr.ap = 1;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 2 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 1);

    // Extreme negative (-1000%) floors >= 1; extreme positive (+1000%) caps at 32767.
    options.magic_int_scaling = -1000;
    Rewards_Configure(&options);
    SetSymmetricStats(150, 500, 120, 500);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 200, 3) > 0 &&
          Filter(HOOK_HIT_HP, 200, 3) < 200 && Event(HOOK_ABILITY_USE, 3, 0, 42) == 0 &&
          Filter(HOOK_HIT_HP, 200, 0) == 200);
    options.magic_int_scaling = 1000;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 && Filter(HOOK_HIT_HP, 20000, 3) > 20000 &&
          Filter(HOOK_HIT_HP, 30000, 3) == 32767);

    // Soft-capped combat regen with DEF=500 / INT=500 scales smoothly past the old 200 hard cap.
    options.battle_regen_percent = 100;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.ap = 10;
    g_BattleEnemyBattlers[0].hp = 10;
    g_BattleEnemyBattlers[0].ap = 10;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == -8 && Filter(HOOK_TURN_REGEN_HP, 0, 3) == -4 &&
          Filter(HOOK_TURN_REGEN_AP, 0, 0) == -4 && Filter(HOOK_TURN_REGEN_AP, 0, 3) == -4);

    Rewards_SetAbilityCategoryFn(NULL);
    Rewards_SetAbilityMagicFn(NULL);
    options = DefaultOptions();
    Rewards_Configure(&options);
    return 0;
}

static int TestAreaScaling(void)
{
    RewardOptions options = DefaultOptions();
    ResetTestWorld();
    g_Battle.party_count = 3;
    g_Game.party_size = 3;
    g_Game.members[0].chr.level = 20;
    g_Game.members[1].chr.level = 30;
    g_Game.members[2].chr.level = 10;

    // Monster level modes relative to party average P = 20
    const int kLevelTargets[5] = {18, 19, 20, 22, 24};
    for (int mode = 1; mode <= 5; ++mode)
    {
        options.monster_level_scaling = mode;
        Rewards_Configure(&options);
        CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == kLevelTargets[mode - 1]);
    }
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 24);
    options.monster_level_scaling = 6;
    options.monster_level_offset = -15;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 5);
    options.monster_level_target = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 200);
    options.monster_level_target = 255;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 255);
    options.monster_level_target = 0;
    options.monster_level_scaling = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 4);

    // Anchored ratio (L+2)/(L0+2) + low-level enemy baseline floor (EvalEnemyReferenceStat)
    CHECK(Filter(HOOK_ENEMY_STAT, 10, 0, 0, STAT_HP, 20, 4, 42) > 41 &&
          Filter(HOOK_ENEMY_STAT, 8, 0, 0, STAT_POWER, 20, 4, 42) >= 24 &&
          Filter(HOOK_ENEMY_STAT, 7, 0, 0, STAT_DEFENSE, 4, 4, 42) == 7 &&
          Filter(HOOK_ENEMY_STAT, 0, 0, 0, STAT_AGILITY, 20, 4, 42) == 0 &&
          Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_HP, 40, 4, 42) == 32767 &&
          Filter(HOOK_ENEMY_STAT, 65535, 0, 0, STAT_HP, 20, 4, 42) == 65535 &&
          Filter(HOOK_ENEMY_STAT, 20000, 0, 0, STAT_AP, 40, 4, 42) == 32767 &&
          Filter(HOOK_ENEMY_STAT, 65535, 0, 0, STAT_AP, 20, 4, 42) == 65535 &&
          Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_POWER, 20, 4, 42) == 1528 &&
          Filter(HOOK_ENEMY_STAT, 500, 0, 0, STAT_INTELLIGENCE, 20, 4, 42) == 1414 &&
          Filter(HOOK_ENEMY_STAT, 15000, 0, 0, STAT_POWER, 20, 4, 42) == 32767 &&
          Filter(HOOK_ENEMY_STAT, 5, 0, 0, STAT_AGILITY, 12, 4, 42) >= 8 &&
          Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_AP, 12, 4, 42) == 197 &&
          Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_INTELLIGENCE, 12, 4, 42) == 197 &&
          Filter(HOOK_ENEMY_STAT, 10, 0, 0, STAT_HP, 1, 25, 42) == 1 &&
          Filter(HOOK_ENEMY_STAT, 100, 0, 0, STAT_AP, 1, 25, 42) == 17 &&
          Filter(HOOK_ENEMY_STAT, 50, 0, 0, STAT_AGILITY, 1, 25, 42) == 17);

    // Area EXP & Enemy Zenny scaling (up with +10% edge, down without edge)
    options.monster_level_scaling = 2;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 27);
    options.monster_level_scaling = 5;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 41 &&
          Filter(HOOK_ENEMY_EXP, 2, 0, 0, 20, 42) == 3 &&
          Filter(HOOK_ENEMY_EXP, 2, 0, 0, 30, 42) == 1 &&
          Filter(HOOK_ENEMY_EXP, 15000, 0, 0, 1, 42) == 65535);
    options.monster_level_scaling = 2;
    Rewards_Configure(&options);
    g_BattleEnemyBattlers[0].zenny = 10;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 4, 0, 0, 42) == 19 && Event(HOOK_ENEMY_SPAWN, 0) == 0 &&
          g_BattleEnemyBattlers[0].zenny == 82);
    g_BattleEnemyBattlers[0].zenny = 100;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 40, 0, 0, 42) == 19 && Event(HOOK_ENEMY_SPAWN, 0) == 0 &&
          g_BattleEnemyBattlers[0].zenny == 33);

    // Anomalous ROM records: Dodai skipped, Drak floors baseline at L45
    g_BattleEnemyBattlers[1].enemy_id.byte.type = ENEMY_ID_DODAI_1;
    g_BattleEnemyBattlers[1].zenny = 100;
    CHECK(Filter(HOOK_ENEMY_LEVEL, 1, 1, 0, 79) == 1 &&
          Filter(HOOK_ENEMY_STAT, 2000, 1, 0, STAT_HP, 19, 1, 79) == 2000 &&
          Filter(HOOK_ENEMY_EXP, 50, 1, 0, 1, 79) == 50 && Event(HOOK_ENEMY_SPAWN, 1) == 0 &&
          g_BattleEnemyBattlers[1].zenny == 100);
    options.boss_scaling_mode = 2;
    Rewards_Configure(&options);
    g_BattleEnemyBattlers[2].enemy_id.byte.type = (u8)(ENEMY_ID_DRAK & 0xFF);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 2, 0, 125) == 19 &&
          Filter(HOOK_ENEMY_STAT, 340, 2, 0, STAT_HP, 19, 10, 125) == 142);
    g_Game.members[0].chr.level = g_Game.members[1].chr.level = g_Game.members[2].chr.level = 50;
    options.monster_level_scaling = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 2, 0, 125) == 50 &&
          Filter(HOOK_ENEMY_STAT, 100, 2, 0, STAT_HP, 50, 10, 125) >= 104);
    options.boss_scaling_mode = 0;
    options.monster_level_scaling = 0;
    options.leveling_speed = 150;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_ENEMY_EXP, 2, 0, 0, 4, 42) == 2 &&
          Filter(HOOK_REWARD_EXP, 3, SOURCE_BATTLE) == 5 &&
          Filter(HOOK_REWARD_EXP, 10, SOURCE_CHEST) == 15);
    options.leveling_speed = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 3, SOURCE_BATTLE) == 3);

    // Explicit zero values must never divide by zero.
    options = (RewardOptions){.explicit_zeros = 1};
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_REWARD_EXP, 100, SOURCE_BATTLE) == 0 &&
          Filter(HOOK_REWARD_ZENNY, 100, SOURCE_BATTLE) == 0 &&
          Filter(HOOK_DROP_CHANCE, 100, 0, 0) == 0 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_CHEST, ITEM_CATEGORY_ITEM, 3) == 0 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 5, SOURCE_FISHING, ITEM_CATEGORY_ITEM, 3) == 0 &&
          Filter(HOOK_AP_COST, 20) == 0 && Filter(HOOK_DRAGON_AP_COST, 20) == 0 &&
          Filter(HOOK_PRICE_BUY, 500) == 50 && Filter(HOOK_PRICE_SELL, 250) == 25);
    s_fairy_ticks = 0;
    CHECK(Event(HOOK_FAIRY_TICK) == 0 && s_fairy_ticks == 0);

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
    RewardOptions options = DefaultOptions();
    options.learn_rate_percent = 100;
    options.steal_rate_percent = 100;
    options.escape_rate_percent = 100;
    options.max_level = 99;
    options.explicit_zeros = 1U;
    ResetTestWorld();

    // Modern (Smooth): monotonic light smoothing across retries, resets on reward
    options.rng_mode = 1;
    Rewards_Configure(&options);
    const int64_t l1 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    const int64_t l2 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    const int64_t l3 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    const int64_t l4 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    const int64_t l5 = Filter(HOOK_LEARN_CHANCE, 48, 7, 20);
    const int64_t e1 = Filter(HOOK_ESCAPE_CHANCE, 28, 1);
    const int64_t e2 = Filter(HOOK_ESCAPE_CHANCE, 28, 2);
    const int64_t e3 = Filter(HOOK_ESCAPE_CHANCE, 28, 3);
    const int64_t s1 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    const int64_t s2 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    const int64_t s3 = Filter(HOOK_STEAL_CHANCE, 16, 0);
    const int64_t d1 = Filter(HOOK_DROP_CHANCE, 16, 5, 0);
    const int64_t d2 = Filter(HOOK_DROP_CHANCE, 16, 5, 0);
    const int64_t c_smooth = Filter(HOOK_CRIT_CHANCE, 10, 0, 0);
    const int64_t st_hit = Filter(HOOK_HIT_CHANCE, 70, 0, 3, 3);
    CHECK(l1 < 48 && l2 < l1 && l3 < l2 && l4 < l3 && l5 == 1 && e1 >= 28 && e2 > e1 && e3 > e2 &&
          s1 >= 16 && s2 > s1 && s3 > s2 && d1 >= 16 && d2 > d1 &&
          Filter(HOOK_REWARD_ITEM_COUNT, 1, SOURCE_BATTLE, ITEM_CATEGORY_ITEM, 1) == 1 &&
          Filter(HOOK_DROP_CHANCE, 16, 5, 0) == d1 && c_smooth >= 10 &&
          Filter(HOOK_CRIT_CHANCE, 0, 0, 0) == 0 && Filter(HOOK_CRIT_CHANCE, 10, 3, 0) == 10 &&
          Filter(HOOK_HIT_CHANCE, 90, 0, 3, 0) >= 90 &&
          Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) >= 10 &&
          Filter(HOOK_HIT_CHANCE, 75, 0, 1, 2) == 100 && Filter(HOOK_HIT_CHANCE, 0, 0, 3, 3) == 0 &&
          st_hit >= 35 && st_hit <= 95);

    // Lucky: faster learn convergence and >= Modern (Smooth) on escape, steal, drop, crit
    Rewards_ResetRuntime();
    options.rng_mode = 2;
    Rewards_Configure(&options);
    const int64_t ll1 = Filter(HOOK_LEARN_CHANCE, 48, 7, 21);
    const int64_t ll2 = Filter(HOOK_LEARN_CHANCE, 48, 7, 21);
    CHECK(ll1 < l1 && ll2 < ll1 && Filter(HOOK_LEARN_CHANCE, 48, 7, 21) == 1 &&
          Filter(HOOK_ESCAPE_CHANCE, 28, 1) > e1 && Filter(HOOK_ESCAPE_CHANCE, 28, 2) > e2 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) > s1 && Filter(HOOK_STEAL_CHANCE, 16, 0) > s2 &&
          Filter(HOOK_DROP_CHANCE, 16, 6, 0) > d1 && Filter(HOOK_DROP_CHANCE, 16, 6, 0) > d2 &&
          Filter(HOOK_CRIT_CHANCE, 10, 0, 0) > c_smooth &&
          Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) > 10);

    // Modern (RawModern): zero automatic smoothing or bonuses
    Rewards_ResetRuntime();
    options.rng_mode = 3;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 22) == 48 &&
          Filter(HOOK_LEARN_CHANCE, 48, 7, 22) == 48 && Filter(HOOK_ESCAPE_CHANCE, 28, 2) == 28 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) == 16 && Filter(HOOK_DROP_CHANCE, 16, 7, 0) == 16 &&
          Filter(HOOK_CRIT_CHANCE, 10, 0, 0) == 10 && Filter(HOOK_HIT_CHANCE, 90, 0, 3, 0) == 90 &&
          Filter(HOOK_HIT_CHANCE, 10, 3, 0, 1) == 10 && Filter(HOOK_HIT_CHANCE, 75, 0, 1, 2) == 75);

    // Numeric rate percentages & clamping (<=255 for learn hook!)
    options.rng_mode = 0;
    options.learn_rate_percent = options.escape_rate_percent = options.steal_rate_percent = 0;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 0 && Filter(HOOK_ESCAPE_CHANCE, 28, 1) == -1 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) == 0);
    options.learn_rate_percent = options.escape_rate_percent = options.steal_rate_percent = 200;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 24 && Filter(HOOK_ESCAPE_CHANCE, 28, 1) == 56 &&
          Filter(HOOK_STEAL_CHANCE, 16, 0) == 32);
    options.learn_rate_percent = 1;
    Rewards_Configure(&options);
    CHECK(Filter(HOOK_LEARN_CHANCE, 48, 7, 23) == 255);

    // Dynamic curve boosts mid-late INT scaling over Classic; Balanced/Dynamic boost low-HP comeback
    g_Game.members[0].chr.stats.intelligence = 400;
    g_Game.members[0].chr.stats.max_hp = 1000;
    g_Game.members[0].chr.hp = 1000;
    options.learn_rate_percent = options.escape_rate_percent = options.steal_rate_percent = 100;
    options.magic_int_scaling = 100;
    options.scaling_curve = 0;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t classic_dmg = Filter(HOOK_HIT_HP, 1000, 3);
    options.scaling_curve = 2;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 0, 3, 42) == 0);
    const int64_t dynamic_dmg = Filter(HOOK_HIT_HP, 1000, 3);
    g_Game.members[0].chr.hp = 100;
    CHECK(dynamic_dmg > classic_dmg && Event(HOOK_ABILITY_USE, 0, 3, 42) == 0 &&
          Filter(HOOK_HIT_HP, 1000, 3) > dynamic_dmg);

    // Unlocked max_level dispatches extended level-up callback via HOOK_FUNC_CHAR_APPLY_LEVEL_UPS
    s_ext_lvl_calls = 0;
    Rewards_SetExtendedLevelUpFn(&SpyExtendedLevelUp);
    options.max_level = 255;
    options.scaling_curve = 2;
    Rewards_Configure(&options);
    CHECK(CallLevelUpFunc(Rewards_CharApplyLevelUpsFuncId(), 0) == 1 && s_ext_lvl_calls == 1 &&
          s_ext_lvl_char == 0 && s_ext_lvl_max == 255 && s_ext_lvl_curve == 2);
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
    RewardOptions options = DefaultOptions();
    ResetTestWorld();
    memset(g_EncounterEnemies, 0, sizeof(g_EncounterEnemies));
    memset(&g_AreaEncounterPlacement, 0, sizeof(g_AreaEncounterPlacement));
    memset(s_test_enemies, 0, sizeof(s_test_enemies));
    s_test_area_check_reach_ok = 1;
    s_test_area_can_walk_ok = 1;
    s_test_area_on_screen_ok = true;
    s_spawn_queue_count = 0;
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

    // Adaptive (4) with Dragon Tier 0 keeps retail chances; high tier expands slots 1..7.
    options.enemy_pack_scaling = 4;
    options.world_tier = 0;
    Rewards_Configure(&options);
    CHECK(s_EncounterSpawnChances[0] == 0x10);
    CHECK(memcmp(s_EncounterSpawnChances, kRetail, sizeof(kRetail)) == 0);
    options.world_tier = 8;
    Rewards_Configure(&options);
    CHECK(s_EncounterSpawnChances[0] == 0x10);
    CHECK(s_EncounterSpawnChances[3] > kRetail[3]);

    // Balanced (2) pack scaling boosts slots 3..7 and dynamically rolls 0..2 reinforcements
    // once per random battle.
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
    {
        int min_added = 99;
        int max_added = -1;
        int any_spawned = 0;
        for (int trial = 0; trial < 16; ++trial)
        {
            s_spawn_queue_count = 0;
            g_FrameCount = (uint32_t)(100 + trial * 37);
            CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
            const int added = s_spawn_queue_count;
            CHECK(added >= 0 && added <= 2);
            for (int q = 0; q < added; ++q)
            {
                CHECK(s_spawn_queue_enemy[q] == 2);
                CHECK(s_spawn_queue_x[q] != 1000 || s_spawn_queue_y[q] != 2000);
            }
            // Second spawn in the same battle never queues additional reinforcements.
            CHECK(Event(HOOK_ENEMY_SPAWN, 1) == 0 && s_spawn_queue_count == added);
            CHECK(Event(HOOK_BATTLE_END, 1) == 0);
            if (added < min_added)
            {
                min_added = added;
            }
            if (added > max_added)
            {
                max_added = added;
            }
            if (added > 0)
            {
                any_spawned = 1;
            }
        }
        CHECK(any_spawned == 1 && max_added > min_added);
    }
    // Cap at BATTLE_ENEMY_SLOT_COUNT = 8 (with 7 active, at most 1 reinforcement fits).
    options.enemy_pack_scaling = 3;
    options.world_tier = 20;
    Rewards_Configure(&options);
    for (int i = 0; i < 7; ++i)
    {
        g_EncounterEnemies[i].active = 1;
    }
    {
        int capped_max = 0;
        for (int trial = 0; trial < 8; ++trial)
        {
            s_spawn_queue_count = 0;
            g_FrameCount = (uint32_t)(500 + trial * 19);
            CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0);
            const int added = s_spawn_queue_count;
            CHECK(added >= 0 && added <= 1);
            if (added > capped_max)
            {
                capped_max = added;
            }
            CHECK(Event(HOOK_BATTLE_END, 1) == 0);
        }
        CHECK(capped_max == 1);
    }
    // Scripted/boss battles, blocked reach, null map, and OOB enemy IDs never queue reinforcements.
    {
        s_spawn_queue_count = 0;
        g_Battle.encounter = 1;
        CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0 && s_spawn_queue_count == 0 &&
              Event(HOOK_BATTLE_END, 1) == 0);
        g_Battle.encounter = BATTLE_ENC_RANDOM;
        s_test_area_check_reach_ok = 0;
        CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0 && s_spawn_queue_count == 0 &&
              Event(HOOK_BATTLE_END, 1) == 0);
        s_test_area_check_reach_ok = 1;
        uint8_t* saved_cells = g_AreaMap.cell_codes;
        g_AreaMap.cell_codes = NULL;
        CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0 && s_spawn_queue_count == 0 &&
              Event(HOOK_BATTLE_END, 1) == 0);
        g_AreaMap.cell_codes = saved_cells;
        g_BattleEnemyBattlers[0].type = ENCOUNTER_ENEMY_COUNT;
        CHECK(Event(HOOK_ENEMY_SPAWN, 0) == 0 && s_spawn_queue_count == 0 &&
              Event(HOOK_BATTLE_END, 1) == 0);
        g_BattleEnemyBattlers[0].type = 2;
    }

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

static ReinforcementPlacementInput
MakePlacementInput(int32_t existing, int32_t requested, uint8_t reach, uint8_t height,
                   const ReinforcementFootprint* obstacles, size_t obstacle_count,
                   const ReinforcementFootprint* party, size_t party_count,
                   const ReinforcementOffset* enemy_offsets, const ReinforcementStep* spawn_offsets)
{
    return (ReinforcementPlacementInput){
        .origin_x = TO_COORD(10),
        .origin_y = TO_COORD(10),
        .scroll_dir = 0U,
        .existing_enemy_count = existing,
        .requested_count = requested,
        .spawn_reach = reach,
        .spawn_height = height,
        .obstacles = obstacles,
        .obstacle_count = obstacle_count,
        .party = party,
        .party_count = party_count,
        .enemy_offsets = enemy_offsets,
        .enemy_offset_count = ENCOUNTER_ENEMY_OFFSET_COUNT,
        .spawn_offsets = spawn_offsets,
        .spawn_offset_count = ENTITY_SPAWN_SEARCH_COUNT,
        .callbacks = {NULL, TestCheckReachAll, TestWalkAll, TestOnScreenAll, NULL},
    };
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
        const ReinforcementPlacementInput input = MakePlacementInput(
            1, 2, 2U, 48U, obstacles, 1U, party, 2U, enemy_offsets, spawn_offsets);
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
        const ReinforcementPlacementInput input = MakePlacementInput(
            3, 2, 1U, 40U, obstacles, 3U, party, 1U, enemy_offsets, spawn_offsets);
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
        const ReinforcementPlacementInput input = MakePlacementInput(
            1, 1, 0U, 32U, NULL, 0U, party_garr, 1U, enemy_offsets, spawn_offsets);
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1 &&
              TestFootprintsClearRetail(res.positions[0].x, res.positions[0].y, 0U, anchor_x,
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
            for (uint8_t step = dir; step != 0U; step = (uint8_t)((step + 1U) & 0x3U))
            {
                const int32_t tmp = exp_x;
                exp_x = exp_y;
                exp_y = -tmp;
            }
            ReinforcementPlacementInput input =
                MakePlacementInput(1, 1, 0U, 32U, NULL, 0U, NULL, 0U, enemy_offsets, spawn_offsets);
            input.origin_x = TO_COORD(20);
            input.origin_y = TO_COORD(30);
            input.scroll_dir = dir;
            const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
            CHECK(res.placed_count == 1 && res.positions[0].x == TO_COORD(20) + exp_x &&
                  res.positions[0].y == TO_COORD(30) + exp_y);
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
        ReinforcementPlacementInput input =
            MakePlacementInput(1, 1, 1U, 32U, NULL, 0U, party, 2U, enemy_offsets, spawn_offsets);
        input.callbacks.user = &min_screen_x;
        input.callbacks.is_footprint_on_screen = TestOnScreenMinX;
        const ReinforcementPlacementResult on_screen = Rewards_PlanReinforcementSpawns(&input);
        CHECK(on_screen.placed_count == 1 && on_screen.positions[0].x >= min_screen_x);

        input.callbacks.user = &walkable_party_x;
        input.callbacks.can_walk_between = TestWalkOnlyFromTileX;
        input.callbacks.is_footprint_on_screen = TestOnScreenAll;
        CHECK(Rewards_PlanReinforcementSpawns(&input).placed_count == 1);
        walkable_party_x = 99;
        CHECK(Rewards_PlanReinforcementSpawns(&input).placed_count == 0);
    }

    // 6. Full-area blocked check never force-spawns.
    {
        ReinforcementPlacementInput input =
            MakePlacementInput(1, 3, 2U, 48U, NULL, 0U, NULL, 0U, enemy_offsets, spawn_offsets);
        input.callbacks.check_reach = TestCheckReachNone;
        CHECK(Rewards_PlanReinforcementSpawns(&input).placed_count == 0);
    }

    // 7. Spell crit runtime hook (guaranteed 100%, consume flag, non-spell excluded).
    {
        RewardOptions opts = DefaultOptions();
        opts.spell_crit_percent = 100;
        ResetTestWorld();
        Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
        Rewards_SetAbilityMagicFn(NULL);
        Rewards_Configure(&opts);
        g_Battle.party_count = 1;
        g_Game.party_size = 1;
        g_Game.members[0].chr.stats.intelligence = 50;
        g_BattleEnemyBattlers[0].stats.intelligence = 50;
        g_FrameCount = 123U;
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 300 &&
              Rewards_ConsumeLastSpellCrit() && !Rewards_ConsumeLastSpellCrit());
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 3) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 200 &&
              !Rewards_ConsumeLastSpellCrit());
        opts.spell_crit_percent = 0;
        Rewards_Configure(&opts);
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 200 &&
              !Rewards_ConsumeLastSpellCrit());
        Rewards_SetAbilityCategoryFn(NULL);
        Rewards_ResetRuntime();
    }
    // 8. Spell crit visual plays exact caster SE bank without mutating g_Game.current, skips
    // party voice for enemies and invalid bank slots, and always flashes.
    {
        ResetTestWorld();
        PartyMember sentinel_actor = {0};
        g_Game.current = &sentinel_actor;
        const uint8_t banks[3] = {2U, 0U, 1U};
        const uint16_t expected_se[3] = {0x0503U, 0x0303U, 0x0403U};
        for (int slot = 0; slot < 3; ++slot)
        {
            g_Game.members[slot].script_section.value = banks[slot];
            g_Battle.active_battler = (u8)slot;
            s_se_play_calls = s_crit_flash_calls = 0;
            s_last_se_id = 0U;
            CheatTriggerSpellCritVisual(slot);
            CHECK(s_se_play_calls == 1 && s_last_se_id == expected_se[slot] &&
                  s_crit_flash_calls == 1 && g_Game.current == &sentinel_actor);
        }
        g_Game.members[0].script_section.value = 3U;
        g_Battle.active_battler = 0U;
        s_se_play_calls = s_crit_flash_calls = 0;
        CheatTriggerSpellCritVisual(0);
        CHECK(s_se_play_calls == 0 && s_crit_flash_calls == 1);
        g_Battle.active_battler = 3U;
        s_se_play_calls = s_crit_flash_calls = 0;
        CheatTriggerSpellCritVisual(3);
        CHECK(s_se_play_calls == 0 && s_crit_flash_calls == 1 && g_Game.current == &sentinel_actor);
        g_Game.current = NULL;
    }
    // 9. Spell crit voice fires immediately on cast SE (HOOK_SE_PLAY) and never replays at impact;
    // impact (HOOK_HIT_HP) triggers only the screen flash and still applies pre-rolled 1.5x crit.
    {
        RewardOptions opts = {.spell_crit_percent = 100};
        ResetTestWorld();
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
        s_se_play_calls = s_crit_flash_calls = 0;
        s_last_se_id = 0U;
        CHECK(Event(HOOK_SE_PLAY, 0x0405) == 0 && s_se_play_calls == 1 && s_last_se_id == 0x0403U &&
              s_crit_flash_calls == 0 && Event(HOOK_SE_PLAY, 0x0405) == 0 && s_se_play_calls == 1);
        s_se_play_calls = 0;
        CHECK(Event(HOOK_ABILITY_USE, 0, 3, 1) == 0 && Filter(HOOK_HIT_HP, 200, 3) == 300 &&
              Rewards_ConsumeLastSpellCrit() && s_se_play_calls == 0 && s_crit_flash_calls == 1);
        Rewards_SetSpellCritVoiceFn(NULL);
        Rewards_SetSpellCritFlashFn(NULL);
        Rewards_SetAbilityCategoryFn(NULL);
        Rewards_ResetRuntime();
    }
    // 10. AoE 3-target spell crit: all 3 targets receive full 1.5x crit damage while voice shout,
    // screen flash, and crit show latch fire strictly once per cast.
    {
        RewardOptions opts = {.spell_crit_percent = 100};
        ResetTestWorld();
        Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
        Rewards_SetAbilityMagicFn(NULL);
        Rewards_SetSpellCritVoiceFn(CheatPlaySpellCritVoice);
        Rewards_SetSpellCritFlashFn(CheatTriggerSpellCritFlash);
        Rewards_Configure(&opts);
        g_GameMode = GAME_MODE_BATTLE;
        g_Battle.party_count = 1;
        g_Battle.round = 4;
        g_Battle.active_battler = 0U;
        g_Battle.action_type = BATTLE_ACTION_ABILITY;
        g_Battle.action_id = 1;
        g_Battle.target = 3;
        g_Game.party_size = 1;
        g_Game.members[0].script_section.value = 1U;
        g_Game.members[0].chr.stats.intelligence = 50;
        for (int e = 0; e < 3; ++e)
        {
            g_BattleEnemyBattlers[e].type = 1U;
            g_BattleEnemyBattlers[e].hp = 500;
            g_BattleEnemyBattlers[e].stats.intelligence = 50;
        }
        s_se_play_calls = s_crit_flash_calls = 0;
        CHECK(Event(HOOK_SE_PLAY, 0x0405) == 0 && Event(HOOK_SE_PLAY, 0x0405) == 0 &&
              s_se_play_calls == 1);
        int crit_shows = 0;
        for (int tgt = 3; tgt <= 5; ++tgt)
        {
            CHECK(Event(HOOK_ABILITY_USE, 0, tgt, 1) == 0);
            CHECK(Filter(HOOK_HIT_HP, 200, tgt) == 300);
            if (Rewards_ConsumeLastSpellCrit())
            {
                ++crit_shows;
            }
        }
        CHECK(s_se_play_calls == 1 && s_crit_flash_calls == 1 && crit_shows == 1);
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
    RewardOptions options = DefaultOptions();
    options.monster_level_scaling = 6;
    options.monster_level_target = 40;
    ResetTestWorld();
    Rewards_SetAbilityCategoryFn(TestAbilityCategoryMap);
    Rewards_SetAbilityMagicFn(NULL);
    Rewards_Configure(&options);

    g_Battle.party_count = 1;
    g_Game.party_size = 1;
    g_Game.members[0].chr.level = 10;

    // Enemy slot 0 (combatant index 3) scaled from L10 -> L40: magic & heal scale, breath dampens
    // excess upscaled enemy.hp inflation, physical/hybrid/utility are not double-scaled; Off leaves
    // both untouched.
    CHECK(Filter(HOOK_ENEMY_LEVEL, 10, 0, 0, 42) == 40 && Event(HOOK_ABILITY_USE, 3, 0, 1) == 0 &&
          Filter(HOOK_HIT_HP, 100, 0) > 150 && Event(HOOK_ABILITY_USE, 3, 0, 2) == 0 &&
          Filter(HOOK_HIT_HP, 100, 0) > 0 && Filter(HOOK_HIT_HP, 100, 0) < 100 &&
          Event(HOOK_ABILITY_USE, 3, 0, 4) == 0 && Filter(HOOK_HIT_HP, 100, 0) == 100 &&
          Event(HOOK_ABILITY_USE, 3, 0, 3) == 0 && Filter(HOOK_HIT_HP, 100, 0) == 100 &&
          Event(HOOK_ABILITY_USE, 3, 0, 5) == 0 && Filter(HOOK_HIT_HP, 100, 0) == 100 &&
          Event(HOOK_ABILITY_USE, 3, 0, 1) == 0 && Filter(HOOK_HEAL_AMOUNT, 100, 3, 0) > 150 &&
          Filter(HOOK_HEAL_AMOUNT, -100, 3, 0) < -150);
    options.monster_level_scaling = 0;
    Rewards_Configure(&options);
    CHECK(Event(HOOK_ABILITY_USE, 3, 0, 1) == 0 && Filter(HOOK_HIT_HP, 100, 0) == 100 &&
          Event(HOOK_ABILITY_USE, 3, 0, 1) == 0 && Filter(HOOK_HEAL_AMOUNT, 100, 3, 0) == 100);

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
    RewardOptions opts = DefaultOptions();
    ResetTestWorld();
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
    // and Battle_WriteBackParty run first; clear ailments, fatigue, party_flags 0x04, and visuals.
    s_rebuild_stats_calls = 0;
    Rewards_SetRebuildStatsFn(&TestRebuildStatsSpy);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.outcome.result = 0;
    opts.post_battle_recovery = 1; // Cleanse
    Rewards_Configure(&opts);
    g_Battle.party_count = 1;
    SeedMirrorMember(0, CHAR_ID_RYU_ADULT, CHAR_ID_RYU_ADULT, 200, 0, 0, 0,
                     (u16)(STATUS_AILMENT_MASK | STATUS_REGEN_HALF | STATUS_UNK_1 | STATUS_KO), 5,
                     PARTY_FLAG_JOINED | 0x04U);
    SeedMirrorMember(1, CHAR_ID_NINA_ADULT, CHAR_ID_NINA_ADULT, 200, 300, 0, 0,
                     (u16)(STATUS_REGEN_HALF | STATUS_LOW_HP), 4, PARTY_FLAG_JOINED | 0x04U);
    // Defeat (result == 2 or BATTLE_RESULT_DEFEAT) leaves everything untouched
    CHECK(Event(HOOK_BATTLE_END, 2) == 0 && Event(HOOK_BATTLE_END, 4) == 0 &&
          (g_Game.members[0].chr.status & STATUS_REGEN_HALF) != 0 && s_rebuild_stats_calls == 0);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0 && (g_Game.members[0].chr.status & STATUS_REGEN_HALF) != 0 &&
          s_rebuild_stats_calls == 0);
    g_Battle.outcome.result = 0;

    // Victory (result == 1) preserves KO & ailments until result == 4 writeback
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 1) == 0 &&
          (g_Game.members[0].chr.status & (STATUS_KO | STATUS_REGEN_HALF)) ==
              (STATUS_KO | STATUS_REGEN_HALF) &&
          s_rebuild_stats_calls == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0 &&
          (g_Game.members[0].chr.status & (STATUS_AILMENT_MASK | STATUS_REGEN_HALF | STATUS_UNK_1)) ==
              0 &&
          (g_Game.members[0].chr.status & STATUS_KO) != 0 && g_Game.members[0].chr.hp == 0 &&
          (g_Game.members[0].chr.party_flags & 0x04U) != 0 && g_Game.members[0].chr.fatigue == 0 &&
          g_Game.members[0].chr.stats.max_hp == 400 && g_SaveData.characters[1].status == 0 &&
          g_SaveData.characters[1].fatigue == 0 &&
          (g_SaveData.characters[1].party_flags & 0x04U) == 0 && s_rebuild_stats_calls == 2);

    // Revive (mode 2) restores to 1 HP + clears KO/0x04 at result == 4 while preserving poison
    opts.post_battle_recovery = 2;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.status |= STATUS_POISONED;
    g_Game.members[0].chr.willpower = 0;
    g_SaveData.characters[0].status |= STATUS_POISONED;
    g_SaveData.characters[0].willpower = 0;
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 1) == 0 &&
          (g_Game.members[0].chr.status & STATUS_KO) != 0 && g_Game.members[0].chr.hp == 0);
    CHECK(Event(HOOK_BATTLE_END, 4) == 0 && g_Game.members[0].chr.hp == 1 &&
          (g_Game.members[0].chr.status & STATUS_KO) == 0 &&
          (g_Game.members[0].chr.status & STATUS_POISONED) != 0 &&
          (g_Game.members[0].chr.party_flags & 0x04U) == 0 &&
          g_Game.members[0].chr.willpower == 20);

    // Direct Escape (result == 4 without prior 1/3) + shifted Dragon-form ID + field union clear
    opts.post_battle_recovery = 1;
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    SeedMirrorMember(0, CHAR_ID_WHELP, CHAR_ID_RYU_ADULT, 400, 200, 0, 0,
                     (u16)(STATUS_AILMENT_MASK | STATUS_REGEN_HALF | STATUS_UNK_1), 3,
                     PARTY_FLAG_JOINED | 0x04U);
    g_Game.members[0].status_counter = 5;
    g_Game.members[0].palette_fade = 2;
    g_Game.members[0].u.field.flags = 0x0A;
    g_Game.members[0].u.field.countdown = 0x28;
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 4) == 0 &&
          g_Game.members[0].chr.status == 0 && g_Game.members[0].chr.fatigue == 0 &&
          g_Game.members[0].status_counter == 0 && g_Game.members[0].palette_fade == 0 &&
          (g_Game.members[0].chr.party_flags & 0x04U) == 0 &&
          g_SaveData.characters[0].status == 0 && g_SaveData.characters[0].fatigue == 0 &&
          (g_SaveData.characters[0].party_flags & 0x04U) == 0);
    g_GameMode = GAME_MODE_FIELD;
    CHECK(Event(HOOK_FRAME_TICK) == 0 && g_Game.members[0].u.field.flags == 0 &&
          g_Game.members[0].u.field.countdown == 0);

    // Scripted Battle_EndToArea (3 -> 4) waits for 4; fallback flush via HOOK_FIELD_STEP
    g_GameMode = GAME_MODE_BATTLE;
    SeedMirrorMember(0, CHAR_ID_WHELP, CHAR_ID_RYU_ADULT, 400, 200, 0, 0,
                     (u16)(STATUS_CONFUSED | STATUS_SILENCED | STATUS_SLEEPING), 2,
                     PARTY_FLAG_JOINED);
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 3) == 0 &&
          (g_Game.members[0].chr.status & STATUS_CONFUSED) != 0 && Event(HOOK_BATTLE_END, 4) == 0 &&
          g_Game.members[0].chr.status == 0 && g_Game.members[0].chr.fatigue == 0 &&
          g_SaveData.characters[0].status == 0 && g_SaveData.characters[0].fatigue == 0);
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 1) == 0);
    SeedMirrorMember(0, CHAR_ID_WHELP, CHAR_ID_RYU_ADULT, 400, 200, 0, 0,
                     (u16)(STATUS_BLIND | STATUS_PARALYZED), 1, PARTY_FLAG_JOINED);
    g_GameMode = GAME_MODE_FIELD;
    CHECK(Event(HOOK_FIELD_STEP) == 0 && g_Game.members[0].chr.status == 0 &&
          g_Game.members[0].chr.fatigue == 0 && g_SaveData.characters[0].status == 0 &&
          g_SaveData.characters[0].fatigue == 0);

    // Sticky always_run latch restores original g_SaveData.auto_run when disabled.
    g_SaveData.auto_run = 0;
    opts.always_run = 1;
    Rewards_Configure(&opts);
    CHECK(g_SaveData.auto_run == 1);
    opts.always_run = 0;
    Rewards_Configure(&opts);
    CHECK(g_SaveData.auto_run == 0);

    // Field step regen: clears STATUS_LOW_HP, skips STATUS_KO, syncs shifted form & menu heals
    opts.field_step_regen = 3;
    opts.field_step_regen_percent = 200;
    Rewards_Configure(&opts);
    g_Game.party_size = 2;
    SeedMirrorMember(0, CHAR_ID_WHELP, CHAR_ID_RYU_ADULT, 200, 50, 100, 50, STATUS_LOW_HP, 0, 0);
    SeedMirrorMember(1, CHAR_ID_NINA_ADULT, CHAR_ID_NINA_ADULT, 200, 20, 0, 0, STATUS_KO, 0, 0);
    CHECK(Event(HOOK_FIELD_STEP) == 0 && g_Game.members[0].chr.hp > 50 &&
          (g_Game.members[0].chr.status & STATUS_LOW_HP) == 0 &&
          g_SaveData.characters[0].hp == g_Game.members[0].chr.hp &&
          (g_SaveData.characters[0].status & STATUS_LOW_HP) == 0 &&
          g_Game.members[1].chr.hp == 20 && (g_Game.members[1].chr.status & STATUS_KO) != 0);

    // Menu heal/revive regression: canonical g_SaveData beats stale g_Game.members on field step
    SeedMirrorMember(0, CHAR_ID_WHELP, CHAR_ID_RYU_ADULT, 100, 30, 60, 10, STATUS_LOW_HP, 0, 0);
    g_SaveData.characters[0].hp = 100;
    g_SaveData.characters[0].ap = 60;
    g_SaveData.characters[0].status = 0;
    SeedMirrorMember(1, CHAR_ID_NINA_ADULT, CHAR_ID_NINA_ADULT, 200, 0, 80, 0, STATUS_KO, 0, 0);
    g_SaveData.characters[1].hp = 50;
    g_SaveData.characters[1].ap = 40;
    g_SaveData.characters[1].status = 0;
    CHECK(Event(HOOK_FIELD_STEP) == 0 && g_SaveData.characters[0].hp == 100 &&
          g_Game.members[0].chr.hp == 100 && g_SaveData.characters[0].ap == 60 &&
          g_Game.members[0].chr.ap == 60 && g_SaveData.characters[1].hp >= 50 &&
          g_Game.members[1].chr.hp == g_SaveData.characters[1].hp &&
          (g_Game.members[1].chr.status & STATUS_KO) == 0);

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
    // Enemy slot 3 uses Frost Strike (id 49) on party slot 0 (physical opposed cap <= 115%)
    CHECK(Event(HOOK_BATTLE_START) == 0 &&
          Event(HOOK_ABILITY_USE, 3, 0, ABILITY_FROST_STRIKE) == 0 &&
          Filter(HOOK_HIT_HP, 100, 0) <= 115 && Filter(HOOK_HIT_HP, 200, 0) <= 230 &&
          Filter(HOOK_HIT_HP, 50, 0) <= 58 && Filter(HOOK_HIT_HP, 0, 0) == 0 &&
          Filter(HOOK_HIT_HP, -100, 0) == -100);

    // Healing sign parity, undead heal no double-scale, full heal floor, Snooze, and absorb guard
    g_Game.members[0].chr.hp = 100;
    g_Game.members[0].chr.stats.intelligence = 120;
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0);
    const int64_t hit_heal_only = Filter(HOOK_HIT_HP, -100, 0);
    CHECK(hit_heal_only < -100 && Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0);
    const int64_t hook_heal_pos = Filter(HOOK_HEAL_AMOUNT, 100, 0, 0);
    CHECK(hook_heal_pos == -hit_heal_only &&
          Filter(HOOK_HIT_HP, -hook_heal_pos, 0) == -hook_heal_pos &&
          Event(HOOK_ABILITY_USE, 0, 3, ABILITY_HEAL) == 0);
    const int64_t undead_heal_dmg = Filter(HOOK_HEAL_AMOUNT, -100, 3, 0);
    CHECK(Filter(HOOK_HIT_HP, -undead_heal_dmg, 3) == -undead_heal_dmg);

    opts.healing_int_scaling = -50;
    Rewards_Configure(&opts);
    g_Game.members[0].chr.stats.max_hp = 500;
    CHECK(Event(HOOK_ITEM_USE, 0, 0, ITEM_CATEGORY_ITEM, 1) == 0 &&
          Filter(HOOK_HIT_HP, -500, 0) == -500 && Filter(HOOK_HIT_HP, -10000, 0) == -10000 &&
          Event(HOOK_ABILITY_USE, 0, 0, ABILITY_HEAL) == 0 && Filter(HOOK_HIT_HP, -500, 0) == -500);
    opts.healing_int_scaling = 125;
    Rewards_Configure(&opts);
    g_Items[10].flags = ITEM_TARGET_ENEMY_DEFAULT;
    CHECK(Event(HOOK_ABILITY_USE, 0, 0, ABILITY_SNOOZE) == 0 && Filter(HOOK_HIT_HP, -20, 0) < -20 &&
          Event(HOOK_ITEM_USE, 0, 3, ITEM_CATEGORY_ITEM, 9) == 0 &&
          Filter(HOOK_HIT_HP, -100, 3) == -100 &&
          Event(HOOK_ITEM_USE, 0, 0, ITEM_CATEGORY_ITEM, 10) == 0 &&
          Filter(HOOK_HIT_HP, -100, 0) == -100);
    g_Items[10].flags = 0;

    // AP cost ceiling (255), non-item AP restore triage exclusion, and HOOK_GAME_LOADED reset
    opts.ap_cost_percent = 300;
    opts.dragon_ap_percent = 300;
    opts.scaling_curve = 1;
    opts.world_tier = 0;
    Rewards_Configure(&opts);
    CHECK(Filter(HOOK_AP_COST, 255) == 255 && Filter(HOOK_DRAGON_AP_COST, 255) == 255);
    g_Battle.party_count = 2;
    g_Game.members[1].chr.hp = 400;
    g_Game.members[1].chr.stats.max_hp = 400;
    g_Game.members[1].chr.stats.intelligence = 120;
    g_Game.members[0].chr.hp = 10;
    g_Game.members[0].chr.stats.max_hp = 400;
    CHECK(Event(HOOK_ABILITY_USE, 1, 0, ABILITY_SNOOZE) == 0);
    const int64_t ap_low_hp = Filter(HOOK_HIT_AP, -50, 0);
    g_Game.members[0].chr.hp = 400;
    CHECK(Event(HOOK_ABILITY_USE, 1, 0, ABILITY_SNOOZE) == 0 &&
          Filter(HOOK_HIT_AP, -50, 0) == ap_low_hp);

    opts.always_run = 1;
    opts.post_battle_recovery = 4;
    Rewards_Configure(&opts);
    g_SaveData.auto_run = 0;
    CHECK(Event(HOOK_BATTLE_START) == 0 && Event(HOOK_BATTLE_END, 2) == 0 &&
          Event(HOOK_GAME_LOADED) == 0 && g_SaveData.auto_run == 1);
    g_Game.members[0].chr.hp = g_SaveData.characters[0].hp = 10;
    g_Game.members[0].chr.stats.max_hp = g_SaveData.characters[0].stats.max_hp = 100;
    CHECK(Event(HOOK_BATTLE_END, 4) == 0 && g_Game.members[0].chr.hp == 400 &&
          g_SaveData.characters[0].hp == 400);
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
    const int32_t slot = 1 + ((2 * 1) / 2);
    const int32_t anchor_x = TO_COORD(10) + s_EncounterEnemyOffsets[slot].x + TO_COORD(5);
    int32_t anchor_y = TO_COORD(10) + s_EncounterEnemyOffsets[slot].y;
    const ReinforcementEnemyCandidate candidates[2] = {
        {.enemy_type = 10U, .reach = 2U, .height = 56U},
        {.enemy_type = 22U, .reach = 0U, .height = 28U},
    };

    // (a) project_screen visual sprite overlap rejection moves spawn to a visually clear flank.
    {
        const ReinforcementFootprint obstacles[1] = {{anchor_x + TO_COORD(6), anchor_y, 0U, 36U}};
        ReinforcementPlacementInput input = MakePlacementInput(1, 1, 0U, 36U, obstacles, 1U, NULL,
                                                               0U, enemy_offsets, spawn_offsets);
        input.callbacks.user = &anchor_y;
        input.callbacks.project_screen = TestProjectFlankOnly;
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1 && res.positions[0].y != anchor_y);
    }

    // (b) Pure-math isometric depth-axis overlap rejection without project_screen.
    {
        const ReinforcementFootprint obstacles[1] = {
            {anchor_x + TO_COORD(1), anchor_y + TO_COORD(1), 0U, 48U}};
        const ReinforcementPlacementInput input = MakePlacementInput(
            1, 1, 0U, 48U, obstacles, 1U, NULL, 0U, enemy_offsets, spawn_offsets);
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1 &&
              (res.positions[0].x != anchor_x || res.positions[0].y != anchor_y) &&
              TestFootprintsClearRetail(res.positions[0].x, res.positions[0].y, 0U, obstacles[0].x,
                                        obstacles[0].y, obstacles[0].reach));
    }

    // (c) Crowded large enemy (reach=2, height=56) switches to smaller Normal companion (reach=0).
    {
        const ReinforcementFootprint obstacles[2] = {
            {TO_COORD(18), TO_COORD(10), 2U, 56U},
            {TO_COORD(15), TO_COORD(14), 2U, 56U},
        };
        ReinforcementPlacementInput input = MakePlacementInput(2, 1, 2U, 56U, obstacles, 2U, NULL,
                                                               0U, enemy_offsets, spawn_offsets);
        input.candidates = candidates;
        input.candidate_count = 2U;
        input.large_existing_count = 2U;
        const ReinforcementPlacementResult res = Rewards_PlanReinforcementSpawns(&input);
        CHECK(res.placed_count == 1 && res.enemy_types[0] == 22U && res.reaches[0] == 0U &&
              res.heights[0] == 28U);
    }

    // (d) Tight max scatter bound: placed spawn stays within 5 half-tiles of a row anchor.
    {
        const ReinforcementFootprint obstacles[1] = {{anchor_x, anchor_y, 1U, 40U}};
        const ReinforcementPlacementInput input = MakePlacementInput(
            1, 1, 0U, 32U, obstacles, 1U, NULL, 0U, enemy_offsets, spawn_offsets);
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
            if (((dx < 0 ? -dx : dx) >> 15) <= 5 && ((dy < 0 ? -dy : dy) >> 15) <= 5)
            {
                within_bound = true;
            }
        }
        CHECK(within_bound);
    }

    // (e) Graceful skip (placed_count == 0) when even smaller companions visually overlap.
    {
        const ReinforcementFootprint obstacles[1] = {{TO_COORD(15), TO_COORD(10), 0U, 32U}};
        ReinforcementPlacementInput input = MakePlacementInput(1, 2, 2U, 56U, obstacles, 1U, NULL,
                                                               0U, enemy_offsets, spawn_offsets);
        input.callbacks.project_screen = TestProjectAlwaysOverlap;
        input.candidates = candidates;
        input.candidate_count = 2U;
        input.large_existing_count = 1U;
        CHECK(Rewards_PlanReinforcementSpawns(&input).placed_count == 0);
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
    RewardOptions opts = DefaultOptions();
    opts.post_battle_recovery = 2;
    ResetTestWorld();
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

static int RunDragonApStep(u16 start_ap, int32_t raw_cost, int* out_pending, int* out_count)
{
    PartyMember* m = &g_Game.members[0];
    memset(m, 0, sizeof(*m));
    m->chr.character_id = CHAR_ID_RYU_ADULT;
    m->chr.ap = start_ap;
    m->chr.hp = 100;
    m->chr.stats.max_hp = 200;
    m->chr.stats.max_ap = 100;
    m->u.turn.action_flags.value = BATTLER_ACTION_DRAGON_FORM;
    g_Battle.round++;
    *out_pending = 0;
    *out_count = 0;
    HOOK_STEP_DRAGON_AP(m->chr.ap, Filter(HOOK_DRAGON_AP_COST, raw_cost, 0, 1), *m,
                        (*out_pending = 1), *out_count, (void)0);
    return (int)m->chr.ap;
}

static int TestDragonFusionSlotSwapAndFullApRegen(u8 ryu_char_id, u8 nina_char_id)
{
    RewardOptions opts = DefaultOptions();
    opts.battle_regen_percent = 100;
    opts.dragon_ap_percent = 100;
    opts.explicit_zeros = 1U;
    ResetTestWorld();
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.party_count = 2;
    CHECK(Event(HOOK_BATTLE_START) == 0);

    // Slot 0 = Nina, Slot 1 = Ryu (non-leader merges into slot 0 during Fusion).
    g_Game.members[0].chr.character_id = nina_char_id;
    g_Game.members[0].chr.hp = 150;
    g_Game.members[0].chr.ap = 50;
    g_Game.members[0].chr.stats.max_hp = 200;
    g_Game.members[0].chr.stats.max_ap = 100;
    g_Game.members[0].chr.stats.intelligence = 100;
    g_Game.members[1].chr.character_id = ryu_char_id;
    g_Game.members[1].chr.hp = 180;
    g_Game.members[1].chr.ap = 100;
    g_Game.members[1].chr.stats.max_hp = 200;
    g_Game.members[1].chr.stats.max_ap = 100;
    g_Game.members[1].chr.stats.intelligence = 100;

    // Pre-merge round: both accumulate independently.
    g_Battle.round = 1;
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) < 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 1) == 0);

    // Fusion merge: Ryu moves into slot 0 at full AP (100/100).
    PartyMember saved_nina = g_Game.members[0];
    g_Game.members[0] = g_Game.members[1];
    g_Game.members[0].u.turn.action_flags.value = BATTLER_ACTION_DRAGON_FORM;
    g_Battle.party_count = 1;

    // Full AP (100/100) with upkeep=10 and positive regen: regen applies to post-upkeep AP (90).
    g_Battle.round = 2;
    const int64_t full_ap_cost = Filter(HOOK_DRAGON_AP_COST, 10, 0, 11);
    CHECK(full_ap_cost > 0 && full_ap_cost < 10);
    // Same-round idempotency returns the exact same cost without re-stepping regen.
    CHECK(Filter(HOOK_DRAGON_AP_COST, 10, 0, 11) == full_ap_cost);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);

    // Near-max AP (99/100) with small upkeep (2) and larger regen: net 0 cost + deferred heal to 100.
    g_Battle.round = 3;
    g_Game.members[0].chr.ap = 99;
    CHECK(Filter(HOOK_DRAGON_AP_COST, 2, 0, 11) == 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) == -1);

    // Fusion revert: HOOK_FORM_CHANGE(0) fires while Ryu is in slot 0, then party reloads
    // (Nina back to slot 0 with restore mode=6,step=4 and no DRAGON_FORM; Ryu back to slot 1).
    g_Battle.round = 4;
    CHECK(Event(HOOK_FORM_CHANGE, 0) == 0);
    g_Game.members[1] = g_Game.members[0];
    g_Game.members[1].chr.ap = 40;
    g_Game.members[1].u.turn.action_flags.value = 0;
    g_Game.members[0] = saved_nina;
    g_Game.members[0].header.mode = 6;
    g_Game.members[0].header.step = 4;
    g_Game.members[0].u.turn.action_flags.value = 0;
    g_Battle.party_count = 2;
    // Nina in slot 0 still receives AP regen; Ryu in slot 1 is suppressed on revert round.
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 0) < 0);
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 1) == 0);
    // Next round Ryu resumes normal AP regen.
    g_Battle.round = 5;
    CHECK(Filter(HOOK_TURN_REGEN_AP, 0, 1) < 0);
    return 0;
}

static int CheckDragonRegenAndWipeGuards(RewardOptions* opts)
{
    // Battle regen never ticks or revives a KO'd member or a defeated party.
    opts->battle_regen_percent = 100;
    Rewards_Configure(opts);
    g_Game.members[0].header.mode = 0;
    g_Game.members[0].header.step = 0;
    g_Game.members[0].chr.hp = 0U;
    g_Game.members[0].chr.status = STATUS_KO;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Game.members[0].chr.hp = 50U;
    g_Game.members[0].chr.status = 0U;
    g_Battle.outcome.result = BATTLE_RESULT_DEFEAT;
    CHECK(Filter(HOOK_TURN_REGEN_HP, 0, 0) == 0 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    g_Battle.outcome.result = 0U;
    // All-party KO blocks post-battle recovery even without BATTLE_RESULT_DEFEAT (party wipe).
    opts->post_battle_recovery = 4;
    Rewards_Configure(opts);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    g_Battle.party_count = 2U;
    for (int i = 0; i < 2; ++i)
    {
        g_Game.members[i].chr.stats.max_hp = 100U;
        g_Game.members[i].chr.hp = 0U;
        g_Game.members[i].chr.status = STATUS_KO;
        g_Game.members[i].u.turn.action_flags.value = 0U;
    }
    CHECK(Event(HOOK_BATTLE_END, 4) == 0);
    CHECK(g_Game.members[0].chr.hp == 0U && g_Game.members[1].chr.hp == 0U);
    return 0;
}

static int TestDragonApUpkeepNoUnderflowAndRevert(void)
{
    RewardOptions opts = DefaultOptions();
    opts.battle_regen_percent = 0;
    opts.explicit_zeros = 1U;
    ResetTestWorld();
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.party_count = 1;
    int pending = 0;
    int count = 0;
    CHECK(RunDragonApStep(10U, 8, &pending, &count) == 2 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].u.turn.ap_change == 8 &&
          g_Game.members[0].u.turn.target_flags == BATTLE_HIT_AP);
    CHECK((g_Game.members[0].u.turn.target_flags & BATTLE_HIT_AP_LANDED) == 0);
    CHECK(RunDragonApStep(8U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(RunDragonApStep(7U, 8, &pending, &count) == 7 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4 &&
          g_Game.members[0].sub.sub_step == 4 && Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    CHECK(RunDragonApStep(0U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4);
    opts.dragon_ap_percent = 0;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(5U, 8, &pending, &count) == 5 && pending == 0 && count == 0);
    opts.dragon_ap_percent = -10000;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(5U, 8, &pending, &count) == 5 && pending == 0 && count == 0);
    // Positive battle regen (+125%) offsets dragon upkeep when affordable, but never masks revert.
    opts.dragon_ap_percent = 100;
    opts.battle_regen_percent = 125;
    Rewards_Configure(&opts);
    CHECK(Event(HOOK_BATTLE_START) == 0);
    const int after_regen = RunDragonApStep(10U, 8, &pending, &count);
    CHECK(after_regen > 2 && after_regen < 10 && pending == 1 && count == 1 &&
          g_Game.members[0].u.turn.ap_change == (10 - after_regen) &&
          Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    CHECK(RunDragonApStep(7U, 8, &pending, &count) == 7 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4 &&
          Filter(HOOK_TURN_REGEN_AP, 0, 0) == 0);
    // Negative battle regen with upkeep=8 and cur_ap=10 drains to 0 without premature revert;
    // next round at 0 AP reverts cleanly.
    opts.dragon_ap_percent = 100;
    opts.battle_regen_percent = -100;
    Rewards_Configure(&opts);
    g_GameMode = GAME_MODE_BATTLE;
    CHECK(Event(HOOK_BATTLE_START) == 0);
    CHECK(RunDragonApStep(10U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 5);
    CHECK(RunDragonApStep(0U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4);
    // Free dragon upkeep (0%) + negative drain never reverts even at low AP.
    opts.dragon_ap_percent = 0;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(2U, 8, &pending, &count) == 0 && pending == 1 && count == 1);
    CHECK(g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 5);
    // Scaled upkeep (50% decrement, 200%/300% increment) and mid-battle regen sign flip.
    opts.battle_regen_percent = 0;
    opts.dragon_ap_percent = 50;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(10U, 8, &pending, &count) == 6 && pending == 1 && count == 1);
    opts.dragon_ap_percent = 200;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(15U, 8, &pending, &count) == 15 &&
          g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4);
    opts.dragon_ap_percent = 300;
    Rewards_Configure(&opts);
    CHECK(RunDragonApStep(200U, 100, &pending, &count) == 200 &&
          g_Game.members[0].header.mode == 6 && g_Game.members[0].header.step == 4);
    opts.dragon_ap_percent = 100;
    opts.battle_regen_percent = 100;
    Rewards_Configure(&opts);
    g_Battle.round = 40;
    g_Game.members[0].chr.ap = 50;
    g_Game.members[0].u.turn.action_flags.value = BATTLER_ACTION_DRAGON_FORM;
    const int64_t pos_cost = Filter(HOOK_DRAGON_AP_COST, 8, 0, 1);
    opts.battle_regen_percent = -100;
    Rewards_Configure(&opts);
    const int64_t neg_cost = Filter(HOOK_DRAGON_AP_COST, 8, 0, 1);
    CHECK(pos_cost < 8 && neg_cost > 8);
    CHECK(TestDragonFusionSlotSwapAndFullApRegen(CHAR_ID_RYU_ADULT, CHAR_ID_NINA_ADULT) == 0);
    CHECK(TestDragonFusionSlotSwapAndFullApRegen(CHAR_ID_RYU_YOUNG, CHAR_ID_NINA_YOUNG) == 0);
    CHECK(CheckDragonRegenAndWipeGuards(&opts) == 0);
    Rewards_ResetRuntime();
    return 0;
}

int main(void)
{
    if (TestRewards() != 0 || TestStealPityFishAndSkillNotes() != 0 ||
        TestPerCharLevelLockAndQolHooks() != 0 || TestAllRemainingHooks() != 0 ||
        TestCombatScaling() != 0 || TestAreaScaling() != 0 || TestEncounterPackScaling() != 0 ||
        TestReinforcementPlacementLogic() != 0 || TestVisualClearanceAndCompanionFallback() != 0 ||
        TestEnemyAbilityAndHealScaling() != 0 || TestReworkedRatesRngAndCurves() != 0 ||
        TestAllMechanicsScalingAndLifecycle() != 0 || TestReviveOnlyAllParty() != 0 ||
        TestDragonApUpkeepNoUnderflowAndRevert() != 0)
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

    // Zero count in kTick state never underflows u8 to 255.
    g_UIPanelTasks[0].active = 1;
    g_UIPanelTasks[0].mode = 0;
    g_UIPanelTasks[0].state = kDraw;
    g_UIMessageState.cursor = &s_script;
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 0;
    ApplyMessageSpeed(4);
    CHECK(g_UIMessageState.count == 0 && g_UIMessageState.state != kTick);
    g_UIPanelTasks[0].mode = 1;
    return 0;
}
