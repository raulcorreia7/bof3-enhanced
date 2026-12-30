#include "data_tables.h"

#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/records.h"

#include "hooks/mods.h"
#include "mod/mod_api.h"

#include <area/area.h>
#include <area/map.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <game/game.h>
#include <slus/data.h>
#include <vector>
// clang-format off
// data.h uses WorldMapPoint from area/map.h.
#include <engine/game/00/data.h>
// clang-format on

static const uint8_t kCategoryCounts[] = {
    [ITEM_CATEGORY_ITEM] = ITEM_COUNT,        [ITEM_CATEGORY_WEAPON] = WEAPON_COUNT,
    [ITEM_CATEGORY_ARMOR] = ARMOR_COUNT,      [ITEM_CATEGORY_ACCESSORY] = ACCESSORY_COUNT,
    [ITEM_CATEGORY_VITAL] = VITAL_ITEM_COUNT,
};

static int ValidShop(const void* row)
{
    const auto* shop = static_cast<const ShopStock*>(row);
    uint32_t slot;

    if (shop->item_count > SHOP_STOCK_MAX)
    {
        return 0;
    }
    for (slot = 0; slot < shop->item_count; slot++)
    {
        const ShopStockItem* item = &shop->slots[slot];
        if (item->item_type >= sizeof(kCategoryCounts) ||
            item->item_index >= kCategoryCounts[item->item_type])
        {
            return 0;
        }
    }
    return 1;
}

/* Rejects raw byte overrides for pointer-bearing or const-storage tables (e.g. g_AreaLoads,
 * g_WorldMapRegions) so DataTables_Find stays descriptive without allowing raw pointer writes or
 * exposing raw host pointers to ScriptMemory(). */
static int RejectPointerRow(const void* row)
{
    (void)row;
    return 0;
}

/* DataTables_Find intentionally exposes the retail backing arrays (not HOOK_TABLE_BASE redirects)
 * so both in-place row patching and expanded-table copying read the original retail bytes. */
#undef g_Items
#undef g_Abilities
#undef g_GameShopStock
#undef g_LevelGrowth
#undef g_Weapons
#undef g_Armors
#undef g_Accessories
#undef g_VitalItems
#undef g_AreaLoads
#undef g_WorldMapRegions
#undef g_WorldMapDestinations

static const DataTable kTables[] = {
    {(void*)g_Items, nullptr, ITEM_COUNT, HOOK_ROW_ITEMS, sizeof(Item)},
    {(void*)g_Abilities, nullptr, ABILITY_COUNT, HOOK_ROW_ABILITIES, sizeof(Ability)},
    {(void*)g_GameShopStock, ValidShop, SHOP_COUNT, HOOK_ROW_SHOP_STOCKS, sizeof(ShopStock)},
    {(void*)g_LevelGrowth, nullptr, LEVEL_GROWTH_CHARACTER_COUNT * LEVEL_GROWTH_LEVEL_COUNT,
     HOOK_ROW_LEVEL_GROWTHS, sizeof(LevelGrowth)},
    {(void*)g_Weapons, nullptr, WEAPON_COUNT, HOOK_ROW_WEAPONS, sizeof(Weapon)},
    {(void*)g_Armors, nullptr, ARMOR_COUNT, HOOK_ROW_ARMORS, sizeof(Armor)},
    {(void*)g_Accessories, nullptr, ACCESSORY_COUNT, HOOK_ROW_ACCESSORIES, sizeof(Accessory)},
    {(void*)g_VitalItems, nullptr, VITAL_ITEM_COUNT, HOOK_ROW_VITAL_ITEMS, sizeof(VitalItem)},
    {(void*)(uintptr_t)g_AreaLoads, RejectPointerRow, AREA_COUNT, HOOK_ROW_AREA_LOADS,
     sizeof(AreaLoad*)},
    {(void*)g_WorldMapRegions, RejectPointerRow, WORLD_MAP_REGION_COUNT, HOOK_ROW_WORLD_MAP_REGIONS,
     sizeof(WorldMapRegion)},
    {(void*)g_WorldMapDestinations, nullptr, WORLD_MAP_DESTINATION_COUNT,
     HOOK_ROW_WORLD_MAP_DESTINATIONS, sizeof(WorldMapDestination)},
};

static constexpr size_t kTableCount = sizeof(kTables) / sizeof(kTables[0]);
static std::array<std::vector<uint8_t>, kTableCount> s_original_tables;

static size_t FindTableSlot(const DataTable* table)
{
    if (table == nullptr)
    {
        return kTableCount;
    }
    for (size_t i = 0; i < kTableCount; ++i)
    {
        if (&kTables[i] == table || kTables[i].row == table->row)
        {
            return i;
        }
    }
    return kTableCount;
}

