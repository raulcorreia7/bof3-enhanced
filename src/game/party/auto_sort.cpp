#include "auto_sort.h"

#include <battle/records.h>
#include <common/util.h>
#include <cstddef>
#include <cstdint>
#include <game/ability.h>
#include <game/character.h>
#include <game/game.h>
#include <game/item.h>
#include <game/records.h>
#include <game/state.h>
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

static void CompactItemSlots(u8* ids, u8* counts)
{
    unsigned write = 0U;
    for (unsigned read = 0U; read < INV_SLOTS_PER_CATEGORY; ++read)
    {
        if (ids[read] != 0U)
        {
            if (write != read)
            {
                ids[write] = ids[read];
                counts[write] = counts[read];
                ids[read] = 0U;
                counts[read] = 0U;
            }
            ++write;
        }
    }
}

static void SortItems(u8 category, int32_t order)
{
    if (category > ITEM_CATEGORY_ACCESSORY || !SortOrderValidForItemCategory(category, order))
    {
        return;
    }
    u8* ids = g_ItemCategoryIds[category];
    u8* counts = g_ItemCategoryCounts[category];
    if (ids == nullptr || counts == nullptr)
    {
        return;
    }
    CompactItemSlots(ids, counts);
    unsigned len = 0U;
    while (len < INV_SLOTS_PER_CATEGORY && ids[len] != 0U)
    {
        ++len;
    }
    for (unsigned i = 1U; i < len; ++i)
    {
        const u8 id = ids[i];
        const u8 count = counts[i];
        if (!ItemSortShouldSwap(category, order, ids[i - 1U], id))
        {
            continue;
        }
        unsigned j = i;
        while (j > 0U && ItemSortShouldSwap(category, order, ids[j - 1U], id))
        {
            ids[j] = ids[j - 1U];
            counts[j] = counts[j - 1U];
            --j;
        }
        ids[j] = id;
        counts[j] = count;
    }
}

static bool AbilityShouldSwap(u8 left, u8 right, int32_t order) noexcept
{
    if (left == 0U || right == 0U || left >= ABILITY_COUNT || right >= ABILITY_COUNT)
    {
        return false;
    }
    return (order == HOOK_SORT_ORDER_AP_DESC) ? (g_Abilities[left].cost < g_Abilities[right].cost)
                                              : (g_Abilities[left].cost > g_Abilities[right].cost);
}

static void CompactAbilitySlots(u8* list, unsigned count)
{
    unsigned write = 0U;
    for (unsigned read = 0U; read < count; ++read)
    {
        if (list[read] != 0U)
        {
            if (write != read)
            {
                list[write] = list[read];
                list[read] = 0U;
            }
            ++write;
        }
    }
}

static void SortAbilityBuffer(u8* list, unsigned count, int32_t order)
{
    if (list == nullptr || count < 2U ||
        (order != HOOK_SORT_ORDER_AP_DESC && order != HOOK_SORT_ORDER_AP_ASC))
    {
        return;
    }
    CompactAbilitySlots(list, count);
    unsigned len = 0U;
    while (len < count && list[len] != 0U)
    {
        ++len;
    }
    for (unsigned i = 1U; i < len; ++i)
    {
        const u8 id = list[i];
        if (!AbilityShouldSwap(list[i - 1U], id, order))
        {
            continue;
        }
        unsigned j = i;
        while (j > 0U && AbilityShouldSwap(list[j - 1U], id, order))
        {
            list[j] = list[j - 1U];
            --j;
        }
        list[j] = id;
    }
}

static void SortCharacterRecordAbilities(Character* record, u8 ability_type, int32_t order)
{
    u8* list;

    if (record == nullptr || ability_type > ABILITY_TYPE_SKILL)
    {
        return;
    }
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

static void SortCharacterAbilities(u8 character_index, u8 ability_type, int32_t order)
{
    if (character_index >= CHAR_INDEX_COUNT || ability_type > ABILITY_TYPE_SKILL)
    {
        return;
    }
    Character* save_record = &g_SaveData.characters[character_index];
    SortCharacterRecordAbilities(save_record, ability_type, order);
    for (PartyMember& member : g_Game.members)
    {
        if (member.character_index == character_index ||
            (save_record->character_id != 0U &&
             member.chr.character_id == save_record->character_id))
        {
            SortCharacterRecordAbilities(&member.chr, ability_type, order);
        }
    }
}

static void SortAllLists(const int32_t* orders)
{
    for (u8 cat = ITEM_CATEGORY_ITEM; cat <= ITEM_CATEGORY_ACCESSORY; ++cat)
    {
        SortItems(cat, orders[cat]);
    }
    for (Character& character : g_SaveData.characters)
    {
        for (u8 group = ABILITY_TYPE_HEAL; group <= ABILITY_TYPE_SKILL; ++group)
        {
            SortCharacterRecordAbilities(&character, group,
                                         orders[HOOK_SORT_LIST_ABILITIES_HEAL + group]);
        }
    }
    for (PartyMember& member : g_Game.members)
    {
        for (u8 group = ABILITY_TYPE_HEAL; group <= ABILITY_TYPE_SKILL; ++group)
        {
            SortCharacterRecordAbilities(&member.chr, group,
                                         orders[HOOK_SORT_LIST_ABILITIES_HEAL + group]);
        }
    }
    SortAbilityBuffer(g_SaveData.ability_stock, ABILITY_STOCK_SLOT_COUNT,
                      orders[HOOK_SORT_LIST_ABILITY_STOCK]);
}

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
        const auto group = static_cast<u8>(list_id - HOOK_SORT_LIST_ABILITIES_HEAL);
        for (u8 chr = 0; chr < CHAR_INDEX_COUNT; ++chr)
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
    if (ability_id > 0 && static_cast<std::size_t>(ability_id) < ABILITY_COUNT &&
        character_index >= 0 && character_index < CHAR_INDEX_COUNT)
    {
        const auto group = static_cast<u8>(g_Abilities[ability_id].type & 3U);
        SortCharacterAbilities(static_cast<u8>(character_index), group,
                               orders[HOOK_SORT_LIST_ABILITIES_HEAL + group]);
        return;
    }
    SortAllLists(orders);
}
