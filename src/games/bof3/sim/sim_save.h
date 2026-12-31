#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
  #ifndef NDEBUG
    #include "sdk/runtime/sim_setup_iface.h"

namespace bof3
{
class SimBattle
{
public:
    bool Queue(const runtime::BattlePreview& preview, std::string& error);
    void Observe();
    void Stop();

private:
    enum class Phase
    {
        Idle,
        Queued,
        Arena,
        LoadingCode,
        LoadingSprites,
        Entering,
        Ready,
        Casting,
        Control,
        Finished
    };
    runtime::BattlePreview m_preview;
    Phase m_phase = Phase::Idle;
    int m_selection = -1;
    int m_action = -1;
    int m_hold = 0;
    bool m_restoring = false;
    std::array<std::uint8_t, 3> m_party{};
    void Start();
    void ReturnToField();
    void LoadParty(bool restoring);
    void AdvanceTurn(std::uint8_t enemy);
};
}
  #endif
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
    void SimResolveBattleStep(int encounter);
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
