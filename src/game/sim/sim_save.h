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
