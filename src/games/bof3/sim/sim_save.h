#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kSimDefaultCoord = 0x00100000
    };

#ifndef NDEBUG
    typedef struct SimStage
    {
        int area;
        int chapter;
        int party[3];
        int level;
        int mode;
        int enemies;
        int expected_enemies;
        int enemy_types[8];
        uint32_t genes;
    } SimStage;

    int SimPreviewAura(uint16_t status, uint16_t flags, uint8_t hint);
    int SimPreviewAbilityValid(int ability);
    int SimBattleEffectSelection(int magic);
    void SimRestorePreviewSelection(int* saved_selection);
    int SimPreviewAbility(int ability, int magic, int* saved_selection);
    int SimStartStage(int area, int encounter);
    int SimReadStage(int area, int encounter, SimStage* stage);
#endif
    void SimApplyCharacterLevels(int level);
    void SimApplyParty(const uint8_t* party, size_t count);
    void SimClearInventory(void);
    void SimFillInventory(void);
    void SimSetZenny(uint32_t zenny);
    void SimApplyMaxCounters(void);
    void SimApplyMagic(int magic);
    void SimSetScenario(int scenario);
    void SimSetGameRequest(uint8_t request);
    void SimRequestArea(uint16_t area, int32_t x, int32_t y, uint8_t facing);
    void SimStartBattle(uint32_t group);
    void SimSetVideoMode(int pal);

#ifdef __cplusplus
}
#endif
