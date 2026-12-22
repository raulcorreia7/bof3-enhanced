#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    void AlwaysSortFixtureReset(void);
    void AlwaysSortFixtureSelect(int list_id, int order);
    int AlwaysSortFixtureQueryOrder(int list_id);
    int AlwaysSortFixtureAddItem(int category, uint8_t item_id, int amount);
    int AlwaysSortFixtureRemoveItem(int category, uint8_t item_id, int count);
    uint8_t AlwaysSortFixtureItemID(int category, int slot);
    uint8_t AlwaysSortFixtureItemCount(int category, int slot);
    int AlwaysSortFixtureAddAbility(int ability_id, int char_index, int to_stock);
    uint8_t AlwaysSortFixtureCharAbility(int char_index, int group, int slot);
    uint8_t AlwaysSortFixtureStockAbility(int slot);

#ifdef __cplusplus
}
#endif
