#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

    // Sets or queries one inventory slot. count < 0 queries the current count.
    // Returns the resulting count, or -1 for an invalid category/item/count or a full category.
    int Bof3InventoryEdit(int category, int item, int count);

#ifdef __cplusplus
}
#endif
