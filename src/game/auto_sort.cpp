#include "auto_sort.h"

#include <common/util.h>
#include <cstddef>
#include <cstdint>
#include <game/ability.h>
#include <game/character.h>
#include <game/game.h>
#include <game/item.h>
#include <game/records.h>
#include <menu/inventory.h>
#include <menu/save_data.h>
#include <platform/native/types.h>

extern "C"
{
#include "engine/party/item/item.h"
}
#include "hooks/mods.h"

static int SortOrderValidForItemCategory(u8 category, int32_t order)
{
    switch (category)
    {
    case ITEM_CATEGORY_ITEM:
        return order == HOOK_SORT_ORDER_ITEM_NORMAL || order == HOOK_SORT_ORDER_ITEM_COMBAT;
    case ITEM_CATEGORY_WEAPON:
        return order == HOOK_SORT_ORDER_WEAPON_POWER;
    case ITEM_CATEGORY_ARMOR:
        return order == HOOK_SORT_ORDER_ARMOR_DEFENSE || order == HOOK_SORT_ORDER_TYPE;
    case ITEM_CATEGORY_ACCESSORY:
        return order == HOOK_SORT_ORDER_TYPE;
    default:
        return 0;
    }
}

static int ItemFlagShouldSwap(u8 left, u8 right, u32 flag)
{
    if (left >= ITEM_COUNT || right >= ITEM_COUNT)
    {
        return 0;
    }
    return !(g_Items[left].flags & flag) && (g_Items[right].flags & flag);
}

static int EquipPowerShouldSwap(u8 left, u8 right, int is_weapon)
{
    if (is_weapon)
    {
        return left < WEAPON_COUNT && right < WEAPON_COUNT &&
               g_Weapons[left].power < g_Weapons[right].power;
    }
    return left < ARMOR_COUNT && right < ARMOR_COUNT &&
           g_Armors[left].power < g_Armors[right].power;
}

static int ItemIconShouldSwap(u8 category, u8 left, u8 right)
{
    if (category == ITEM_CATEGORY_ARMOR && (left >= ARMOR_COUNT || right >= ARMOR_COUNT))
    {
        return 0;
    }
    if (category == ITEM_CATEGORY_ACCESSORY &&
        (left >= ACCESSORY_COUNT || right >= ACCESSORY_COUNT))
    {
        return 0;
    }
    return (u8)Item_GetIcon((ItemCategory)category, left) >
           (u8)Item_GetIcon((ItemCategory)category, right);
}

