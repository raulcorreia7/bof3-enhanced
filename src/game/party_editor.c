#include "party_editor.h"

#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "formulas/formula_values.h"
#include "formulas/progression.h"
#include "hooks/mods.h"
#include "menu/save_data.h"

#include <string.h>

extern Character g_NewGameCharacters[CHAR_INDEX_COUNT];

enum
{
    kStatMinHp = 1,
    kStatMinAp = 0,
    kStatMinBase = 1,
    kActivePartySlots = 3,
    kMasterNone = 0xFF,
};

static const MasterStats s_MasterStatBonuses[MASTER_COUNT] = {
    {2, -2, 2, 1, 0, -3}, // Bunyan
    {0, 1, -1, -1, 0, 2}, // Mygas
    {-1, 1, -2, 1, 0, 2}, // Yggdrasil
    {-1, -2, 1, 0, 1, 0}, // D'lonzo
    {4, 0, 1, 3, -3, -3}, // Fahl
    {0, 0, 0, 0, 0, 0}, // Durandal
    {4, 3, -1, -1, -1, -1}, // Giotto
    {0, 1, -2, 0, 0, 1}, // Hondara
    {0, 4, -2, -2, 0, 4}, // Emitai
    {-3, 3, 1, -3, 1, 3}, // Deis
    {2, -2, 2, 1, -1, -1}, // Hachio
    {0, 0, 1, 0, 0, 0}, // Bais
    {0, 0, 0, 1, 0, 0}, // Lang
    {0, 0, 0, 0, 0, 1}, // Lee
    {1, 0, 0, 0, 0, 0}, // Wynn
    {-6, -6, 2, 2, 1, 2}, // Ladon
    {-1, 0, -1, -1, 2, 0}, // Meryleep
};

static const char* const s_MasterNames[MASTER_COUNT] = {
    "Bunyan", "Mygas",  "Yggdrasil", "D'lonzo", "Fahl", "Durandal", "Giotto", "Hondara",  "Emitai",
    "Deis",   "Hachio", "Bais",      "Lang",    "Lee",  "Wynn",     "Ladon",  "Meryleep",
};

static unsigned s_levelled_up;
static AbilitySet s_before_level_up[LEVEL_GROWTH_CHARACTER_COUNT];
static FormulaProfile s_formula_profile;
static int s_formula_profile_ready;

static const FormulaProfile* ActiveProfile(void)
{
    if (!s_formula_profile_ready)
    {
        FormulaProfileLoadPreset(&s_formula_profile, FORMULA_PRESET_RETAIL);
        s_formula_profile_ready = 1;
    }
    return &s_formula_profile;
}

int PartyEditorSetFormulaProfile(const FormulaProfile* profile)
{
    if (profile == 0)
    {
        FormulaProfileLoadPreset(&s_formula_profile, FORMULA_PRESET_RETAIL);
        s_formula_profile_ready = 1;
        return 1;
    }
    if (!FormulaProfileValidate(profile))
    {
        return 0;
    }
    FormulaProfile normalized = *profile;
    FormulaProfileNormalize(&normalized);
    s_formula_profile = normalized;
    s_formula_profile_ready = 1;
    return 1;
}

int PartyEditorGetFormulaProfile(FormulaProfile* out)
{
    if (out == 0)
    {
        return 0;
    }
    *out = *ActiveProfile();
    return 1;
}

int PartyEditorLevelCap(void)
{
    return ActiveProfile()->progression.max_level;
}

static int ClampInt(int value, int low, int high)
{
    if (value < low)
    {
        return low;
    }
    if (value > high)
    {
        return high;
    }
    return value;
}

static int IsEditableCharacter(int index)
{
    if (index < 0 || index >= LEVEL_GROWTH_CHARACTER_COUNT)
    {
        return 0;
    }
    const Character* c = &g_SaveData.characters[index];
    return c->level > 0 && c->name[0] != 0;
}

