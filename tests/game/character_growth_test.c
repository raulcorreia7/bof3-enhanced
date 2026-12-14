#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/state.h"

#include "common/util.h"
#include "engine/party/character/character.h"
#include "menu/save_data.h"
#include "party_editor.h"

#include <stdio.h>
#include <string.h>

extern Character g_NewGameCharacters[CHAR_INDEX_COUNT];

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                     \
            return false;                                                                          \
        }                                                                                          \
    } while (0)

static bool CheckLearnPurify(void)
{
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    *ryu = (Character){
        .character_id = CHAR_ID_RYU_YOUNG,
        .level = 3,
        .exp = 59,
        .master_id = GAME_NONE,
        .base = {.max_hp = 25,
                 .max_ap = 8,
                 .power = 10,
                 .defense = 12,
                 .agility = 11,
                 .intelligence = 18},
        .abilities = {.healing = {ABILITY_HEAL}},
    };

    // Ryu learns Purify when reaching level 4, at a total of 60 EXP.
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 3 && ryu->base.max_hp == 25 && ryu->base.max_ap == 8);
    CHECK(ryu->abilities.healing[0] == ABILITY_HEAL && ryu->abilities.healing[1] == ABILITY_NONE);

    ryu->exp = 60;
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 4 && ryu->base.max_hp == 29 && ryu->base.max_ap == 11);
    CHECK(ryu->base.power == 11 && ryu->base.defense == 13 && ryu->base.agility == 11 &&
          ryu->base.intelligence == 21);
    CHECK(ryu->stats.max_hp == 29 && ryu->stats.max_ap == 11);
    CHECK(ryu->abilities.healing[0] == ABILITY_HEAL && ryu->abilities.healing[1] == ABILITY_PURIFY);

    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 4 && ryu->base.max_hp == 29 && ryu->base.max_ap == 11);
    CHECK(ryu->abilities.healing[2] == ABILITY_NONE);
    return true;
}

static bool CheckMasterGrowth(void)
{
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    *ryu = (Character){
        .character_id = CHAR_ID_RYU_YOUNG,
        .level = 2,
        .exp = 30,
        .master_id = GAME_NONE,
        .base = {.max_hp = 995,
                 .max_ap = 20,
                 .power = 10,
                 .defense = 12,
                 .agility = 11,
                 .intelligence = 18},
    };
    const Character untrained = *ryu;
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 3 && ryu->base.max_hp == 998 && ryu->base.max_ap == 21);
    CHECK(ryu->base.power == 11 && ryu->base.defense == 13 && ryu->base.agility == 12 &&
          ryu->base.intelligence == 20);

    // Start from the saved bonuses an apprenticeship with Bunyan leaves on the character.
    *ryu = untrained;
    ryu->master_id = MASTER_BUNYAN;
    ryu->master_level = 2;
    ryu->level_up_modifiers[0] = 2;
    ryu->level_up_modifiers[1] = -2;
    ryu->level_up_modifiers[2] = 2;
    ryu->level_up_modifiers[3] = 1;
    ryu->level_up_modifiers[5] = -3;
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 3 && ryu->base.max_hp == 999 && ryu->base.max_ap == 20);
    CHECK(ryu->base.power == 13 && ryu->base.defense == 14 && ryu->base.agility == 12 &&
          ryu->base.intelligence == 18);
    CHECK(ryu->master_id == MASTER_BUNYAN && ryu->master_level == 2);
    return true;
}

static void ResetAllSaveState(void)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memcpy(g_SaveData.characters, g_NewGameCharacters, sizeof(g_NewGameCharacters));
}