static int ItemSortShouldSwap(u8 category, int32_t order, u8 left, u8 right)
{
    switch (order)
    {
    case HOOK_SORT_ORDER_ITEM_NORMAL:
        return ItemFlagShouldSwap(left, right, ITEM_TARGET_BOTH);
    case HOOK_SORT_ORDER_ITEM_COMBAT:
        return ItemFlagShouldSwap(left, right, ITEM_TARGET_SELECTABLE);
    case HOOK_SORT_ORDER_WEAPON_POWER:
        return EquipPowerShouldSwap(left, right, 1);
    case HOOK_SORT_ORDER_ARMOR_DEFENSE:
        return EquipPowerShouldSwap(left, right, 0);
    case HOOK_SORT_ORDER_TYPE:
        return ItemIconShouldSwap(category, left, right);
    default:
        return 0;
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void SortItems(u8 category, int32_t order)
{
    u8* ids;
    u8* counts;
    unsigned i;
    unsigned j;
    u8 tmp;

    if (category > ITEM_CATEGORY_ACCESSORY || !SortOrderValidForItemCategory(category, order))
    {
        return;
    }
    ids = g_ItemCategoryIds[category];
    counts = g_ItemCategoryCounts[category];
    for (i = 0; i < INV_SLOTS_PER_CATEGORY - 1U; ++i)
    {
        for (j = 0; j < INV_SLOTS_PER_CATEGORY - 1U - i; ++j)
        {
            if (ids[j] == 0U && ids[j + 1U] != 0U)
            {
                tmp = ids[j];
                ids[j] = ids[j + 1U];
                ids[j + 1U] = tmp;
                tmp = counts[j];
                counts[j] = counts[j + 1U];
                counts[j + 1U] = tmp;
            }
        }
    }
    for (i = 0; i < INV_SLOTS_PER_CATEGORY - 1U; ++i)
    {
        for (j = 0; j < INV_SLOTS_PER_CATEGORY - 1U - i; ++j)
        {
            if (ids[j] != 0U && ids[j + 1U] != 0U &&
                ItemSortShouldSwap(category, order, ids[j], ids[j + 1U]))
            {
                tmp = ids[j];
                ids[j] = ids[j + 1U];
                ids[j + 1U] = tmp;
                tmp = counts[j];
                counts[j] = counts[j + 1U];
                counts[j + 1U] = tmp;
            }
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void SortAbilityBuffer(u8* list, unsigned count, int32_t order)
{
    unsigned i;
    unsigned j;
    u8 tmp;

    if (list == nullptr || count < 2U ||
        (order != HOOK_SORT_ORDER_AP_DESC && order != HOOK_SORT_ORDER_AP_ASC))
    {
        return;
    }
    for (i = 0; i < count - 1U; ++i)
    {
        for (j = 0; j < count - 1U - i; ++j)
        {
            if (list[j] == 0U && list[j + 1U] != 0U)
            {
                tmp = list[j];
                list[j] = list[j + 1U];
                list[j + 1U] = tmp;
            }
        }
    }
    for (i = 0; i < count - 1U; ++i)
    {
        for (j = 0; j < count - 1U - i; ++j)
        {
            if (list[j] != 0U && list[j + 1U] != 0U && list[j] < ABILITY_COUNT &&
                list[j + 1U] < ABILITY_COUNT)
            {
                const int swap = (order == HOOK_SORT_ORDER_AP_DESC)
                                     ? (g_Abilities[list[j]].cost < g_Abilities[list[j + 1U]].cost)
                                     : (g_Abilities[list[j]].cost > g_Abilities[list[j + 1U]].cost);
                if (swap)
                {
                    tmp = list[j];
                    list[j] = list[j + 1U];
                    list[j + 1U] = tmp;
                }
            }
        }
    }
}

static void SortCharacterAbilities(u8 character_index, u8 ability_type, int32_t order)
{
    Character* record;
    u8* list;

    if (character_index >= CHAR_INDEX_COUNT || ability_type > ABILITY_TYPE_SKILL)
    {
        return;
    }
    record = &g_SaveData.characters[character_index];
    switch (ability_type)
    {
    case ABILITY_TYPE_HEAL:
        list = record->abilities.healing;
        break;
    case ABILITY_TYPE_ASSIST:
        list = record->abilities.assist;
        break;
    case ABILITY_TYPE_ATTACK:
        list = record->abilities.attack;
        break;
    case ABILITY_TYPE_SKILL:
        list = record->abilities.skill;
        break;
    default:
        return;
    }
    SortAbilityBuffer(list, CHARACTER_ABILITY_COUNT, order);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void AutoSortApply(int list_id, int character_index, int ability_id, const int32_t* orders,
                   size_t count)
{
    if (orders == nullptr || count < HOOK_SORT_LIST_COUNT)
    {
        return;
    }
    if (list_id >= HOOK_SORT_LIST_ITEMS && list_id <= HOOK_SORT_LIST_ACCESSORIES)
    {
        SortItems((u8)list_id, orders[list_id]);
        return;
    }
    if (list_id >= HOOK_SORT_LIST_ABILITIES_HEAL && list_id <= HOOK_SORT_LIST_ABILITIES_SKILL)
    {
        u8 chr;
        const u8 group = (u8)(list_id - HOOK_SORT_LIST_ABILITIES_HEAL);
        for (chr = 0; chr < CHAR_INDEX_COUNT; ++chr)
        {
            SortCharacterAbilities(chr, group, orders[list_id]);
        }
        return;
    }
    if (list_id == HOOK_SORT_LIST_ABILITY_STOCK)
    {
        SortAbilityBuffer(g_SaveData.ability_stock, ABILITY_STOCK_SLOT_COUNT,
                          orders[HOOK_SORT_LIST_ABILITY_STOCK]);
        return;
    }
    if (ability_id > 0 && character_index >= 0 && character_index < CHAR_INDEX_COUNT)
    {
        const u8 group = (u8)(g_Abilities[ability_id & BYTE_MASK].type & 3U);
        SortCharacterAbilities((u8)character_index, group,
                               orders[HOOK_SORT_LIST_ABILITIES_HEAL + group]);
        return;
    }
    {
        u8 cat;
        u8 chr;
        u8 group;
        for (cat = ITEM_CATEGORY_ITEM; cat <= ITEM_CATEGORY_ACCESSORY; ++cat)
        {
            SortItems(cat, orders[cat]);
        }
        for (chr = 0; chr < CHAR_INDEX_COUNT; ++chr)
        {
            for (group = ABILITY_TYPE_HEAL; group <= ABILITY_TYPE_SKILL; ++group)
            {
                SortCharacterAbilities(chr, group, orders[HOOK_SORT_LIST_ABILITIES_HEAL + group]);
            }
        }
        SortAbilityBuffer(g_SaveData.ability_stock, ABILITY_STOCK_SLOT_COUNT,
                          orders[HOOK_SORT_LIST_ABILITY_STOCK]);
    }
}