static void SyncActivePartyMirror(int index)
{
    const Character* src = &g_SaveData.characters[index];
    for (int slot = 0; slot < kActivePartySlots; ++slot)
    {
        if (slot < (int)g_Game.party_size && g_Game.members[slot].character_index == (u8)index)
        {
            g_Game.members[slot].chr = *src;
        }
    }
}

static int IsNaturalAbilityInRange(int char_idx, u8 ability_id, int from_level_idx,
                                   int to_level_idx)
{
    if (ability_id == ABILITY_NONE)
    {
        return 0;
    }
    for (int lvl = from_level_idx; lvl < to_level_idx && lvl < LEVEL_GROWTH_LEVEL_COUNT; ++lvl)
    {
        const LevelGrowth* row = &g_LevelGrowth[char_idx][lvl];
        if (row->ability == ability_id || row->extra_ability == ability_id)
        {
            return 1;
        }
    }
    return 0;
}

static int AbilityListContains(const u8 list[CHARACTER_ABILITY_COUNT], u8 ability_id)
{
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        if (list[i] == ability_id)
        {
            return 1;
        }
    }
    return 0;
}

static void EnsureNaturalAbility(int char_idx, u8 ability_id)
{
    if (ability_id == ABILITY_NONE)
    {
        return;
    }
    u8* list = Char_GetAbilities((u8)char_idx, ability_id, 0);
    if (!AbilityListContains(list, ability_id))
    {
        Char_AbilityAdd(ability_id, char_idx, 0, 0);
    }
}

static void PruneNaturalAbilitiesList(int char_idx, u8 list[CHARACTER_ABILITY_COUNT],
                                      int target_level)
{
    u8 kept[CHARACTER_ABILITY_COUNT];
    int count = 0;
    memset(kept, ABILITY_NONE, sizeof(kept));
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        const u8 id = list[i];
        if (id == ABILITY_NONE)
        {
            continue;
        }
        if (IsNaturalAbilityInRange(char_idx, id, target_level, LEVEL_GROWTH_LEVEL_COUNT) &&
            !IsNaturalAbilityInRange(char_idx, id, 1, target_level))
        {
            continue;
        }
        kept[count++] = id;
    }
    memcpy(list, kept, sizeof(kept));
}

static void PruneNaturalAbilitiesAbove(int char_idx, AbilitySet* set, int target_level)
{
    PruneNaturalAbilitiesList(char_idx, set->healing, target_level);
    PruneNaturalAbilitiesList(char_idx, set->assist, target_level);
    PruneNaturalAbilitiesList(char_idx, set->attack, target_level);
    PruneNaturalAbilitiesList(char_idx, set->skill, target_level);
}

static int CountFreeAbilityStockSlots(void)
{
    int free_slots = 0;
    for (int i = 0; i < ABILITY_STOCK_SLOT_COUNT; ++i)
    {
        if (g_SaveData.ability_stock[i] == ABILITY_NONE)
        {
            ++free_slots;
        }
    }
    return free_slots;
}

static void ReturnEquippedItemsToBag(const Character* c)
{
    if (c->equip.weapon != 0)
    {
        Item_Add(ITEM_CATEGORY_WEAPON, c->equip.weapon, 1, 0);
    }
    if (c->equip.shield != 0)
    {
        Item_Add(ITEM_CATEGORY_ARMOR, c->equip.shield, 1, 0);
    }
    if (c->equip.helmet != 0)
    {
        Item_Add(ITEM_CATEGORY_ARMOR, c->equip.helmet, 1, 0);
    }
    if (c->equip.armor != 0)
    {
        Item_Add(ITEM_CATEGORY_ARMOR, c->equip.armor, 1, 0);
    }
    for (int i = 0; i < CHARACTER_ACCESSORY_COUNT; ++i)
    {
        if (c->equip.accessories[i] != 0)
        {
            Item_Add(ITEM_CATEGORY_ACCESSORY, c->equip.accessories[i], 1, 0);
        }
    }
}

/* Clears entries a level-up added that repeat an ability the list already held, then closes the
 * gaps. */
