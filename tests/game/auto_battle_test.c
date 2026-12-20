#include "../../src/game/qol/auto_battle.h"

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "game/ability.h"
#include "game/game.h"
#include "game/state.h"

#include "battle/records.h"
#include "engine/input/pad/pad.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "slus/exports.h"
#include "sys/sched.h"
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif

#include <stdio.h>
#include <string.h>

Thread g_SysThreads[4];
BattleState g_Battle;
GameState g_Game;
#undef g_Abilities
volatile Ability g_Abilities[ABILITY_COUNT];
PartyMember s_BattleBattlerTemplates[BATTLE_PARTY_CHARACTERS_COUNT];
EnemyBattler g_BattleEnemyBattlers[ENCOUNTER_ENEMY_COUNT];
static Enemy s_encounterEnemies[ENCOUNTER_ENEMY_COUNT];

void* psx_host_ptr(uint32_t address)
{
    return address == PSX_ARENA_ENCOUNTER + 0x48u ? s_encounterEnemies : NULL;
}

void* Port_HookTableBase(const char* name, const volatile void* default_base)
{
    (void)name;
    return (void*)(uintptr_t)default_base;
}

MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];
PadState g_PadStates[2];

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                     \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static void Ready(void)
{
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(g_UIPanelTasks, 0, sizeof(g_UIPanelTasks));
    memset(g_PadStates, 0, sizeof(g_PadStates));
    g_GameMode = GAME_MODE_BATTLE;
    g_Battle.phase.mode = BATTLE_MODE_COMMANDS;
    g_Battle.phase.step = 2;
    g_Battle.party_count = 3;
    g_Battle.enemy_count = 2;
    g_Battle.member_index = 1;
    g_Battle.command_order[0] = 1;
}

static bool Vetoed(void)
{
    BattleState before;
    MenuPanelTask panels[MENU_PANEL_COUNT];
    memcpy(&before, &g_Battle, sizeof(before));
    memcpy(panels, g_UIPanelTasks, sizeof(panels));
    return !Bof3StartAutoBattle() && memcmp(&before, &g_Battle, sizeof(before)) == 0 &&
           memcmp(panels, g_UIPanelTasks, sizeof(panels)) == 0;
}

static void FortifyReady(u16 hp)
{
    Ready();
    g_Battle.round = 1;
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    memset(s_encounterEnemies, 0, sizeof(s_encounterEnemies));
    for (unsigned i = 0; i < 2; ++i)
    {
        EnemyBattler* enemy = &g_BattleEnemyBattlers[i];
        enemy->header.flags = 1;
        enemy->type = (u8)i;
        enemy->hp = enemy->stats.max_hp = enemy->base.max_hp = hp;
        enemy->exp = 123;
        enemy->zenny = 321;
        enemy->event_flags = 0x456;
        enemy->triggered_events = 5;
        s_encounterEnemies[i].hp = hp;
    }
}