static bool CheckEditorResetKeepsAbilitiesAndMaster(void)
{
    ResetAllSaveState();
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    ryu->level = 16;
    ryu->exp = 5505;
    ryu->hp = 40;
    ryu->ap = 12;
    ryu->fatigue = 3;
    ryu->status = STATUS_POISONED;
    ryu->equip.weapon = WEAPON_DAGGER;
    ryu->equip.armor = ARMOR_CLOTHING;
    ryu->master_id = MASTER_BUNYAN;
    ryu->master_level = 10;
    ryu->level_up_modifiers[0] = 2;
    ryu->level_up_modifiers[1] = -2;
    ryu->level_up_modifiers[2] = 2;
    ryu->level_up_modifiers[3] = 1;
    ryu->level_up_modifiers[4] = 0;
    ryu->level_up_modifiers[5] = -3;
    ryu->base.max_hp = 82;
    ryu->base.max_ap = 56;
    ryu->base.power = 44;
    ryu->base.defense = 39;
    ryu->base.agility = 21;
    ryu->base.intelligence = 54;
    ryu->abilities.healing[0] = ABILITY_HEAL;
    ryu->abilities.healing[1] = ABILITY_PURIFY;
    ryu->abilities.healing[2] = ABILITY_REJUVENATE;
    ryu->abilities.assist[0] = ABILITY_PROTECT;
    ryu->abilities.assist[1] = ABILITY_SHIELD;
    ryu->abilities.assist[2] = ABILITY_ACCESSION;
    ryu->abilities.skill[0] = ABILITY_INFLUENCE;
    ryu->abilities.skill[1] = ABILITY_JUMP;
    ryu->abilities.skill[2] = ABILITY_FOCUS;

    g_Game.party_size = 1;
    g_Game.members[0].character_index = CHAR_INDEX_RYU;
    g_Game.members[0].chr = *ryu;

    ryu->base.willpower = 9;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 1) == 1);
    CHECK(ryu->abilities.healing[0] == ABILITY_HEAL && ryu->abilities.healing[1] == ABILITY_NONE);
    CHECK(ryu->abilities.assist[0] == ABILITY_ACCESSION &&
          ryu->abilities.assist[1] == ABILITY_NONE);
    CHECK(ryu->abilities.skill[0] == ABILITY_INFLUENCE && ryu->abilities.skill[1] == ABILITY_JUMP &&
          ryu->abilities.skill[2] == ABILITY_FOCUS && ryu->abilities.skill[3] == ABILITY_NONE);
    CHECK(ryu->level == 1 && ryu->exp == 0);
    CHECK(ryu->base.max_hp == 20 && ryu->base.max_ap == 11);
    CHECK(ryu->base.power == 12 && ryu->base.defense == 10);
    CHECK(ryu->base.agility == 8 && ryu->base.intelligence == 10);
    CHECK(ryu->base.willpower == 9 && ryu->willpower == 9);
    CHECK(ryu->hp == ryu->stats.max_hp && ryu->ap == ryu->stats.max_ap);
    CHECK(ryu->fatigue == 0 && ryu->status == 0);
    CHECK(ryu->equip.weapon == WEAPON_DAGGER && ryu->equip.armor == ARMOR_CLOTHING);
    CHECK(ryu->stats.power > ryu->base.power);
    CHECK(ryu->stats.defense > ryu->base.defense);
    CHECK(ryu->master_id == MASTER_BUNYAN && ryu->master_level == 1);
    CHECK(ryu->level_up_modifiers[0] == 2 && ryu->level_up_modifiers[2] == 2 &&
          ryu->level_up_modifiers[5] == -3);
    CHECK(g_Game.members[0].chr.level == 1 && g_Game.members[0].chr.base.max_hp == 20);

    ryu->abilities.healing[1] = ABILITY_PURIFY;
    ryu->abilities.skill[CHARACTER_ABILITY_COUNT - 1] = ryu->abilities.healing[0];
    const AbilitySet with_own_duplicate = ryu->abilities;
    ryu->exp = 60;
    Bof3PartyEditorNoteLevelUp(CHAR_INDEX_RYU);
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    Bof3PartyEditorDropRegrantedAbilities();
    CHECK(ryu->level == 4);
    CHECK(memcmp(&ryu->abilities, &with_own_duplicate, sizeof(with_own_duplicate)) == 0);

    ryu->base.power += 5;
    const u16 boosted = ryu->base.power;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 5) == 1);
    CHECK(ryu->base.power >= boosted);
    return true;
}