static void DropRegranted(u8 list[CHARACTER_ABILITY_COUNT],
                          const u8 before[CHARACTER_ABILITY_COUNT])
{
    u8 kept[CHARACTER_ABILITY_COUNT];
    int count = 0;
    int dropped = 0;
    memset(kept, ABILITY_NONE, sizeof(kept));
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        const u8 id = list[i];
        if (id != ABILITY_NONE && id != before[i] && AbilityListContains(before, id))
        {
            dropped = 1;
            continue;
        }
        if (id != ABILITY_NONE)
        {
            kept[count++] = id;
        }
    }
    if (dropped)
    {
        memcpy(list, kept, sizeof(kept));
    }
}

static void ApplyMasterAssignment(Character* c, int master_id)
{
    if (master_id < 0 || master_id >= MASTER_COUNT)
    {
        c->master_id = (u8)kMasterNone;
        c->master_level = 0;
        memset(c->level_up_modifiers, 0, sizeof(c->level_up_modifiers));
        return;
    }
    const MasterStats* bonus = &s_MasterStatBonuses[master_id];
    c->master_id = (u8)master_id;
    c->master_level = c->level;
    c->level_up_modifiers[0] = bonus->hp_bonus;
    c->level_up_modifiers[1] = bonus->ap_bonus;
    c->level_up_modifiers[2] = bonus->power_bonus;
    c->level_up_modifiers[3] = bonus->defense_bonus;
    c->level_up_modifiers[4] = bonus->agility_bonus;
    c->level_up_modifiers[5] = bonus->intelligence_bonus;
}

static int CountStashableSkills(int char_idx, const Character* c)
{
    int count = 0;
    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        const u8 id = c->abilities.skill[i];
        if (id != ABILITY_NONE && !IsNaturalAbilityInRange(char_idx, id, 1, c->level))
        {
            ++count;
        }
    }
    return count;
}

int Bof3PartyEditorCharacterCount(void)
{
    return LEVEL_GROWTH_CHARACTER_COUNT;
}

int Bof3PartyEditorRead(int index, Bof3PartyEditorSnapshot* out)
{
    if (out == 0 || !IsEditableCharacter(index))
    {
        return 0;
    }
    const Character* c = &g_SaveData.characters[index];
    memset(out, 0, sizeof(*out));
    out->joined = (c->party_flags & PARTY_FLAG_JOINED) != 0 ? 1 : 0;
    memcpy(out->name, c->name, CHARACTER_NAME_LENGTH);
    out->name[CHARACTER_NAME_LENGTH] = '\0';
    out->level = c->level;
    out->exp = c->exp;
    out->hp = c->hp;
    out->max_hp = c->stats.max_hp;
    out->ap = c->ap;
    out->max_ap = c->stats.max_ap;
    out->base_hp = c->base.max_hp;
    out->base_ap = c->base.max_ap;
    out->base_power = c->base.power;
    out->base_defense = c->base.defense;
    out->base_agility = c->base.agility;
    out->base_intelligence = c->base.intelligence;
    out->live_power = c->stats.power;
    out->live_defense = c->stats.defense;
    out->live_agility = c->stats.agility;
    out->live_intelligence = c->stats.intelligence;
    out->master_id = c->master_id < MASTER_COUNT ? (int)c->master_id : -1;
    out->master_level = c->master_id < MASTER_COUNT ? (int)c->master_level : 0;
    out->skill_count = CountStashableSkills(index, c);
    return 1;
}

