#include "data_tables.h"

#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/records.h"

#include "engine/game/00/game_00.h"
#include "hooks/mods.h"

#include <string.h>

static const uint8_t s_category_counts[] = {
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
        if (item->item_type >= sizeof(s_category_counts) ||
            item->item_index >= s_category_counts[item->item_type])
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

static const DataTable s_tables[] = {
    {(void*)g_Items, NULL, ITEM_COUNT, HOOK_ROW_ITEMS, sizeof(Item)},
    {(void*)g_Abilities, NULL, ABILITY_COUNT, HOOK_ROW_ABILITIES, sizeof(Ability)},
    {(void*)g_GameShopStock, ValidShop, SHOP_COUNT, HOOK_ROW_SHOP_STOCKS, sizeof(ShopStock)},
    {(void*)g_LevelGrowth, NULL, LEVEL_GROWTH_CHARACTER_COUNT * LEVEL_GROWTH_LEVEL_COUNT,
     HOOK_ROW_LEVEL_GROWTHS, sizeof(LevelGrowth)},
    {(void*)g_Weapons, NULL, WEAPON_COUNT, HOOK_ROW_WEAPONS, sizeof(Weapon)},
    {(void*)g_Armors, NULL, ARMOR_COUNT, HOOK_ROW_ARMORS, sizeof(Armor)},
    {(void*)g_Accessories, NULL, ACCESSORY_COUNT, HOOK_ROW_ACCESSORIES, sizeof(Accessory)},
    {(void*)g_VitalItems, NULL, VITAL_ITEM_COUNT, HOOK_ROW_VITAL_ITEMS, sizeof(VitalItem)},
    {(void*)(uintptr_t)g_AreaLoads, RejectPointerRow, AREA_COUNT, HOOK_ROW_AREA_LOADS,
     sizeof(AreaLoad*)},
    {(void*)g_WorldMapRegions, RejectPointerRow, WORLD_MAP_REGION_COUNT, HOOK_ROW_WORLD_MAP_REGIONS,
     sizeof(WorldMapRegion)},
    {(void*)g_WorldMapDestinations, NULL, WORLD_MAP_DESTINATION_COUNT,
     HOOK_ROW_WORLD_MAP_DESTINATIONS, sizeof(WorldMapDestination)},
};

const DataTable* DataTables_Find(uint16_t row)
{
    size_t i;

    for (i = 0; i < sizeof(s_tables) / sizeof(s_tables[0]); i++)
    {
        if (s_tables[i].row == row)
        {
            return &s_tables[i];
        }
    }
    return NULL;
}

static int ValidRows(const DataTable* table, const ModRowOverride* rows, uint32_t count)
{
    uint32_t i;

    if (rows == NULL)
    {
        return 0;
    }
    for (i = 0; i < count; i++)
    {
        if (rows[i].bytes == NULL || rows[i].size != table->size || rows[i].index >= table->count ||
            (table->valid != NULL && !table->valid(rows[i].bytes)))
        {
            return 0;
        }
    }
    return 1;
}

int DataTables_Apply(const ModHost* host, const DataTable* table)
{
    const ModRowOverride* rows = NULL;
    uint32_t count;
    uint32_t i;

    if (host == NULL || host->rows == NULL || table == NULL)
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
        if (host->reject_rows != NULL)
        {
            host->reject_rows(host->context, table->row);
        }
        return 0;
    }
    for (i = 0; i < count; i++)
    {
        memcpy((uint8_t*)table->base + (size_t)rows[i].index * table->size, rows[i].bytes,
               table->size);
    }
    return 1;
}
