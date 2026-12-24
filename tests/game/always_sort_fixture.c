#include "always_sort_fixture.h"

#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/slus/slus.h"
#include "hooks/mods.h"

#include <string.h>

void AlwaysSortFixtureReset(void)
{
    int i;

    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    for (i = 0; i < 8; ++i)
    {
        g_Items[i].flags = 0;
        g_Items[i].type = 0;
        g_Weapons[i].power = 0;
        g_Weapons[i].type = 0;
        g_Armors[i].power = 0;
        g_Armors[i].type = 0;
        g_Accessories[i].type = 0;
        g_Abilities[i].type = 0;
        g_Abilities[i].cost = 0;
    }

    g_Items[1].flags = 0;
    g_Items[2].flags = ITEM_TARGET_BOTH;
    g_Items[3].flags = ITEM_TARGET_SELECTABLE;

    g_Weapons[1].power = 10;
    g_Weapons[2].power = 45;
    g_Weapons[3].power = 25;

    g_Armors[1].power = 8;
    g_Armors[1].type = 4;
    g_Armors[2].power = 30;
    g_Armors[2].type = 2;
    g_Armors[3].power = 18;
    g_Armors[3].type = 1;

    g_Accessories[1].type = 9;
    g_Accessories[2].type = 3;

    g_Abilities[1].type = ABILITY_TYPE_ATTACK;
    g_Abilities[1].cost = 4;
    g_Abilities[2].type = ABILITY_TYPE_ATTACK;
    g_Abilities[2].cost = 18;
    g_Abilities[3].type = ABILITY_TYPE_ATTACK;
    g_Abilities[3].cost = 9;

    g_Abilities[4].type = ABILITY_TYPE_SKILL;
    g_Abilities[4].cost = 2;
    g_Abilities[5].type = ABILITY_TYPE_SKILL;
    g_Abilities[5].cost = 14;
    g_Abilities[6].type = ABILITY_TYPE_SKILL;
    g_Abilities[6].cost = 7;
}

void AlwaysSortFixtureSelect(int list_id, int order)
{
    (void)HOOK_EVENT(HOOK_SORT_SELECTED, list_id, order);
}

int AlwaysSortFixtureQueryOrder(int list_id)
{
    return HOOK_VALUE(HOOK_SORT_ORDER, HOOK_SORT_ORDER_NONE, list_id);
}

int AlwaysSortFixtureAddItem(int category, uint8_t item_id, int amount)
{
    return Item_Add(category, item_id, amount, 0) ? 1 : 0;
}

int AlwaysSortFixtureRemoveItem(int category, uint8_t item_id, int count)
{
    return Item_Remove(category, item_id, count, 0) != 0 ? 1 : 0;
}

uint8_t AlwaysSortFixtureItemID(int category, int slot)
{
    return g_ItemCategoryIds[category][slot];
}

uint8_t AlwaysSortFixtureItemCount(int category, int slot)
{
    return g_ItemCategoryCounts[category][slot];
}

int AlwaysSortFixtureAddAbility(int ability_id, int char_index, int to_stock)
{
    const int added = Char_AbilityAdd(ability_id, char_index, to_stock, 0);
    if (added != 0)
    {
        if (to_stock != 0)
        {
            (void)HOOK_EVENT(HOOK_MENU_OPEN);
        }
        else
        {
            (void)HOOK_EVENT(HOOK_SKILL_LEARNED, char_index, ability_id);
        }
    }
    return added;
}

uint8_t AlwaysSortFixtureCharAbility(int char_index, int group, int slot)
{
    switch (group)
    {
    case ABILITY_TYPE_HEAL:
        return g_SaveData.characters[char_index].abilities.healing[slot];
    case ABILITY_TYPE_ASSIST:
        return g_SaveData.characters[char_index].abilities.assist[slot];
    case ABILITY_TYPE_ATTACK:
        return g_SaveData.characters[char_index].abilities.attack[slot];
    case ABILITY_TYPE_SKILL:
        return g_SaveData.characters[char_index].abilities.skill[slot];
    default:
        return 0;
    }
}

uint8_t AlwaysSortFixtureStockAbility(int slot)
{
    return g_SaveData.ability_stock[slot];
}

void AlwaysSortFixtureSeedItem(int category, int slot, uint8_t item_id, uint8_t count)
{
    g_ItemCategoryIds[category][slot] = item_id;
    g_ItemCategoryCounts[category][slot] = count;
}

void AlwaysSortFixtureSeedMemberAbility(int member_slot, int slot, uint8_t ability_id)
{
    g_Game.members[member_slot].chr.abilities.attack[slot] = ability_id;
}

uint8_t AlwaysSortFixtureMemberAbility(int member_slot, int slot)
{
    return g_Game.members[member_slot].chr.abilities.attack[slot];
}

void AlwaysSortFixtureFireBattleEvent(int event_id, int arg)
{
    switch (event_id)
    {
    case 0:
        (void)HOOK_EVENT(HOOK_BATTLE_START);
        break;
    case 1:
        (void)HOOK_EVENT(HOOK_TURN_END, arg);
        break;
    case 2:
        (void)HOOK_EVENT(HOOK_BATTLE_END, arg);
        break;
    default:
        break;
    }
}