static bool CheckEditorLevelRoundTrip(void)
{
    ResetAllSaveState();
    const int join_chars[] = {CHAR_INDEX_NINA, CHAR_INDEX_GARR, CHAR_INDEX_REI, CHAR_INDEX_MOMO};
    for (unsigned i = 0; i < sizeof(join_chars) / sizeof(join_chars[0]); ++i)
    {
        const int idx = join_chars[i];
        const Character orig = g_NewGameCharacters[idx];

        CHECK(Bof3PartyEditorSetLevel(idx, 1) == 1);
        CHECK(g_SaveData.characters[idx].level == 1 && g_SaveData.characters[idx].exp == 0);
        CHECK(g_SaveData.characters[idx].base.max_hp > 0);

        CHECK(Bof3PartyEditorSetLevel(idx, orig.level) == 1);
        const Character* cur = &g_SaveData.characters[idx];
        CHECK(cur->level == orig.level);
        CHECK(cur->base.max_hp == orig.base.max_hp);
        CHECK(cur->base.max_ap == orig.base.max_ap);
        CHECK(cur->base.power == orig.base.power);
        CHECK(cur->base.defense == orig.base.defense);
        CHECK(cur->base.agility == orig.base.agility);
        CHECK(cur->base.intelligence == orig.base.intelligence);
    }
    return true;
}

static bool CheckEditorResetAll(void)
{
    ResetAllSaveState();
    g_SaveData.characters[CHAR_INDEX_REI].abilities.skill[0] = ABILITY_BURN;
    CHECK(Bof3PartyEditorResetAllToLevel1() == LEVEL_GROWTH_CHARACTER_COUNT);
    for (int i = 0; i < LEVEL_GROWTH_CHARACTER_COUNT; ++i)
    {
        CHECK(g_SaveData.characters[i].level == 1 && g_SaveData.characters[i].exp == 0);
    }
    CHECK(g_SaveData.characters[CHAR_INDEX_REI].abilities.skill[0] == ABILITY_BURN);
    return true;
}

static bool CheckEditorStashSkills(void)
{
    ResetAllSaveState();
    Character* garr = &g_SaveData.characters[CHAR_INDEX_GARR];
    garr->abilities.skill[0] = ABILITY_FOCUS;
    garr->abilities.skill[1] = ABILITY_JUMP;

    Bof3PartyEditorSnapshot snap;
    CHECK(Bof3PartyEditorRead(CHAR_INDEX_GARR, &snap) == 1);
    CHECK(snap.skill_count == 2);

    const int moved = Bof3PartyEditorStashSkills(CHAR_INDEX_GARR);
    CHECK(moved == 2);
    CHECK(garr->abilities.skill[0] == ABILITY_NONE);
    CHECK(g_SaveData.ability_stock[0] == ABILITY_FOCUS);
    CHECK(g_SaveData.ability_stock[1] == ABILITY_JUMP);
    memset(g_SaveData.ability_stock, ABILITY_FOCUS, sizeof(g_SaveData.ability_stock));
    garr->abilities.skill[0] = ABILITY_PILFER;
    CHECK(Bof3PartyEditorStashSkills(CHAR_INDEX_GARR) == 0);
    CHECK(garr->abilities.skill[0] == ABILITY_PILFER);
    return true;
}

static bool CheckEditorWrite(void)
{
    ResetAllSaveState();
    Bof3PartyEditorEdit edit = {
        .base_hp = 50,
        .base_ap = 25,
        .base_power = 30,
        .base_defense = 22,
        .base_agility = 15,
        .base_intelligence = 18,
        .master_id = MASTER_MYGAS,
        .master_level = 0,
    };
    CHECK(Bof3PartyEditorWrite(CHAR_INDEX_RYU, &edit) == 1);
    const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    CHECK(ryu->base.max_hp == 50 && ryu->base.max_ap == 25);
    CHECK(ryu->base.power == 30 && ryu->base.defense == 22);
    CHECK(ryu->master_id == MASTER_MYGAS && ryu->master_level == ryu->level);
    CHECK(ryu->level_up_modifiers[1] == 1 && ryu->level_up_modifiers[5] == 2);

    edit.master_id = -1;
    CHECK(Bof3PartyEditorWrite(CHAR_INDEX_RYU, &edit) == 1);
    CHECK(ryu->master_id == 0xFF && ryu->master_level == 0 && ryu->level_up_modifiers[5] == 0);

    Bof3PartyEditorWriteZenny(123456U);
    CHECK(Bof3PartyEditorReadZenny() == 123456U);
    Bof3PartyEditorWriteZenny(99999999U);
    CHECK(Bof3PartyEditorReadZenny() == 9999999U);
    return true;
}