int Bof3PartyEditorWrite(int index, const Bof3PartyEditorEdit* edit)
{
    if (edit == 0 || !IsEditableCharacter(index))
    {
        return 0;
    }
    Character* c = &g_SaveData.characters[index];
    const FormulaProfile* profile = ActiveProfile();
    const int hp_cap = profile->progression.hp_cap;
    const int ap_cap = profile->progression.ap_cap;
    const int stat_cap = profile->progression.stat_hard_cap;
    const int was_full_hp = c->hp >= c->stats.max_hp;
    const int was_full_ap = c->ap >= c->stats.max_ap;
    const int prev_master = c->master_id < MASTER_COUNT ? (int)c->master_id : -1;

    c->base.max_hp = (u16)ClampInt(edit->base_hp, kStatMinHp, hp_cap);
    c->base.max_ap = (u16)ClampInt(edit->base_ap, kStatMinAp, ap_cap);
    c->base.power = (u16)ClampInt(edit->base_power, kStatMinBase, stat_cap);
    c->base.defense = (u16)ClampInt(edit->base_defense, kStatMinBase, stat_cap);
    c->base.agility = (u16)ClampInt(edit->base_agility, kStatMinBase, stat_cap);
    c->base.intelligence = (u16)ClampInt(edit->base_intelligence, kStatMinBase, stat_cap);

    const int next_master =
        (edit->master_id >= 0 && edit->master_id < MASTER_COUNT) ? edit->master_id : -1;
    if (next_master != prev_master)
    {
        ApplyMasterAssignment(c, next_master);
    }
    else if (next_master >= 0 && edit->master_level > 0)
    {
        c->master_level = (u8)ClampInt(edit->master_level, 1, (int)c->level);
    }

    Char_RebuildStats(c);
    if (was_full_hp || c->hp > c->stats.max_hp)
    {
        c->hp = c->stats.max_hp;
    }
    if (was_full_ap || c->ap > c->stats.max_ap)
    {
        c->ap = c->stats.max_ap;
    }
    c->willpower = c->stats.willpower;

    SyncActivePartyMirror(index);
    return 1;
}

int Bof3PartyEditorSetLevel(int index, int target_level)
{
    if (!IsEditableCharacter(index))
    {
        return 0;
    }
    const FormulaProfile* profile = ActiveProfile();
    const ProgressionProfile* progression = &profile->progression;
    target_level = ClampInt(target_level, 1, progression->max_level);

    Character* c = &g_SaveData.characters[index];
    const int prev_level = c->level;
    const int raising = target_level > prev_level;
    const int first_row = raising ? prev_level : 1;

    int hp = (int)c->base.max_hp;
    int ap = (int)c->base.max_ap;
    int power = (int)c->base.power;
    int defense = (int)c->base.defense;
    int agility = (int)c->base.agility;
    int intel = (int)c->base.intelligence;
    if (!raising)
    {
        const Character* initial = &g_NewGameCharacters[index];
        hp = (int)initial->base.max_hp;
        ap = (int)initial->base.max_ap;
        power = (int)initial->base.power;
        defense = (int)initial->base.defense;
        agility = (int)initial->base.agility;
        intel = (int)initial->base.intelligence;
        for (int lvl = 1; lvl < initial->level && lvl < progression->max_level; ++lvl)
        {
            const LevelGains row = ProgressionRowGains(index, lvl, profile);
            hp -= row.hp;
            ap -= row.ap;
            power -= row.power;
            defense -= row.defense;
            agility -= row.agility;
            intel -= row.intelligence;
        }
    }

    if (c->master_id < MASTER_COUNT)
    {
        c->master_level = (u8)ClampInt((int)c->master_level, 1, target_level);
    }

    for (int lvl = 1; lvl < target_level; ++lvl)
    {
        if (lvl < first_row)
        {
            continue;
        }
        const LevelGains row = ProgressionRowGains(index, lvl, profile);
        const int with_master = c->master_id < MASTER_COUNT && lvl >= (int)c->master_level;
        const int g_hp = row.hp + (with_master ? (int)c->level_up_modifiers[0] : 0);
        const int g_ap = row.ap + (with_master ? (int)c->level_up_modifiers[1] : 0);
        const int g_pwr = row.power + (with_master ? (int)c->level_up_modifiers[2] : 0);
        const int g_def = row.defense + (with_master ? (int)c->level_up_modifiers[3] : 0);
        const int g_agl = row.agility + (with_master ? (int)c->level_up_modifiers[4] : 0);
        const int g_int = row.intelligence + (with_master ? (int)c->level_up_modifiers[5] : 0);
        hp += g_hp > 0 ? g_hp : 0;
        ap += g_ap > 0 ? g_ap : 0;
        power += g_pwr > 0 ? g_pwr : 0;
        defense += g_def > 0 ? g_def : 0;
        agility += g_agl > 0 ? g_agl : 0;
        intel += g_int > 0 ? g_int : 0;
        EnsureNaturalAbility(index, row.ability);
        EnsureNaturalAbility(index, row.extra_ability);
    }

    c->level = (u8)target_level;
    if (target_level < prev_level)
    {
        PruneNaturalAbilitiesAbove(index, &c->abilities, target_level);
    }
    c->exp = ProgressionTotalExpForLevel(index, target_level, profile);
    c->status = 0;
    c->fatigue = 0;
    hp = ProgressionApplyStatCap(hp, profile, PROGRESSION_STAT_HP);
    ap = ProgressionApplyStatCap(ap, profile, PROGRESSION_STAT_AP);
    power = ProgressionApplyStatCap(power, profile, PROGRESSION_STAT_POWER);
    defense = ProgressionApplyStatCap(defense, profile, PROGRESSION_STAT_DEFENSE);
    agility = ProgressionApplyStatCap(agility, profile, PROGRESSION_STAT_AGILITY);
    intel = ProgressionApplyStatCap(intel, profile, PROGRESSION_STAT_INTELLIGENCE);
    c->base.max_hp = (u16)ClampInt(hp, kStatMinHp, progression->hp_cap);
    c->base.max_ap = (u16)ClampInt(ap, kStatMinAp, progression->ap_cap);
    c->base.power = (u16)ClampInt(power, kStatMinBase, progression->stat_hard_cap);
    c->base.defense = (u16)ClampInt(defense, kStatMinBase, progression->stat_hard_cap);
    c->base.agility = (u16)ClampInt(agility, kStatMinBase, progression->stat_hard_cap);
    c->base.intelligence = (u16)ClampInt(intel, kStatMinBase, progression->stat_hard_cap);

    Char_RebuildStats(c);
    c->hp = c->stats.max_hp;
    c->ap = c->stats.max_ap;
    c->willpower = c->stats.willpower;

    SyncActivePartyMirror(index);
    return 1;
}

