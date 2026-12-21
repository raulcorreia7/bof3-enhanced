#include "inventory_edit.h"

#include <utility>

extern "C"
{
#include "game/item.h"
#include "game/records.h"

#include "menu/inventory.h"
#include "menu/save_data.h"
#include "platform/native/types.h"
}

extern "C" int Bof3InventoryEdit(int category, int item, int count)
{
    static const int s_limits[] = {ITEM_COUNT, WEAPON_COUNT, ARMOR_COUNT, ACCESSORY_COUNT,
                                   VITAL_ITEM_COUNT};
    if (category < 0 || category > ITEM_CATEGORY_VITAL || item <= 0 || item >= s_limits[category] ||
        count > ITEM_STACK_MAX)
    {
        return -1;
    }
    const int vital = category == ITEM_CATEGORY_VITAL;
    if (vital && count > 1)
    {
        return -1;
    }
    const int slots = vital ? INV_VITAL_ITEM_SLOTS : INV_SLOTS_PER_CATEGORY;
    u8* ids = vital ? g_SaveData.vital_item_ids : g_SaveData.inventory_ids[category];
    u8* counts = vital ? nullptr : g_SaveData.inventory_counts[category];
    int empty = -1;
    for (int i = 0; i < slots; ++i)
    {
        if (std::cmp_equal(ids[i], item))
        {
            if (count < 0)
            {
                return vital ? 1 : counts[i];
            }
            if (!count)
            {
                ids[i] = 0;
            }
            if (counts)
            {
                counts[i] = (u8)count;
            }
            return count;
        }
        if (!ids[i] && empty < 0)
        {
            empty = i;
        }
    }
    if (count <= 0)
    {
        return 0;
    }
    if (empty < 0)
    {
        return -1;
    }
    ids[empty] = (u8)item;
    if (counts)
    {
        counts[empty] = (u8)count;
    }
    return count;
}