static bool CheckEditorRecomputeMatchesRetail(void)
{
    ResetAllSaveState();
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 8) == 1);
    const uint32_t lv8_exp = ryu->exp;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 16) == 1);
    const uint32_t lv16_exp = ryu->exp;

    ResetAllSaveState();
    ryu->exp = lv8_exp;
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 8);
    Bof3PartyEditorSnapshot snap;
    CHECK(Bof3PartyEditorRead(CHAR_INDEX_RYU, &snap) == 1);
    Bof3PartyEditorEdit enroll = {
        .base_hp = snap.base_hp,
        .base_ap = snap.base_ap,
        .base_power = snap.base_power,
        .base_defense = snap.base_defense,
        .base_agility = snap.base_agility,
        .base_intelligence = snap.base_intelligence,
        .master_id = MASTER_MYGAS,
        .master_level = 8,
    };
    CHECK(Bof3PartyEditorWrite(CHAR_INDEX_RYU, &enroll) == 1);
    ryu->exp = lv16_exp;
    Char_ApplyLevelUps(CHAR_INDEX_RYU);
    CHECK(ryu->level == 16);
    const Stats expected_base = ryu->base;
    ryu->base.max_hp = 1;
    ryu->base.max_ap = 1;
    ryu->base.power = 1;
    ryu->base.defense = 1;
    ryu->base.agility = 1;
    ryu->base.intelligence = 1;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 16) == 1);
    CHECK(ryu->level == 16 && ryu->master_id == MASTER_MYGAS && ryu->master_level == 8);
    CHECK(ryu->base.max_hp == expected_base.max_hp);
    CHECK(ryu->base.max_ap == expected_base.max_ap);
    CHECK(ryu->base.power == expected_base.power);
    CHECK(ryu->base.defense == expected_base.defense);
    CHECK(ryu->base.agility == expected_base.agility);
    CHECK(ryu->base.intelligence == expected_base.intelligence);
    return true;
}

static bool CheckEditorLevelUpThenDownIdenticalAbilities(void)
{
    ResetAllSaveState();
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    ryu->abilities.skill[0] = ABILITY_FOCUS;
    ryu->abilities.skill[1] = ABILITY_JUMP;
    const AbilitySet before = ryu->abilities;

    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 20) == 1);
    CHECK(ryu->level == 20);
    CHECK(memcmp(&ryu->abilities, &before, sizeof(before)) != 0);

    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 1) == 1);
    CHECK(ryu->level == 1);
    CHECK(memcmp(&ryu->abilities, &before, sizeof(before)) == 0);
    return true;
}

static bool StockContains(u8 id)
{
    for (int i = 0; i < ABILITY_STOCK_SLOT_COUNT; ++i)
    {
        if (g_SaveData.ability_stock[i] == id)
        {
            return true;
        }
    }
    return false;
}