int Bof3PartyEditorResetAllToLevel1(void)
{
    int count = 0;
    for (int i = 0; i < LEVEL_GROWTH_CHARACTER_COUNT; ++i)
    {
        if (Bof3PartyEditorSetLevel(i, 1) != 0)
        {
            ++count;
        }
    }
    return count;
}

static int ApplyResetToDefaultsUnchecked(int index)
{
    Character* c = &g_SaveData.characters[index];
    Bof3PartyEditorStashSkills(index);
    if (CountStashableSkills(index, c) > 0)
    {
        return -1;
    }
    ReturnEquippedItemsToBag(c);

    u8 saved_name[CHARACTER_NAME_LENGTH];
    memcpy(saved_name, c->name, sizeof(saved_name));
    const u8 saved_id = c->character_id;
    const u8 saved_flags = c->party_flags;

    *c = g_NewGameCharacters[index];
    memcpy(c->name, saved_name, sizeof(saved_name));
    c->character_id = saved_id;
    c->party_flags = saved_flags;

    Char_RebuildStats(c);
    c->hp = c->stats.max_hp;
    c->ap = c->stats.max_ap;
    c->willpower = c->stats.willpower;

    SyncActivePartyMirror(index);
    return 1;
}

int Bof3PartyEditorResetToDefaults(int index)
{
    if (!IsEditableCharacter(index))
    {
        return 0;
    }
    const Character* c = &g_SaveData.characters[index];
    if (CountStashableSkills(index, c) > CountFreeAbilityStockSlots())
    {
        return -1;
    }
    return ApplyResetToDefaultsUnchecked(index);
}

int Bof3PartyEditorResetAllToDefaults(void)
{
    int needed = 0;
    int editable = 0;
    for (int i = 0; i < LEVEL_GROWTH_CHARACTER_COUNT; ++i)
    {
        if (!IsEditableCharacter(i))
        {
            continue;
        }
        ++editable;
        needed += CountStashableSkills(i, &g_SaveData.characters[i]);
    }
    if (editable == 0)
    {
        return 0;
    }
    if (needed > CountFreeAbilityStockSlots())
    {
        return -1;
    }
    int count = 0;
    for (int i = 0; i < LEVEL_GROWTH_CHARACTER_COUNT; ++i)
    {
        if (IsEditableCharacter(i) && ApplyResetToDefaultsUnchecked(i) > 0)
        {
            ++count;
        }
    }
    return count;
}

