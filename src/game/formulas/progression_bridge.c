/* C bridge for the decomp level-growth table so the C++ progression module needs no decomp headers
 * and still observes the host's level_growth table redirect. */
#include "game/character.h"

const void* FormulasLevelGrowthTable(void);

const void* FormulasLevelGrowthTable(void)
{
    return &g_LevelGrowth[0][0];
}
