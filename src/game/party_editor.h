#ifndef BOF3_GAME_PARTY_EDITOR_H
#define BOF3_GAME_PARTY_EDITOR_H

#include "formulas/formula_profile.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct Bof3PartyEditorSnapshot
    {
        int joined;
        char name[16];
        int level;
        uint32_t exp;
        int hp;
        int max_hp;
        int ap;
        int max_ap;
        int base_hp;
        int base_ap;
        int base_power;
        int base_defense;
        int base_agility;
        int base_intelligence;
        int live_power;
        int live_defense;
        int live_agility;
        int live_intelligence;
        int master_id;
        int master_level;
        int skill_count;
    } Bof3PartyEditorSnapshot;

    typedef struct Bof3PartyEditorEdit
    {
        int base_hp;
        int base_ap;
        int base_power;
        int base_defense;
        int base_agility;
        int base_intelligence;
        int master_id;
        int master_level;
    } Bof3PartyEditorEdit;

    int Bof3PartyEditorCharacterCount(void);
    int Bof3PartyEditorRead(int index, Bof3PartyEditorSnapshot* out);
    int Bof3PartyEditorWrite(int index, const Bof3PartyEditorEdit* edit);
    int Bof3PartyEditorSetLevel(int index, int target_level);
    int Bof3PartyEditorResetAllToLevel1(void);
    int Bof3PartyEditorResetToDefaults(int index);
    int Bof3PartyEditorResetAllToDefaults(void);
    void Bof3PartyEditorNoteLevelUp(int index);
    void Bof3PartyEditorReset(void);
    void Bof3PartyEditorDropRegrantedAbilities(void);
    int Bof3PartyEditorStashSkills(int index);
    int Bof3PartyEditorMasterCount(void);
    const char* Bof3PartyEditorMasterName(int master_id);
    uint32_t Bof3PartyEditorReadZenny(void);
    void Bof3PartyEditorWriteZenny(uint32_t amount);
    uint32_t Bof3PartyEditorNextLevelExp(int index);
    int Bof3AbilityIsOffensiveMagic(int ability_id);

    /* Active formula profile used by SetLevel/Write/NextLevelExp. Passing NULL resets to Retail.
     * Invalid profiles are rejected and leave the active profile unchanged. */
    int PartyEditorSetFormulaProfile(const FormulaProfile* profile);
    int PartyEditorGetFormulaProfile(FormulaProfile* out);
    int PartyEditorLevelCap(void);

#ifdef __cplusplus
}
#endif

#endif
