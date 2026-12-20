#include "auto_battle.h"

#include "game/game.h"

#include "battle/records.h"
#include "engine/input/pad/pad.h"
#include "menu/panel.h"

#include <algorithm>
#include <cstdint>
#include <game/character.h>
#include <game/enemy.h>
#include <game/records.h>
#include <match/bss_aliases.h>
#include <platform/native/types.h>

extern "C"
{
#include <common/util.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "sys/sched.h"
}

enum : std::uint8_t
{
    // g_BattleCommandStepHandlers and g_BattleRunCommandSubStepHandlers in battle/03.
    kReadCommandMenu = 2,
    kRunCommand = 4,
    kAutoCommand = 5,
    kClosePanel = 2,
    kEventBlocksCommands = 2,
    kSecondaryPanelSlot = 3
};

bool Bof3AtBattleEntrance(void)
{
    return g_GameMode == GAME_MODE_BATTLE && g_GameEntrySubstate <= kBattleUpdateStep &&
           g_Battle.phase.mode == BATTLE_MODE_ENTRANCE;
}

static bool FirstCommandMenu()
{
    // Mirror Battle_Update's modal guards. Only the first party member's menu is eligible.
    return g_GameMode == GAME_MODE_BATTLE && g_GameEntrySubstate <= kBattleUpdateStep &&
           g_Battle.phase.mode == BATTLE_MODE_COMMANDS && g_Battle.phase.step == kReadCommandMenu &&
           g_Battle.phase.sub_step == 0 && g_Battle.command_count == 0 &&
           g_Battle.party_count > 0 && g_Battle.party_count <= BATTLE_PARTY_CHARACTERS_COUNT &&
           g_Battle.member_index < g_Battle.party_count &&
           g_Battle.command_order[0] == g_Battle.member_index && g_Battle.enemy_count > 0 &&
           g_Battle.outcome.result == 0 && g_Battle.action_lock == 0 &&
           (g_Battle.flags & (BATTLE_STATE_WINDOW_BUSY | BATTLE_STATE_COMMAND_ARMED)) == 0 &&
           (g_Battle.outcome.event_flags & kEventBlocksCommands) == 0 &&
           g_UIPanelTasks[0].active == 0;
}

unsigned Bof3CommandRound(void)
{
    return FirstCommandMenu() ? g_Battle.round : 0;
}

bool Bof3CanAutoBattle(void)
{
    return FirstCommandMenu() && BATTLE_IS_RANDOM();
}

bool Bof3StartAutoBattle(void)
{
    if (!Bof3CanAutoBattle() || g_PadStates[0].held || g_PadStates[0].pressed ||
        g_Battle.panel_slot || g_Battle.selection || g_Battle.cursor.panel_entry)
    {
        return false;
    }

    // Follow Battle_ReadCommandMenu's confirm transition. The next game tick runs
    // Battle_ArmCommands, including its item handling, sound loading and normal cancel path.
    g_UIPanelTasks[2].state = kClosePanel;
    g_UIPanelTasks[kSecondaryPanelSlot].state = kClosePanel;
    g_Battle.panel_slot = kAutoCommand;
    g_Battle.phase.step = kRunCommand;
    g_Battle.phase.sub_step = kAutoCommand;
    return true;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool Bof3FortifyEncounter(unsigned percent)
{
    if (!Bof3CanAutoBattle() || g_Battle.round != 1 || g_Battle.boss_flags ||
        g_Battle.enemy_count > ENCOUNTER_ENEMY_COUNT || percent == 0)
    {
        return false;
    }
    percent = std::min<unsigned int>(percent, PERCENT_FULL);

    // Validate the entire encounter before writing, including a previous fortification.
    for (auto& enemy_battler : g_BattleEnemyBattlers)
    {
        const EnemyBattler* enemy = &enemy_battler;
        if (!enemy->header.flags || !enemy->hp || (enemy->status & STATUS_KO))
        {
            continue;
        }
        if (enemy->type >= ENCOUNTER_ENEMY_COUNT ||
            enemy->hp != ENCOUNTER_ENEMIES[enemy->type].hp || enemy->stats.max_hp != enemy->hp ||
            enemy->base.max_hp != enemy->hp)
        {
            return false;
        }
    }

    bool changed = false;
    for (auto& enemy_battler : g_BattleEnemyBattlers)
    {
        EnemyBattler* enemy = &enemy_battler;
        if (!enemy->header.flags || !enemy->hp || (enemy->status & STATUS_KO))
        {
            continue;
        }
        unsigned bonus = enemy->hp * percent / PERCENT_FULL;
        if (bonus == 0)
        {
            bonus = 1;
        }
        // Both retail HP fields are unsigned halfwords, including the unbuffed base.
        constexpr unsigned kMaxBattlerHp = 0xFFFFU;
        unsigned hp = enemy->hp + bonus;
        hp = std::min(hp, kMaxBattlerHp);
        changed |= hp > enemy->hp;
        enemy->hp = enemy->stats.max_hp = enemy->base.max_hp = (u16)hp;
    }
    return changed;
}