static void EnsureOriginalBackup(size_t slot, const DataTable* table)
{
    if (slot >= kTableCount || table == nullptr || table->base == nullptr ||
        table->valid == RejectPointerRow)
    {
        return;
    }
    auto& backup = s_original_tables[slot];
    const size_t total_bytes = static_cast<size_t>(table->count) * table->size;
    if (backup.empty() && total_bytes > 0U)
    {
        backup.resize(total_bytes);
        memcpy(backup.data(), table->base, total_bytes);
    }
}

void DataTables_Backup(const DataTable* table)
{
    const size_t slot = FindTableSlot(table);
    if (slot < kTableCount)
    {
        EnsureOriginalBackup(slot, &kTables[slot]);
    }
}

void DataTables_BackupAll(void)
{
    for (size_t i = 0; i < kTableCount; ++i)
    {
        EnsureOriginalBackup(i, &kTables[i]);
    }
}

const void* DataTables_OriginalRow(const DataTable* table, uint32_t index)
{
    const size_t slot = FindTableSlot(table);
    if (slot >= kTableCount || index >= kTables[slot].count ||
        kTables[slot].valid == RejectPointerRow)
    {
        return nullptr;
    }
    EnsureOriginalBackup(slot, &kTables[slot]);
    const auto& backup = s_original_tables[slot];
    const size_t offset = static_cast<size_t>(index) * kTables[slot].size;
    if (offset + kTables[slot].size > backup.size())
    {
        return nullptr;
    }
    return backup.data() + offset;
}

int DataTables_RestoreRow(const DataTable* table, uint32_t index)
{
    const size_t slot = FindTableSlot(table);
    if (slot >= kTableCount || index >= kTables[slot].count || kTables[slot].base == nullptr ||
        kTables[slot].valid == RejectPointerRow)
    {
        return 0;
    }
    const auto& backup = s_original_tables[slot];
    const size_t offset = static_cast<size_t>(index) * kTables[slot].size;
    if (offset + kTables[slot].size > backup.size())
    {
        return 0;
    }
    memcpy(static_cast<uint8_t*>(kTables[slot].base) + offset, backup.data() + offset,
           kTables[slot].size);
    return 1;
}

void DataTables_Restore(const DataTable* table)
{
    const size_t slot = FindTableSlot(table);
    if (slot >= kTableCount)
    {
        return;
    }
    const auto& backup = s_original_tables[slot];
    if (!backup.empty() && kTables[slot].base != nullptr)
    {
        memcpy(kTables[slot].base, backup.data(), backup.size());
    }
}

void DataTables_RestoreAll(void)
{
    for (size_t i = 0; i < kTableCount; ++i)
    {
        const auto& backup = s_original_tables[i];
        if (!backup.empty() && kTables[i].base != nullptr)
        {
            memcpy(kTables[i].base, backup.data(), backup.size());
        }
    }
}

const DataTable* DataTables_Find(uint16_t row)
{
    size_t i;

    for (i = 0; i < sizeof(kTables) / sizeof(kTables[0]); i++)
    {
        if (kTables[i].row == row)
        {
            return &kTables[i];
        }
    }
    return nullptr;
}

static int ValidRows(const DataTable* table, const ModRowOverride* rows, uint32_t count)
{
    uint32_t i;

    if (rows == nullptr)
    {
        return 0;
    }
    for (i = 0; i < count; i++)
    {
        if (rows[i].bytes == nullptr || rows[i].size != table->size ||
            rows[i].index >= table->count ||
            (table->valid != nullptr && !table->valid(rows[i].bytes)))
        {
            return 0;
        }
    }
    return 1;
}

int DataTables_Apply(const ModHost* host, const DataTable* table)
{
    const ModRowOverride* rows = nullptr;
    uint32_t count;
    uint32_t i;

    if (host == nullptr || host->rows == nullptr || table == nullptr)
    {
        return 0;
    }
    count = host->rows(host->context, table->row, &rows);
    if (count == 0)
    {
        return 0;
    }
    if (!ValidRows(table, rows, count))
    {
        if (host->reject_rows != nullptr)
        {
            host->reject_rows(host->context, table->row);
        }
        return 0;
    }
    const size_t slot = FindTableSlot(table);
    EnsureOriginalBackup(slot, table);
    DataTables_Restore(table);
    for (i = 0; i < count; i++)
    {
        memcpy((uint8_t*)table->base + ((size_t)rows[i].index * table->size), rows[i].bytes,
               table->size);
    }
    return 1;
}
