#include "shop_purchase_fixture.h"

#include "../../src/games/bof3/port.h"

#include <game/item.h>
#include <menu/save.h>
#include <slus/exports.h>
#include <string.h>

void SAVE_BuildSlotImage(void);

uint8_t ShopFixtureBuyPhase(void)
{
    // Both SHOP and its Buy handler are the third entries in their dispatch tables.
    return g_MenuStep.step == 2 && g_MenuStep.sub_step == 2 ? g_MenuStep.state : 0;
}

void ShopFixtureSetZenny(uint32_t zenny)
{
    g_SaveData.zenny = zenny;
}

static ShopPurchaseState ReadPurchase(const SaveData* data)
{
    ShopPurchaseState state = {data->zenny, 0};
    for (size_t slot = 0; slot < INV_SLOTS_PER_CATEGORY; ++slot)
    {
        if (data->inventory_ids[ITEM_CATEGORY_ITEM][slot] == ITEM_HEALING_HERB)
        {
            state.herbs += data->inventory_counts[ITEM_CATEGORY_ITEM][slot];
        }
    }
    return state;
}

ShopPurchaseState ShopFixtureReadPurchase(void)
{
    return ReadPurchase(&g_SaveData);
}

size_t ShopFixtureBuildSave(uint8_t* file, size_t capacity)
{
    if (capacity < SAVE_FILE_SIZE)
    {
        return 0;
    }
    SAVE_BuildSlotImage();
    memcpy(file, MEM_PTR(const uint8_t, PSX_ARENA_SAVE_IMAGE - SAVE_CHECKSUM_FIRST),
           SAVE_FILE_SIZE);
    return SAVE_FILE_SIZE;
}

bool ShopFixtureReadSavedPurchase(const uint8_t* file, size_t size, ShopPurchaseState* state)
{
    if (size != SAVE_FILE_SIZE)
    {
        return false;
    }
    SaveData restored;
    memcpy(&restored, file + SAVE_CHECKSUM_FIRST, sizeof(restored));
    *state = ReadPurchase(&restored);
    return true;
}
