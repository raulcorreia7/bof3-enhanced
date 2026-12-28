#pragma once

#ifdef __cplusplus
extern "C"
{
#else
  #include <stdbool.h>
#endif

    enum
    {
        // g_GameBattleStepHandlers runs the battle overlay here, then scrolls back to the field.
        kBattleUpdateStep = 5
    };

    // The opening Whelp has no pre-transformation party member to restore.
    void PrepareWhelpBattle(void);
    bool AtBattleEntrance(void);
    unsigned CommandRound(void);
    bool CanAutoBattle(void);
    bool StartAutoBattle(void);
    // Increase pristine random enemies' HP once at the first command menu (1-100% bonus).
    bool FortifyEncounter(unsigned percent);

#ifdef __cplusplus
}
#endif