static int FortifyTests(void)
{
    FortifyReady(48);
    EnemyBattler expected[ENCOUNTER_ENEMY_COUNT];
    Enemy records[ENCOUNTER_ENEMY_COUNT];
    BattleState battle;
    memcpy(expected, g_BattleEnemyBattlers, sizeof(expected));
    memcpy(records, s_encounterEnemies, sizeof(records));
    memcpy(&battle, &g_Battle, sizeof(battle));
    CHECK(Bof3FortifyEncounter(50));
    for (unsigned i = 0; i < 2; ++i)
    {
        expected[i].hp = expected[i].stats.max_hp = expected[i].base.max_hp = 72;
    }
    CHECK(memcmp(expected, g_BattleEnemyBattlers, sizeof(expected)) == 0);
    CHECK(memcmp(records, s_encounterEnemies, sizeof(records)) == 0);
    CHECK(memcmp(&battle, &g_Battle, sizeof(battle)) == 0);
    CHECK(!Bof3FortifyEncounter(50));
    CHECK(memcmp(expected, g_BattleEnemyBattlers, sizeof(expected)) == 0);

    FortifyReady(1);
    CHECK(Bof3FortifyEncounter(1) && g_BattleEnemyBattlers[0].hp == 2);
    FortifyReady(40000);
    CHECK(Bof3FortifyEncounter(999) && g_BattleEnemyBattlers[0].hp == 65535);
    CHECK(!Bof3FortifyEncounter(100));
    FortifyReady(48);
    g_BattleEnemyBattlers[1].hp = 47;
    CHECK(!Bof3FortifyEncounter(50) && g_BattleEnemyBattlers[0].hp == 48);
    FortifyReady(48);
    g_BattleEnemyBattlers[1].base.max_hp = 47;
    CHECK(!Bof3FortifyEncounter(50) && g_BattleEnemyBattlers[0].hp == 48);
    FortifyReady(48);
    g_BattleEnemyBattlers[0].status = STATUS_KO;
    g_BattleEnemyBattlers[1].header.flags = 0;
    CHECK(!Bof3FortifyEncounter(50) && g_BattleEnemyBattlers[0].hp == 48);
    FortifyReady(48);
    g_BattleEnemyBattlers[0].hp = 0;
    CHECK(Bof3FortifyEncounter(50) && g_BattleEnemyBattlers[0].hp == 0 &&
          g_BattleEnemyBattlers[1].hp == 72);
    FortifyReady(48);
    g_Battle.encounter = BATTLE_ENC_MYRIA;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    g_Battle.boss_flags = 1;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    g_Battle.round = 2;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    g_Battle.command_count = 1;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    g_BattleEnemyBattlers[1].type = ENCOUNTER_ENEMY_COUNT;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    g_Battle.enemy_count = ENCOUNTER_ENEMY_COUNT + 1;
    CHECK(!Bof3FortifyEncounter(50));
    FortifyReady(48);
    CHECK(!Bof3FortifyEncounter(0));
    return 0;
}

static int WhelpResultTests(void)
{
    Ready();
    g_Battle.encounter = BATTLE_ENC_GARY_MOGU;
    g_Battle.party_count = 1;
    PartyMember* actor = &g_Game.members[0];
    actor->chr.character_id = CHAR_ID_WHELP;
    const u32 flags = BATTLER_ACTION_DRAGON_FORM | BATTLER_ACTION_SELECTED;
    actor->u.turn.action_flags.value = flags;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    g_Battle.phase.mode = BATTLE_MODE_RESULT;
    g_Battle.phase.step = 0;
    s_BattleBattlerTemplates[0].header.flags = PARTY_MEMBER_FLAG_OCCUPIED;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    s_BattleBattlerTemplates[0].header.flags = 0;
    s_BattleBattlerTemplates[0].linked = actor;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    s_BattleBattlerTemplates[0].linked = NULL;
    g_Battle.encounter = BATTLE_ENC_RANDOM;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    g_Battle.encounter = BATTLE_ENC_GARY_MOGU;
    actor->chr.character_id = CHAR_ID_RYU_YOUNG;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    actor->chr.character_id = CHAR_ID_WHELP;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == BATTLER_ACTION_SELECTED);
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    actor->u.turn.action_flags.value = flags;
    actor->chr.hp = 1;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == flags);
    actor->chr.hp = 0;
    Bof3PrepareWhelpBattle();
    CHECK(actor->u.turn.action_flags.value == BATTLER_ACTION_SELECTED);
    return 0;
}

static int GroupHitTests(void)
{
    Ready();
    memset(g_BattleEnemyBattlers, 0, sizeof(g_BattleEnemyBattlers));
    g_Battle.encounter = BATTLE_ENC_GARY_MOGU;
    g_Battle.party_count = 1;
    g_Battle.phase.mode = BATTLE_MODE_TURNS;
    g_Battle.action_type = BATTLE_ACTION_ABILITY;
    g_Game.members[0].chr.character_id = CHAR_ID_WHELP;
    g_Game.members[0].chr.hp = 10;
    g_Battle.action_id = ABILITY_BONE_DANCE;
    g_Abilities[ABILITY_BONE_DANCE].ability_flags = ABILITY_PHYSICAL;
    g_Battle.target_selector = BATTLE_TARGET_ENEMY_SIDE;
    Bof3PrepareWhelpBattle();
    CHECK(g_Battle.active_turn == NULL);
    g_BattleEnemyBattlers[1].header.flags = 1;
    g_BattleEnemyBattlers[1].hp = 20;
    g_Battle.action_id = ABILITY_WHELP_BREATH;
    Bof3PrepareWhelpBattle();
    CHECK(g_Battle.active_turn == NULL);
    g_Battle.action_id = ABILITY_BONE_DANCE;
    g_Battle.target_selector = 3;
    Bof3PrepareWhelpBattle();
    CHECK(g_Battle.active_turn == NULL);
    g_Battle.target_selector = BATTLE_TARGET_ENEMY_SIDE;
    Bof3PrepareWhelpBattle();
    CHECK(g_Battle.active_turn == &g_BattleEnemyBattlers[1].turn);
    CHECK(g_Battle.target_selector == BATTLE_TARGET_ENEMY_SIDE);
    g_Battle.active_turn = &g_BattleEnemyBattlers[0].turn;
    Bof3PrepareWhelpBattle();
    CHECK(g_Battle.active_turn == &g_BattleEnemyBattlers[0].turn);
    return 0;
}

