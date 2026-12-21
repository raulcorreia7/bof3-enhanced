#include "game/game.h"
#include "game/state.h"

#include "engine/game/00/game_00.h"
#include "engine/slus/slus.h"
#include "match/bss_aliases.h"
#include "overlays/area/area048/13/area048_13.h"
#include "platform/mem.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "sys/actor.h"

#include <stdio.h>
#include <string.h>

static int CheckPartyActorSelectors(void)
{
    VECTOR first;
    VECTOR out;
    Actor* actors = &g_Actors[30];
    s32 selector;
    s32 i;

    memset(&g_Actors, 0, sizeof(g_Actors));
    g_GameArea.area_id = 48;
    g_ScratchPad.self = (struct Self*)&g_Actors[0];

    for (i = 0; i < 4; i++)
    {
        actors[i].pos.x.fixed = (0x100 + i) << 16;
        actors[i].pos.y.fixed = (0x200 + (i * 2)) << 16;
        COORD_INT(actors[i].pos.z) = (s16)(0x300 + (i * 3));
        actors[i].angle.x = 0;
        actors[i].angle.y = 0;
        actors[i].angle.z = 0;
    }

    Area_GetActorSelectorPos(&first, 0, 0);
    for (selector = 0; selector < 4; selector++)
    {
        Area_GetActorSelectorPos(&out, selector, 0);
        if (out.vx - first.vx != actors[selector].pos.x.fixed - actors[0].pos.x.fixed ||
            out.vy - first.vy != actors[selector].pos.y.fixed - actors[0].pos.y.fixed ||
            out.vz - first.vz != COORD_INT(actors[selector].pos.z) - COORD_INT(actors[0].pos.z))
        {
            fprintf(stderr, "selector %d selected the wrong party actor\n", (int)selector);
            return 1;
        }
    }

    Area_GetActorSelectorPos(&out, 4, 0);
    if (out.vx != first.vx || out.vy != first.vy || out.vz != first.vz)
    {
        fprintf(stderr, "out-of-range selector did not fall back to party actor 0\n");
        return 1;
    }

    return 0;
}

static int CheckCrystalCharge(void)
{
    Actor crystal;
    s32 i;

    memset(&crystal, 0, sizeof(crystal));
    g_CurrentActor = &crystal;
    g_Game.members[0].chr.character_id = 1; /* Nina: g_CharSlot[1] == 1 */
    g_AreaTowerLightCount = 0;
    g_SndBankHeaders[SND_BANK_AREA] = (s32)0x80000000U;

    for (i = 0; i < 9; i++)
    {
        Area_LightCountBump();
    }
    if (g_AreaTowerLightCount != 8U)
    {
        fprintf(stderr, "nine hits left light count %u, expected 8\n",
                (unsigned)g_AreaTowerLightCount);
        return 1;
    }

    Area_PoseByLightCount();
    if (crystal.script_index != 8U || crystal.script_cursor != 0xFFFEU)
    {
        fprintf(stderr, "light 8 selected script %u cursor %#x\n", (unsigned)crystal.script_index,
                (unsigned)crystal.script_cursor);
        return 1;
    }

    g_Game.members[0].chr.character_id = 0; /* Ryu: g_CharSlot[0] == 0 */
    g_AreaTowerLightCount = 0;
    Area_LightCountBump();
    if (g_AreaTowerLightCount != 0U)
    {
        fprintf(stderr, "non-Nina leader changed the light count\n");
        return 1;
    }

    return 0;
}

int main(void)
{
    if (CheckPartyActorSelectors() != 0 || CheckCrystalCharge() != 0)
    {
        return 1;
    }
    puts("momo_tower_test: PASS");
    return 0;
}
