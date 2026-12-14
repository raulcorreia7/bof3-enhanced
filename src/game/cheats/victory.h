#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct Bof3Victory
    {
        uint32_t area;
        uint32_t encounter;
        uint32_t battle_count;
        uint32_t turns;
        uint32_t exp;
        int32_t zenny;
        uint32_t wounded;
        uint32_t fallen;
        uint32_t party_count;
        uint32_t enemy_count;
    } Bof3Victory;

    int Bof3CheatReadVictory(Bof3Victory* out);
    void Bof3CheatSetRewards(uint32_t exp, int32_t zenny);
    int Bof3GrantVictoryConsumable(uint8_t item_id);

#ifdef __cplusplus
}
#endif