static bool CheckEditorResetToDefaults(void)
{
    ResetAllSaveState();
    Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    memcpy(ryu->name, "Hero", 5);
    ryu->character_id = CHAR_ID_RYU_ADULT;
    ryu->party_flags = PARTY_FLAG_JOINED;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 16) == 1);
    ryu->equip.weapon = WEAPON_DAGGER;
    ryu->equip.armor = ARMOR_CLOTHING;
    ryu->master_id = MASTER_BUNYAN;
    ryu->master_level = 10;
    ryu->level_up_modifiers[0] = 2;
    ryu->abilities.skill[0] = ABILITY_FOCUS;
    ryu->abilities.skill[1] = ABILITY_JUMP;
    g_Game.party_size = 1;
    g_Game.members[0].character_index = CHAR_INDEX_RYU;
    g_Game.members[0].chr = *ryu;

    memset(g_SaveData.ability_stock, ABILITY_PILFER, ABILITY_STOCK_SLOT_COUNT - 1);
    g_SaveData.ability_stock[ABILITY_STOCK_SLOT_COUNT - 1] = ABILITY_NONE;
    const Character before_refuse = *ryu;
    CHECK(Bof3PartyEditorResetToDefaults(CHAR_INDEX_RYU) == -1);
    CHECK(memcmp(ryu, &before_refuse, sizeof(before_refuse)) == 0);
    CHECK(g_SaveData.ability_stock[ABILITY_STOCK_SLOT_COUNT - 1] == ABILITY_NONE);

    g_SaveData.ability_stock[ABILITY_STOCK_SLOT_COUNT - 2] = ABILITY_NONE;
    CHECK(Bof3PartyEditorResetToDefaults(CHAR_INDEX_RYU) == 1);
    CHECK(StockContains(ABILITY_FOCUS) && StockContains(ABILITY_JUMP));
    CHECK(memcmp(ryu->name, "Hero", 5) == 0);
    CHECK(ryu->character_id == CHAR_ID_RYU_ADULT);
    CHECK(ryu->party_flags == PARTY_FLAG_JOINED);
    CHECK(ryu->level == g_NewGameCharacters[CHAR_INDEX_RYU].level);
    CHECK(ryu->exp == g_NewGameCharacters[CHAR_INDEX_RYU].exp);
    CHECK(ryu->master_id == g_NewGameCharacters[CHAR_INDEX_RYU].master_id);
    CHECK(ryu->base.max_hp == g_NewGameCharacters[CHAR_INDEX_RYU].base.max_hp);
    CHECK(g_SaveData.inventory_ids[ITEM_CATEGORY_WEAPON][0] == WEAPON_DAGGER);
    CHECK(g_SaveData.inventory_counts[ITEM_CATEGORY_WEAPON][0] == 1);
    CHECK(g_SaveData.inventory_ids[ITEM_CATEGORY_ARMOR][0] == ARMOR_CLOTHING);
    CHECK(g_SaveData.inventory_counts[ITEM_CATEGORY_ARMOR][0] == 1);
    CHECK(g_Game.members[0].chr.level == ryu->level);

    ResetAllSaveState();
    g_SaveData.characters[CHAR_INDEX_RYU].abilities.skill[0] = ABILITY_FOCUS;
    g_SaveData.characters[CHAR_INDEX_GARR].abilities.skill[0] = ABILITY_JUMP;
    memset(g_SaveData.ability_stock, ABILITY_PILFER, ABILITY_STOCK_SLOT_COUNT - 1);
    g_SaveData.ability_stock[ABILITY_STOCK_SLOT_COUNT - 1] = ABILITY_NONE;
    CHECK(Bof3PartyEditorResetAllToDefaults() == -1);
    CHECK(g_SaveData.characters[CHAR_INDEX_RYU].abilities.skill[0] == ABILITY_FOCUS);
    CHECK(g_SaveData.characters[CHAR_INDEX_GARR].abilities.skill[0] == ABILITY_JUMP);

    g_SaveData.ability_stock[ABILITY_STOCK_SLOT_COUNT - 2] = ABILITY_NONE;
    CHECK(Bof3PartyEditorResetAllToDefaults() == LEVEL_GROWTH_CHARACTER_COUNT);
    CHECK(StockContains(ABILITY_FOCUS) && StockContains(ABILITY_JUMP));
    return true;
}

int main(void)
{
    return CheckLearnPurify() && CheckMasterGrowth() && CheckEditorResetKeepsAbilitiesAndMaster() &&
                   CheckEditorLevelRoundTrip() && CheckEditorResetAll() &&
                   CheckEditorStashSkills() && CheckEditorWrite() &&
                   CheckEditorRecomputeMatchesRetail() &&
                   CheckEditorLevelUpThenDownIdenticalAbilities() && CheckEditorResetToDefaults()
               ? 0
               : 1;
}
