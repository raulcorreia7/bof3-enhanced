#ifndef GAME_PARTY_EDITOR_H
#define GAME_PARTY_EDITOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct CalcRules CalcRules;

    typedef struct PartyEditorSnapshot
    {
        int joined;
        int character_id;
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
    } PartyEditorSnapshot;

    typedef struct PartyEditorEdit
    {
        int base_hp;
        int base_ap;
        int base_power;
        int base_defense;
        int base_agility;
        int base_intelligence;
        int master_id;
        int master_level;
    } PartyEditorEdit;

    int PartyEditorCharacterCount(void);
    int PartyEditorRead(int index, PartyEditorSnapshot* out);
    int PartyEditorWrite(int index, const PartyEditorEdit* edit);
    int PartyEditorSetLevel(int index, int target_level);
    int PartyEditorResetAllToLevel1(void);
    int PartyEditorResetToDefaults(int index);
    int PartyEditorResetAllToDefaults(void);
    void PartyEditorNoteLevelUp(int index);
    void PartyEditorApplyExtendedLevelUps(int char_id, int max_level, int scaling_curve);
    void PartyEditorReset(void);
    void PartyEditorDropRegrantedAbilities(void);
    int PartyEditorStashSkills(int index);
    int PartyEditorMasterCount(void);
    const char* PartyEditorMasterName(int master_id);

    enum
    {
        PARTY_EDITOR_MAX_MASTER_SKILLS = 5
    };

    typedef struct PartyEditorMasterInfo
    {
        int hp;
        int ap;
        int power;
        int defense;
        int agility;
        int intelligence;
        int skill_levels[PARTY_EDITOR_MAX_MASTER_SKILLS];
        int skill_count;
    } PartyEditorMasterInfo;

    int PartyEditorMasterInfoGet(int master_id, PartyEditorMasterInfo* out);
    uint32_t PartyEditorReadZenny(void);
    void PartyEditorWriteZenny(uint32_t amount);
    uint32_t PartyEditorNextLevelExp(int index);
    int AbilityScalingCategory(int ability_id);
    int AbilityIsOffensiveMagic(int ability_id);

    /* Active formula rules used by SetLevel/Write/NextLevelExp. Passing NULL resets to Retail.
     * Invalid rules are rejected and leave the active rules unchanged. */
    int PartyEditorSetCalcRules(const CalcRules* rules);
    int PartyEditorGetCalcRules(CalcRules* out);
    int PartyEditorReadSlot(int slot);
    int PartyEditorSwapSlot(int slot, int char_id);
    int PartyEditorLevelCap(void);

#ifdef __cplusplus
}
#endif

#endif
