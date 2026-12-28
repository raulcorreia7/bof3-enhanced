#include "game/item.h"
#include "game/records.h"

#include "../../src/games/bof3/mods/data_tables.h"
#include "engine/game/00/game_00.h"
#include "hooks/mods.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct FakeHost
{
    const ModRowOverride* rows;
    uint32_t count;
    uint16_t row;
    uint16_t rejected;
} FakeHost;

static void Check(int ok, int line)
{
    if (!ok)
    {
        fprintf(stderr, "data_tables_test.c:%d failed\n", line);
        exit(1);
    }
}

#define CHECK(expr) Check((expr) != 0, __LINE__)

static uint32_t Rows(void* context, uint16_t row, const ModRowOverride** out)
{
    FakeHost* host = context;

    if (row != host->row)
    {
        return 0;
    }
    *out = host->rows;
    return host->count;
}

static void RejectRows(void* context, uint16_t row)
{
    ((FakeHost*)context)->rejected = row;
}

static int Apply(FakeHost* fake)
{
    const ModHost host = {
        .magic = MOD_ABI_MAGIC,
        .version = MOD_HOST_VERSION,
        .min_abi_version = MOD_HOST_MIN_ABI_VERSION,
        .edition = MOD_EDITION_ENHANCED,
        .size = sizeof(ModHost),
        .context = fake,
        .filter = NULL,
        .notify = NULL,
        .reject = NULL,
        .rows = Rows,
        .reject_rows = RejectRows,
        .func_call = NULL,
        .toggle = NULL,
        .table_base = NULL,
        .cap = NULL,
        .overlay_dispatch = NULL,
        .script_opcode = NULL,
        .emi_load_entry = NULL,
    };
    return DataTables_Apply(&host, DataTables_Find(fake->row));
}

static void TestOverrideReplacesOneRow(void)
{
    Item retail[ITEM_COUNT];
    Item once[ITEM_COUNT];
    Item changed = g_Items[ITEM_COUNT - 1];
    ModRowOverride row = {&changed, ITEM_COUNT - 1, sizeof(Item)};
    FakeHost fake = {&row, 1, HOOK_ROW_ITEMS, 0};

    memcpy(retail, g_Items, sizeof(retail));
    changed.price++;
    CHECK(Apply(&fake));
    CHECK(memcmp(&g_Items[ITEM_COUNT - 1], &changed, sizeof(Item)) == 0);
    CHECK(memcmp(g_Items, retail, sizeof(Item) * (ITEM_COUNT - 1)) == 0);
    memcpy(once, g_Items, sizeof(once));

    memcpy(g_Items, retail, sizeof(retail));
    CHECK(Apply(&fake));
    CHECK(memcmp(g_Items, once, sizeof(once)) == 0);
    memcpy(g_Items, retail, sizeof(retail));
}

static void TestNoHostKeepsRetail(void)
{
    Item retail[ITEM_COUNT];

    memcpy(retail, g_Items, sizeof(retail));
    CHECK(!DataTables_Apply(NULL, DataTables_Find(HOOK_ROW_ITEMS)));
    CHECK(DataTables_Find(HOOK_ROW_MASTER_MODIFIERS) == NULL);
    CHECK(memcmp(g_Items, retail, sizeof(retail)) == 0);
}

static void ExpectRejected(FakeHost* fake)
{
    ShopStock shops[SHOP_COUNT];
    Item items[ITEM_COUNT];

    memcpy(shops, g_GameShopStock, sizeof(shops));
    memcpy(items, g_Items, sizeof(items));
    CHECK(!Apply(fake));
    CHECK(fake->rejected == fake->row);
    CHECK(memcmp(shops, g_GameShopStock, sizeof(shops)) == 0);
    CHECK(memcmp(items, g_Items, sizeof(items)) == 0);
}

static void TestInvalidRowsAreRejected(void)
{
    const ShopStock retail_shop = g_GameShopStock[0];
    Item item = g_Items[0];
    ShopStock shop = retail_shop;
    ModRowOverride row = {&item, 0, sizeof(Item) - 1};
    FakeHost fake = {&row, 1, HOOK_ROW_ITEMS, 0};

    ExpectRejected(&fake);
    row = (ModRowOverride){&item, ITEM_COUNT, sizeof(Item)};
    ExpectRejected(&fake);
    fake = (FakeHost){NULL, 1, HOOK_ROW_ITEMS, 0};
    ExpectRejected(&fake);

    row = (ModRowOverride){&shop, 0, sizeof(ShopStock)};
    fake = (FakeHost){&row, 1, HOOK_ROW_SHOP_STOCKS, 0};
    shop.item_count = SHOP_STOCK_MAX + 1;
    ExpectRejected(&fake);
    shop.item_count = 1;
    shop.slots[0].item_type = ITEM_CATEGORY_WEAPON;
    shop.slots[0].item_index = WEAPON_COUNT;
    ExpectRejected(&fake);

    shop.slots[0].item_index = WEAPON_COUNT - 1;
    fake.rejected = 0;
    CHECK(Apply(&fake));
    CHECK(fake.rejected == 0);
    g_GameShopStock[0] = retail_shop;

    {
        const DataTable* area_loads = DataTables_Find(HOOK_ROW_AREA_LOADS);
        const DataTable* regions = DataTables_Find(HOOK_ROW_WORLD_MAP_REGIONS);
        const DataTable* destinations = DataTables_Find(HOOK_ROW_WORLD_MAP_DESTINATIONS);
        uint8_t zero[128] = {0};

        CHECK(area_loads != NULL && area_loads->size <= sizeof(zero));
        CHECK(regions != NULL && regions->size <= sizeof(zero));
        CHECK(destinations != NULL && destinations->valid == NULL);

        row = (ModRowOverride){zero, 0, area_loads->size};
        fake = (FakeHost){&row, 1, HOOK_ROW_AREA_LOADS, 0};
        CHECK(!Apply(&fake));
        CHECK(fake.rejected == HOOK_ROW_AREA_LOADS);

        row = (ModRowOverride){zero, 0, regions->size};
        fake = (FakeHost){&row, 1, HOOK_ROW_WORLD_MAP_REGIONS, 0};
        CHECK(!Apply(&fake));
        CHECK(fake.rejected == HOOK_ROW_WORLD_MAP_REGIONS);
    }
}

int RunDataTablesTest(void)
{
    TestOverrideReplacesOneRow();
    TestNoHostKeepsRetail();
    TestInvalidRowsAreRejected();
    return 0;
}