int main(void)
{
    CHECK(!Bof3AtBattleEntrance());
    g_GameMode = GAME_MODE_BATTLE;
    CHECK(Bof3AtBattleEntrance() && Vetoed());
    g_GameEntrySubstate = 5;
    CHECK(Bof3AtBattleEntrance() && Vetoed());
    g_GameEntrySubstate = 6;
    CHECK(!Bof3AtBattleEntrance() && Vetoed());
    g_GameEntrySubstate = 7;
    CHECK(!Bof3AtBattleEntrance() && Vetoed());
    g_GameEntrySubstate = 0;
    Ready();
    CHECK(!Bof3AtBattleEntrance() && Bof3CanAutoBattle());
    g_GameMode = GAME_MODE_FIELD;
    CHECK(!Bof3CanAutoBattle() && Vetoed());
    Ready();
    g_Battle.encounter = 1;
    CHECK(!Bof3CanAutoBattle() && Vetoed());
    Ready();
    g_Battle.flags = BATTLE_STATE_COMMAND_ARMED;
    CHECK(Vetoed());
    g_Battle.flags = BATTLE_STATE_WINDOW_BUSY;
    CHECK(Vetoed());
    Ready();
    g_UIPanelTasks[0].active = 1;
    CHECK(Vetoed());
    Ready();
    g_Battle.outcome.event_flags = 2;
    CHECK(Vetoed());
    Ready();
    g_Battle.outcome.result = BATTLE_RESULT_VICTORY;
    CHECK(Vetoed());
    Ready();
    g_Battle.phase.step = 4;
    CHECK(Vetoed());
    Ready();
    g_Battle.command_count = 1;
    CHECK(Vetoed());
    Ready();
    g_Battle.command_order[0] = 0xff;
    CHECK(Vetoed());
    Ready();
    g_Battle.party_count = 0;
    CHECK(Vetoed());
    Ready();
    g_Battle.enemy_count = 0;
    CHECK(Vetoed());
    Ready();
    g_Battle.action_lock = 1;
    CHECK(Vetoed());
    Ready();
    g_Battle.panel_slot = 3;
    CHECK(Vetoed());
    Ready();
    g_Battle.selection = 1;
    CHECK(Vetoed());
    Ready();
    g_PadStates[0].pressed = 1;
    CHECK(Bof3CanAutoBattle() && Vetoed());
    Ready();
    g_PadStates[0].held = 1;
    CHECK(Bof3CanAutoBattle() && Vetoed());

    Ready();
    CHECK(Bof3StartAutoBattle());
    CHECK(g_Battle.phase.mode == BATTLE_MODE_COMMANDS);
    CHECK(g_Battle.phase.step == 4 && g_Battle.phase.sub_step == 5 && g_Battle.panel_slot == 5);
    CHECK(g_UIPanelTasks[2].state == 2 && g_UIPanelTasks[3].state == 2);
    CHECK(g_Battle.flags == 0 && g_Battle.command_count == 0);
    CHECK(g_PadStates[0].held == 0 && g_PadStates[0].pressed == 0);
    CHECK(!Bof3CanAutoBattle() && Vetoed());
    CHECK(FortifyTests() == 0);
    CHECK(WhelpResultTests() == 0);
    return GroupHitTests();
}
