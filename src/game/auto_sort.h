#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    void Bof3AutoSortApply(int list_id, int character_index, int ability_id, const int32_t* orders,
                           size_t count);

#ifdef __cplusplus
}
#endif
