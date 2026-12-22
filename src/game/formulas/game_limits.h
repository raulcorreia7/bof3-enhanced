#ifndef GAME_FORMULAS_GAME_LIMITS_H
#define GAME_FORMULAS_GAME_LIMITS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Every numeric limit that the retail game or hook system already owns. Keep this enum in the
     * same order as the cap keys used by the hook and mod ABIs. */
    typedef enum GameLimit
    {
        GAME_LIMIT_HP = 0,
        GAME_LIMIT_AP,
        GAME_LIMIT_STAT,
        GAME_LIMIT_LEVEL,
        GAME_LIMIT_DAMAGE,
        GAME_LIMIT_ZENNY,
        GAME_LIMIT_EXP,
        GAME_LIMIT_STACK,
        GAME_LIMIT_ENEMY_LEVEL,
        GAME_LIMIT_COUNT
    } GameLimit;

    typedef struct GameLimitValues
    {
        int32_t values[GAME_LIMIT_COUNT];
    } GameLimitValues;

    const char* GameLimitKey(GameLimit limit);
    int32_t GameLimitDefault(GameLimit limit);
    int32_t GameLimitHook(GameLimit limit);
    /* Wide 64-bit variants for Enhanced++ caps above PS1 32-bit limits. */
    int64_t GameLimitDefaultWide(GameLimit limit);
    int64_t GameLimitHookWide(GameLimit limit);
    void GameLimitDefaultsGet(GameLimitValues* out);
    void GameLimitHooksGet(GameLimitValues* out);

#ifdef __cplusplus
}
#endif

#endif
