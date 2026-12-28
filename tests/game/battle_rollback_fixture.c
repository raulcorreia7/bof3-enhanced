#include "../../src/games/bof3/port.h"
#include <overlays/battle/battle/15/battle_15.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "battle rollback fixture line %d: %s\n", __LINE__, #expr);             \
            return false;                                                                          \
        }                                                                                          \
    } while (0)

void Battle_UpdateItemCommand(void);
void Battle_ReadCommandMenu(void);

bool BattleRollbackReady(void)
{
    return g_Battle.phase.mode == BATTLE_MODE_COMMANDS && g_Battle.phase.step == 2 &&
           g_Battle.command_count == 0 && g_Battle.party_count >= 2 &&
           g_Battle.command_order[0] < g_Battle.party_count &&
           g_Battle.command_order[1] < g_Battle.party_count &&
           g_Battle.command_order[0] != g_Battle.command_order[1];
}

static unsigned ArmorCount(uint8_t item)
{
    unsigned count = 0;
    for (size_t slot = 0; slot < INV_SLOTS_PER_CATEGORY; ++slot)
    {
        if (g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR][slot] == item)
        {
            count += g_SaveData.inventory_counts[ITEM_CATEGORY_ARMOR][slot];
        }
    }
    return count;
}

static bool QueueRobe(u8 actor)
{
    // Start at the loaded battle menu's item list, then drive native selection and confirmation.
    CHECK(g_BattleMessageSlot == &g_Game.members[actor]);
    const BattleTurn* turn = &g_Game.members[actor].u.turn;
    g_Battle.ui_step = 1;
    g_BattleChoicePanel.items.state = 0;
    g_UIPanelTasks[16].v.items.group = ITEM_CATEGORY_ARMOR;
    g_UIPanelTasks[16].v.items.cursor = 0;
    g_UIPanelTasks[16].v.items.first = 0;
    g_UIPanelTasks[16].v.items.type = ITEM_TEST_SELECTABLE;
    g_PadStates[0].pressed = g_InputMasks[BATTLE_INPUT_CONFIRM];
    Battle_UpdateItemCommand();
    CHECK(g_Battle.ui_step == 3);
    CHECK(turn->command.id == ((ITEM_CATEGORY_ARMOR << 8) | ARMOR_ROBE_OF_WIND));
    Battle_UpdateItemCommand();
    CHECK(g_Battle.ui_step == 4);
    g_Battle.ui_mode = 3;
    Battle_UpdateItemCommand();
    CHECK(turn->command.type == BATTLE_COMMAND_ITEM);
    CHECK(turn->choice == 0 && g_Battle.command_count == 1);
    CHECK(ArmorCount(ARMOR_ROBE_OF_WIND) == 0 && ArmorCount(ARMOR_CLOTHING) == 0);
    return true;
}

static bool ReturnClothing(u8 member, u8 character)
{
    // Square on the armor row calls Battle_Unequip and returns Clothing to the vacated slot.
    g_Battle.ui_step = 6;
    g_Battle.ui_mode = 1;
    g_UIPanelTasks[18].v.selection.member = member;
    g_BattleEquipSlot = EQUIP_SLOT_ARMOR;
    g_PadStates[0].pressed = PADRleft;
    Battle_UpdateItemCommand();
    CHECK(g_SaveData.characters[character].equip.armor == ARMOR_NOTHING);
    CHECK(g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR][0] == ARMOR_CLOTHING);
    CHECK(ArmorCount(ARMOR_CLOTHING) == 1 && ArmorCount(ARMOR_ROBE_OF_WIND) == 0);
    return true;
}

bool RunBattleRollbackFixture(bool expect_fix)
{
    CHECK(BattleRollbackReady());
    const u8 actor = g_Battle.command_order[0];
    const u8 member = g_Battle.command_order[1];
    const u8 character = g_CharSlot[g_SaveData.party.order[PARTY_ORDER_BATTLE][member]];
    CHECK(character < CHAR_INDEX_COUNT);
    memset(g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR], 0,
           sizeof(g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR]));
    memset(g_SaveData.inventory_counts[ITEM_CATEGORY_ARMOR], 0,
           sizeof(g_SaveData.inventory_counts[ITEM_CATEGORY_ARMOR]));
    g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR][0] = ARMOR_ROBE_OF_WIND;
    g_SaveData.inventory_counts[ITEM_CATEGORY_ARMOR][0] = 1;
    g_SaveData.characters[character].equip.armor = ARMOR_CLOTHING;
    CHECK(QueueRobe(actor));
    CHECK(ReturnClothing(member, character));

    g_Battle.phase.step = 2;
    g_PadStates[0].pressed = g_InputMasks[BATTLE_INPUT_CANCEL];
    Battle_ReadCommandMenu();
    CHECK(g_Battle.command_count == 0);
    const unsigned robes = ArmorCount(ARMOR_ROBE_OF_WIND);
    const unsigned clothing = ArmorCount(ARMOR_CLOTHING);
    printf("Cancel with occupied inventory row: %u Robe of Wind, %u Clothing\n", robes, clothing);
    CHECK(robes == (expect_fix ? 1U : 2U));
    CHECK(clothing == (expect_fix ? 1U : 0U));
    return true;
}
