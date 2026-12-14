#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kBof3SimDefaultCoord = 0x00100000
    };

    void Bof3SimApplyCharacterLevels(int level);
    void Bof3SimApplyParty(const uint8_t* party, size_t count);
    void Bof3SimClearInventory(void);
    void Bof3SimFillInventory(void);
    void Bof3SimSetZenny(uint32_t zenny);
    void Bof3SimApplyMaxCounters(void);
    void Bof3SimApplyMagic(int magic);
    void Bof3SimSetScenario(int scenario);
    void Bof3SimSetGameRequest(uint8_t request);
    void Bof3SimRequestArea(uint16_t area, int32_t x, int32_t y, uint8_t facing);
    void Bof3SimStartBattle(uint32_t group);
    void Bof3SimSetVideoMode(int pal);

#ifdef __cplusplus
}
#endif
