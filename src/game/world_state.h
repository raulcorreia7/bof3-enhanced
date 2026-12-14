#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kWorldPartyCapacity = 3,
        kWorldEnemyCapacity = 8
    };

    typedef struct Bof3WorldPartyMember
    {
        uint32_t id;
        uint32_t level;
        uint32_t hp;
        uint32_t max_hp;
        uint32_t ap;
        uint32_t max_ap;
    } Bof3WorldPartyMember;

    typedef struct Bof3WorldEnemy
    {
        uint32_t slot;
        uint32_t type;
        uint32_t hp;
        uint32_t max_hp;
        uint32_t status;
    } Bof3WorldEnemy;

    typedef struct Bof3WorldState
    {
        int32_t scenario_id;
        int32_t scenario_step;
        uint32_t zenny;
        uint32_t battle_count;
        Bof3WorldPartyMember party[kWorldPartyCapacity];
        uint32_t party_count;
        uint32_t encounter;
        uint32_t round;
        int has_battle;
        int has_position;
        Bof3WorldEnemy enemies[kWorldEnemyCapacity];
        uint32_t enemy_count;
        int is_random;
    } Bof3WorldState;

    Bof3WorldState Bof3ReadWorld(void);

#ifdef __cplusplus
}
#endif
