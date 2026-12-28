#include "games/bof3/party/inventory_edit.h"

#include <limits>
#include <utility>

extern "C"
{
#include "game/item.h"
#include "game/records.h"

#include "menu/inventory.h"
#include "menu/save_data.h"
#include "platform/native/types.h"
}

namespace
{
struct InventoryStorage
{
    int slots;
    u8* ids;
    u8* counts;
};

struct InventoryLookup
{
    int existing;
    int empty;
};

bool ValidInventoryRequest(int category, int item, int count)
{
    static const int s_limits[] = {ITEM_COUNT, WEAPON_COUNT, ARMOR_COUNT, ACCESSORY_COUNT,
                                   VITAL_ITEM_COUNT};
    if (category < 0 || category > ITEM_CATEGORY_VITAL || item <= 0 ||
        std::cmp_greater(count, std::numeric_limits<u8>::max()))
    {
        return false;
    }
    if (item >= s_limits[category])
    {
        return false;
    }
    return category != ITEM_CATEGORY_VITAL || count <= 1;
}

InventoryStorage ResolveInventoryStorage(int category)
{
    if (category == ITEM_CATEGORY_VITAL)
    {
        return {INV_VITAL_ITEM_SLOTS, g_SaveData.vital_item_ids, nullptr};
    }
    return {INV_SLOTS_PER_CATEGORY, g_SaveData.inventory_ids[category],
            g_SaveData.inventory_counts[category]};
}

InventoryLookup FindInventorySlot(const InventoryStorage& storage, int item)
{
    InventoryLookup result{-1, -1};
    for (int i = 0; i < storage.slots; ++i)
    {
        if (std::cmp_equal(storage.ids[i], item))
        {
            result.existing = i;
            break;
        }
        if (storage.ids[i] == 0 && result.empty < 0)
        {
            result.empty = i;
        }
    }
    return result;
}

int UpdateExistingInventorySlot(InventoryStorage& storage, int slot, int count)
{
    if (count < 0)
    {
        return storage.counts != nullptr ? storage.counts[slot] : 1;
    }
    if (count == 0)
    {
        storage.ids[slot] = 0;
    }
    if (storage.counts != nullptr)
    {
        storage.counts[slot] = static_cast<u8>(count);
    }
    return count;
}

int AddInventoryItem(InventoryStorage& storage, int empty_slot, int item, int count)
{
    if (count <= 0)
    {
        return 0;
    }
    if (empty_slot < 0)
    {
        return -1;
    }
    storage.ids[empty_slot] = static_cast<u8>(item);
    if (storage.counts != nullptr)
    {
        storage.counts[empty_slot] = static_cast<u8>(count);
    }
    return count;
}
} // namespace

extern "C" int InventoryEdit(int category, int item, int count)
{
    if (!ValidInventoryRequest(category, item, count))
    {
        return -1;
    }
    InventoryStorage storage = ResolveInventoryStorage(category);
    const InventoryLookup lookup = FindInventorySlot(storage, item);
    if (lookup.existing >= 0)
    {
        return UpdateExistingInventorySlot(storage, lookup.existing, count);
    }
    return AddInventoryItem(storage, lookup.empty, item, count);
}