void Bof3PartyEditorNoteLevelUp(int index)
{
    if (index < 0 || index >= LEVEL_GROWTH_CHARACTER_COUNT || (s_levelled_up & (1U << index)) != 0U)
    {
        return;
    }
    s_levelled_up |= 1U << index;
    s_before_level_up[index] = g_SaveData.characters[index].abilities;
}

void Bof3PartyEditorReset(void)
{
    s_levelled_up = 0U;
}

void Bof3PartyEditorDropRegrantedAbilities(void)
{
    for (int i = 0; s_levelled_up != 0U; ++i, s_levelled_up >>= 1)
    {
        if ((s_levelled_up & 1U) != 0U)
        {
            AbilitySet* set = &g_SaveData.characters[i].abilities;
            const AbilitySet* before = &s_before_level_up[i];
            DropRegranted(set->healing, before->healing);
            DropRegranted(set->assist, before->assist);
            DropRegranted(set->attack, before->attack);
            DropRegranted(set->skill, before->skill);
        }
    }
}

int Bof3PartyEditorStashSkills(int index)
{
    if (!IsEditableCharacter(index))
    {
        return 0;
    }
    Character* c = &g_SaveData.characters[index];
    u8 remaining[CHARACTER_ABILITY_COUNT];
    int remain_count = 0;
    int moved = 0;
    memset(remaining, ABILITY_NONE, sizeof(remaining));

    for (int i = 0; i < CHARACTER_ABILITY_COUNT; ++i)
    {
        const u8 id = c->abilities.skill[i];
        if (id == ABILITY_NONE)
        {
            continue;
        }
        if (IsNaturalAbilityInRange(index, id, 1, c->level))
        {
            remaining[remain_count++] = id;
            continue;
        }
        if (Char_AbilityAdd(id, 0, 1, 0) != 0)
        {
            ++moved;
        }
        else
        {
            remaining[remain_count++] = id;
        }
    }
    memcpy(c->abilities.skill, remaining, sizeof(remaining));
    SyncActivePartyMirror(index);
    return moved;
}

int Bof3PartyEditorMasterCount(void)
{
    return MASTER_COUNT;
}

const char* Bof3PartyEditorMasterName(int master_id)
{
    if (master_id < 0 || master_id >= MASTER_COUNT)
    {
        return "";
    }
    return s_MasterNames[master_id];
}

uint32_t Bof3PartyEditorReadZenny(void)
{
    return g_SaveData.zenny;
}

void Bof3PartyEditorWriteZenny(uint32_t amount)
{
    const uint32_t max_zenny = (uint32_t)FormulaLimitDefault(FORMULA_LIMIT_ZENNY);
    g_SaveData.zenny = amount > max_zenny ? max_zenny : amount;
}

uint32_t Bof3PartyEditorNextLevelExp(int index)
{
    if (index < 0 || index >= LEVEL_GROWTH_CHARACTER_COUNT)
    {
        return 0U;
    }
    const unsigned level = g_SaveData.characters[index].level;
    if (level == 0U)
    {
        return 0U;
    }
    return ProgressionNextLevelExp(index, (int)level, ActiveProfile());
}

int Bof3AbilityIsOffensiveMagic(int ability_id)
{
    if (ability_id <= 0 || ability_id >= ABILITY_COUNT)
    {
        return 0;
    }
    const volatile Ability* ab = &g_Abilities[ability_id];
    const u8 kind = ab->type & 0x3U;
    if ((ab->ability_flags & ABILITY_PHYSICAL) != 0U)
    {
        return 0;
    }
    return (kind == ABILITY_TYPE_ATTACK || kind == ABILITY_TYPE_SKILL) ? 1 : 0;
}
