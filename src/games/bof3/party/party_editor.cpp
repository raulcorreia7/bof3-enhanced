#include "games/bof3/party/party_editor.h"

#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/records.h"

#include "games/bof3/formulas/calc_rules.h"

#include <cstdint>
#include <platform/native/types.h>

extern "C"
{
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "sys/sched.h" // NOLINT(misc-include-cleaner)

#include <game/game.h>
}
#include "games/bof3/formulas/calc.h"
#include "games/bof3/formulas/game_canonical.h"
#include "games/bof3/formulas/game_limits.h"
#include "games/bof3/mods/record_name.h"
#include "games/bof3/party/party_lineup_sync.h"
#include "games/bof3/qol/party_swap.h"
#include "match/bss_aliases.h"
#include "menu/save_data.h"
#include "scaling/formulas.h"
#include "sdk/runtime/encounter_tier_overrides.h"

#include <algorithm>
#include <cstring>
#include <utility>

// NOLINTNEXTLINE(readability-identifier-naming)
extern Character g_NewGameCharacters[CHAR_INDEX_COUNT];

enum : std::uint8_t
{
    kStatMinHp = 1,
    kStatMinAp = 0,
    kStatMinBase = 1,
    kActivePartySlots = 3,
    kMasterNone = 0xFF,
    kStatIndexHp = 0,
    kStatIndexAp = 1,
    kStatIndexPower = 2,
    kStatIndexDefense = 3,
    kStatIndexAgility = 4,
    kStatIndexIntelligence = 5,
};

static const MasterStats kMasterStatBonuses[MASTER_COUNT] = {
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

static const char* const kMasterNames[MASTER_COUNT] = {
    "Bunyan", "Mygas",  "Yggdrasil", "D'lonzo", "Fahl", "Durandal", "Giotto", "Hondara",  "Emitai",
    "Deis",   "Hachio", "Bais",      "Lang",    "Lee",  "Wynn",     "Ladon",  "Meryleep",
};

struct MasterSkillSchedule
{
    int levels[PARTY_EDITOR_MAX_MASTER_SKILLS];
    int count;
};

static const MasterSkillSchedule kMasterSkillSchedules[MASTER_COUNT] = {
    {{2, 5, 8, 10, 0}, 4}, // Bunyan
    {{1, 4, 6, 8, 0}, 4}, // Mygas
    {{2, 5, 8, 0, 0}, 3}, // Yggdrasil
    {{2, 3, 4, 0, 0}, 3}, // D'lonzo
    {{2, 4, 6, 0, 0}, 3}, // Fahl
    {{1, 2, 3, 0, 0}, 3}, // Durandal
    {{2, 5, 8, 0, 0}, 3}, // Giotto
    {{2, 5, 8, 0, 0}, 3}, // Hondara
    {{2, 4, 6, 0, 0}, 3}, // Emitai
    {{2, 5, 8, 11, 15}, 5}, // Deis
    {{2, 4, 0, 0, 0}, 2}, // Hachio
    {{0, 0, 0, 0, 0}, 0}, // Bais
    {{0, 0, 0, 0, 0}, 0}, // Lang
    {{0, 0, 0, 0, 0}, 0}, // Lee
    {{0, 0, 0, 0, 0}, 0}, // Wynn
    {{3, 5, 7, 9, 0}, 4}, // Ladon
    {{2, 5, 8, 0, 0}, 3}, // Meryleep
};

static unsigned s_levelled_up;
static AbilitySet s_before_level_up[LEVEL_GROWTH_CHARACTER_COUNT];
static CalcRules s_calc_rules;
static int s_calc_rules_ready;

static const CalcRules* ActiveRules()
{
    if (!s_calc_rules_ready)
    {
        CalcRulesLoadPreset(&s_calc_rules, CALC_PRESET_RETAIL);
        s_calc_rules_ready = 1;
    }
    return &s_calc_rules;
}

int PartyEditorSetCalcRules(const CalcRules* rules)
{
    if (rules == nullptr)
    {
        CalcRulesLoadPreset(&s_calc_rules, CALC_PRESET_RETAIL);
        s_calc_rules_ready = 1;
        return 1;
    }
    if (!CalcRulesValidate(rules))
    {
        return 0;
    }
    CalcRules normalized = *rules;
    CalcRulesNormalize(&normalized);
    s_calc_rules = normalized;
    s_calc_rules_ready = 1;
    return 1;
}

int PartyEditorGetCalcRules(CalcRules* out)
{
    if (out == nullptr)
    {
        return 0;
    }
    *out = *ActiveRules();
    return 1;
}

int PartyEditorLevelCap(void)
{
    return ActiveRules()->levels.max_level;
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
    bof3::PartyLineupSync::SyncMemberPreservingId(index);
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

static int CountFreeAbilityStockSlots()
{
    int free_slots = 0;
    for (unsigned char i : g_SaveData.ability_stock)
    {
        if (i == ABILITY_NONE)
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
    for (unsigned char accessory : c->equip.accessories)
    {
        if (accessory != 0)
        {
            Item_Add(ITEM_CATEGORY_ACCESSORY, accessory, 1, 0);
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
    const MasterStats* bonus = &kMasterStatBonuses[master_id];
    c->master_id = (u8)master_id;
    c->master_level = c->level;
    c->level_up_modifiers[kStatIndexHp] = bonus->hp_bonus;
    c->level_up_modifiers[kStatIndexAp] = bonus->ap_bonus;
    c->level_up_modifiers[kStatIndexPower] = bonus->power_bonus;
    c->level_up_modifiers[kStatIndexDefense] = bonus->defense_bonus;
    c->level_up_modifiers[kStatIndexAgility] = bonus->agility_bonus;
    c->level_up_modifiers[kStatIndexIntelligence] = bonus->intelligence_bonus;
}

static int CountStashableSkills(int char_idx, const Character* c)
{
    int count = 0;
    for (unsigned char id : c->abilities.skill)
    {
        if (id != ABILITY_NONE && !IsNaturalAbilityInRange(char_idx, id, 1, c->level))
        {
            ++count;
        }
    }
    return count;
}

int PartyEditorCharacterCount(void)
{
    return LEVEL_GROWTH_CHARACTER_COUNT;
}

static const char* const kCanonicalRosterNames[CHAR_INDEX_COUNT] = {
    "Ryu", "Nina", "Garr", "Teepo", "Rei", "Momo", "Peco", "Whelp",
};

static int ResolveCharacterIdForRoster(int roster_index) noexcept
{
    if (roster_index < 0 || roster_index >= CHAR_INDEX_COUNT)
    {
        return -1;
    }
    const auto target_slot = static_cast<u8>(roster_index);
    for (int slot = 0; slot < kActivePartySlots; ++slot)
    {
        const u8 cid = g_SaveData.party.order[PARTY_ORDER_FIELD][slot];
        if (cid < CHAR_ID_SLOT_COUNT && bof3::CharacterIdToRosterSlot(cid) == target_slot)
        {
            return static_cast<int>(cid);
        }
    }
    const u8 stored = g_SaveData.characters[roster_index].character_id;
    if (stored < CHAR_ID_SLOT_COUNT && bof3::CharacterIdToRosterSlot(stored) == target_slot)
    {
        return static_cast<int>(stored);
    }
    if (roster_index == 7)
    {
        return CHAR_ID_WHELP;
    }
    return roster_index;
}

int PartyEditorRead(int index, PartyEditorSnapshot* out)
{
    if (out == nullptr || !IsEditableCharacter(index))
    {
        return 0;
    }
    const Character* c = &g_SaveData.characters[index];
    memset(out, 0, sizeof(*out));
    out->joined = (c->party_flags & PARTY_FLAG_JOINED) != 0 ? 1 : 0;
    out->character_id = ResolveCharacterIdForRoster(index);
    bof3::DecodeRecordName(c->name, CHARACTER_NAME_LENGTH, out->name, sizeof(out->name));
    if (out->name[0] == '\0' && index >= 0 && index < CHAR_INDEX_COUNT)
    {
        const char* fallback = kCanonicalRosterNames[index];
        const std::size_t len = std::min(std::strlen(fallback), sizeof(out->name) - 1U);
        std::memcpy(out->name, fallback, len);
        out->name[len] = '\0';
    }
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

int PartyEditorWrite(int index, const PartyEditorEdit* edit)
{
    if (edit == nullptr || !IsEditableCharacter(index))
    {
        return 0;
    }
    Character* c = &g_SaveData.characters[index];
    const CalcLevelRules* levels = &ActiveRules()->levels;
    const int hp_cap = levels->hp_cap;
    const int ap_cap = levels->ap_cap;
    const int stat_cap = levels->stat_hard_cap;
    const int was_full_hp = c->hp >= c->stats.max_hp;
    const int was_full_ap = c->ap >= c->stats.max_ap;
    const int prev_master = c->master_id < MASTER_COUNT ? (int)c->master_id : -1;

    c->base.max_hp = (u16)std::clamp<int>(edit->base_hp, kStatMinHp, hp_cap);
    c->base.max_ap = (u16)std::clamp<int>(edit->base_ap, kStatMinAp, ap_cap);
    c->base.power = (u16)std::clamp<int>(edit->base_power, kStatMinBase, stat_cap);
    c->base.defense = (u16)std::clamp<int>(edit->base_defense, kStatMinBase, stat_cap);
    c->base.agility = (u16)std::clamp<int>(edit->base_agility, kStatMinBase, stat_cap);
    c->base.intelligence = (u16)std::clamp<int>(edit->base_intelligence, kStatMinBase, stat_cap);

    const int next_master =
        (edit->master_id >= 0 && edit->master_id < MASTER_COUNT) ? edit->master_id : -1;
    if (next_master != prev_master)
    {
        ApplyMasterAssignment(c, next_master);
    }
    else if (next_master >= 0 && edit->master_level > 0)
    {
        c->master_level = (u8)std::clamp<int>(edit->master_level, 1, (int)c->level);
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

struct BaseStats
{
    int hp;
    int ap;
    int power;
    int defense;
    int agility;
    int intel;
};

static BaseStats RewindBaseStatsToLevel1(const CalcOps* ops, const CalcRules* rules, int index,
                                         const CalcLevelRules* levels)
{
    const Character* initial = &g_NewGameCharacters[index];
    BaseStats stats{
        .hp = (int)initial->base.max_hp,
        .ap = (int)initial->base.max_ap,
        .power = (int)initial->base.power,
        .defense = (int)initial->base.defense,
        .agility = (int)initial->base.agility,
        .intel = (int)initial->base.intelligence,
    };
    for (int lvl = 1; std::cmp_less(lvl, initial->level) && lvl < levels->max_level; ++lvl)
    {
        CalcLevelGains row;
        CalcLevelUpGains(ops, rules, index, lvl, &row);
        stats.hp -= row.hp;
        stats.ap -= row.ap;
        stats.power -= row.power;
        stats.defense -= row.defense;
        stats.agility -= row.agility;
        stats.intel -= row.intelligence;
    }
    return stats;
}

static int PositiveStatGain(int base_gain, int master_mod, bool with_master)
{
    const int gain = base_gain + (with_master ? master_mod : 0);
    return gain > 0 ? gain : 0;
}

static void AccumulateLevelUpGains(BaseStats& stats, const CalcLevelGains& row, const Character* c,
                                   bool with_master)
{
    stats.hp += PositiveStatGain(row.hp, (int)c->level_up_modifiers[kStatIndexHp], with_master);
    stats.ap += PositiveStatGain(row.ap, (int)c->level_up_modifiers[kStatIndexAp], with_master);
    stats.power +=
        PositiveStatGain(row.power, (int)c->level_up_modifiers[kStatIndexPower], with_master);
    stats.defense +=
        PositiveStatGain(row.defense, (int)c->level_up_modifiers[kStatIndexDefense], with_master);
    stats.agility +=
        PositiveStatGain(row.agility, (int)c->level_up_modifiers[kStatIndexAgility], with_master);
    stats.intel += PositiveStatGain(
        row.intelligence, (int)c->level_up_modifiers[kStatIndexIntelligence], with_master);
}

static void StoreCappedBaseStats(Character* c, const CalcOps* ops, const CalcRules* rules,
                                 const BaseStats& stats)
{
    const CalcLevelRules* levels = &rules->levels;
    const int hp = CalcCapStat(ops, rules, CALC_VALUE_MAX_HP, stats.hp);
    const int ap = CalcCapStat(ops, rules, CALC_VALUE_MAX_AP, stats.ap);
    const int power = CalcCapStat(ops, rules, CALC_VALUE_POWER, stats.power);
    const int defense = CalcCapStat(ops, rules, CALC_VALUE_DEFENSE, stats.defense);
    const int agility = CalcCapStat(ops, rules, CALC_VALUE_AGILITY, stats.agility);
    const int intel = CalcCapStat(ops, rules, CALC_VALUE_INTELLIGENCE, stats.intel);
    c->base.max_hp = (u16)std::clamp<int>(hp, kStatMinHp, levels->hp_cap);
    c->base.max_ap = (u16)std::clamp<int>(ap, kStatMinAp, levels->ap_cap);
    c->base.power = (u16)std::clamp<int>(power, kStatMinBase, levels->stat_hard_cap);
    c->base.defense = (u16)std::clamp<int>(defense, kStatMinBase, levels->stat_hard_cap);
    c->base.agility = (u16)std::clamp<int>(agility, kStatMinBase, levels->stat_hard_cap);
    c->base.intelligence = (u16)std::clamp<int>(intel, kStatMinBase, levels->stat_hard_cap);
}

static BaseStats InitialBaseStats(const CalcOps* ops, const CalcRules* rules, int index,
                                  const Character* c, bool raising)
{
    if (!raising)
    {
        return RewindBaseStatsToLevel1(ops, rules, index, &rules->levels);
    }
    return BaseStats{.hp = (int)c->base.max_hp,
                     .ap = (int)c->base.max_ap,
                     .power = (int)c->base.power,
                     .defense = (int)c->base.defense,
                     .agility = (int)c->base.agility,
                     .intel = (int)c->base.intelligence};
}

int PartyEditorSetLevel(int index, int target_level)
{
    if (!IsEditableCharacter(index))
    {
        return 0;
    }
    const CalcRules* rules = ActiveRules();
    const CalcOps* ops = CalcDefaultOps();
    target_level = std::clamp<int>(target_level, 1, rules->levels.max_level);

    Character* c = &g_SaveData.characters[index];
    const int prev_level = c->level;
    const bool raising = target_level > prev_level;
    BaseStats stats = InitialBaseStats(ops, rules, index, c, raising);

    if (c->master_id < MASTER_COUNT)
    {
        c->master_level = (u8)std::clamp<int>((int)c->master_level, 1, target_level);
    }
    for (int lvl = raising ? prev_level : 1; lvl < target_level; ++lvl)
    {
        CalcLevelGains row;
        CalcLevelUpGains(ops, rules, index, lvl, &row);
        const bool with_master =
            c->master_id < MASTER_COUNT && std::cmp_greater_equal(lvl, c->master_level);
        AccumulateLevelUpGains(stats, row, c, with_master);
        EnsureNaturalAbility(index, row.ability);
        EnsureNaturalAbility(index, row.extra_ability);
    }
    c->level = (u8)target_level;
    if (target_level < prev_level)
    {
        PruneNaturalAbilitiesAbove(index, &c->abilities, target_level);
    }
    c->exp = CalcTotalExpForLevel(ops, rules, index, target_level);
    c->status = 0;
    c->fatigue = 0;
    StoreCappedBaseStats(c, ops, rules, stats);
    Char_RebuildStats(c);
    c->hp = c->stats.max_hp;
    c->ap = c->stats.max_ap;
    c->willpower = c->stats.willpower;
    SyncActivePartyMirror(index);
    return 1;
}

int PartyEditorResetAllToLevel1(void)
{
    int count = 0;
    for (int i = 0; i < LEVEL_GROWTH_CHARACTER_COUNT; ++i)
    {
        if (PartyEditorSetLevel(i, 1) != 0)
        {
            ++count;
        }
    }
    return count;
}

static int ApplyResetToDefaultsUnchecked(int index)
{
    Character* c = &g_SaveData.characters[index];
    PartyEditorStashSkills(index);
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

int PartyEditorResetToDefaults(int index)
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

int PartyEditorResetAllToDefaults(void)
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

void PartyEditorNoteLevelUp(int index)
{
    if (index < 0 || index >= LEVEL_GROWTH_CHARACTER_COUNT || (s_levelled_up & (1U << index)) != 0U)
    {
        return;
    }
    s_levelled_up |= 1U << index;
    s_before_level_up[index] = g_SaveData.characters[index].abilities;
}

void PartyEditorReset(void)
{
    s_levelled_up = 0U;
}

void PartyEditorDropRegrantedAbilities(void)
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

int PartyEditorStashSkills(int index)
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

    for (unsigned char id : c->abilities.skill)
    {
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

int PartyEditorMasterCount(void)
{
    return MASTER_COUNT;
}

const char* PartyEditorMasterName(int master_id)
{
    if (master_id < 0 || master_id >= MASTER_COUNT)
    {
        return "";
    }
    return kMasterNames[master_id];
}

int PartyEditorMasterInfoGet(int master_id, PartyEditorMasterInfo* out)
{
    if (out == nullptr || master_id < 0 || master_id >= MASTER_COUNT)
    {
        return 0;
    }
    const MasterStats& bonus = kMasterStatBonuses[master_id];
    const MasterSkillSchedule& skills = kMasterSkillSchedules[master_id];
    out->hp = bonus.hp_bonus;
    out->ap = bonus.ap_bonus;
    out->power = bonus.power_bonus;
    out->defense = bonus.defense_bonus;
    out->agility = bonus.agility_bonus;
    out->intelligence = bonus.intelligence_bonus;
    for (int i = 0; i < PARTY_EDITOR_MAX_MASTER_SKILLS; ++i)
    {
        out->skill_levels[i] = skills.levels[i];
    }
    out->skill_count = skills.count;
    return 1;
}

uint32_t PartyEditorReadZenny(void)
{
    return g_SaveData.zenny;
}

void PartyEditorWriteZenny(uint32_t amount)
{
    const auto max_zenny = (uint32_t)GameLimitDefault(GAME_LIMIT_ZENNY);
    g_SaveData.zenny = amount > max_zenny ? max_zenny : amount;
}

static CalcRules ResolveExtendedLevelRules(int max_level, scaling::ScaleCurve curve)
{
    constexpr int kSurgePostCapEffPct = 80;
    constexpr int kRevampedPostCapEffPct = 65;
    CalcRules rules{};
    CalcRulesLoadPreset(&rules, CALC_PRESET_UNBOUNDED);
    rules.levels.max_level =
        std::clamp(max_level, scaling::kMaxLevelRetail, scaling::kMaxLevelUnlocked);
    rules.levels.scaling_curve = static_cast<int32_t>(curve);
    if (curve != scaling::ScaleCurve::Off)
    {
        rules.levels.post_cap_efficiency_pct =
            curve == scaling::ScaleCurve::Overdrive ? kSurgePostCapEffPct : kRevampedPostCapEffPct;
    }
    return rules;
}

static int ComputeTargetLevelForExp(const CalcOps* ops, const CalcRules& rules, int char_id,
                                    uint64_t current_exp, scaling::ScaleCurve curve)
{
    const int capped_max = rules.levels.max_level;
    const int vanilla_rows = GameCanonicalCountsGet()->growth_level_count;
    uint64_t required = 0U;
    int new_level = 1;
    while (new_level < capped_max)
    {
        uint32_t step_exp = CalcLevelUpExp(ops, &rules, char_id, new_level);
        if (new_level >= vanilla_rows && curve != scaling::ScaleCurve::Off)
        {
            step_exp = scaling::EvalPostTableExp(
                new_level, vanilla_rows, rules.levels.past_table_exp_base,
                rules.levels.past_table_exp_step, rules.levels.exp_ceiling, curve,
                &runtime::HostScalingConfig());
        }
        required += step_exp;
        if (current_exp < required)
        {
            break;
        }
        ++new_level;
    }
    return new_level;
}

void PartyEditorApplyExtendedLevelUps(int char_id, int max_level, int scaling_curve)
{
    if (char_id < 0 || char_id >= LEVEL_GROWTH_CHARACTER_COUNT)
    {
        return;
    }
    const auto curve =
        static_cast<scaling::ScaleCurve>(std::clamp(scaling_curve, 0, scaling::kMaxScaleCurve));
    const CalcRules rules = ResolveExtendedLevelRules(max_level, curve);
    const CalcOps* ops = CalcDefaultOps();
    Character* c = &g_SaveData.characters[char_id];
    const int current_level = static_cast<int>(c->level);
    if (current_level <= 0 || current_level >= rules.levels.max_level)
    {
        return;
    }
    const int new_level = ComputeTargetLevelForExp(ops, rules, char_id, c->exp, curve);
    if (new_level <= current_level)
    {
        return;
    }
    BaseStats stats{.hp = static_cast<int>(c->base.max_hp),
                    .ap = static_cast<int>(c->base.max_ap),
                    .power = static_cast<int>(c->base.power),
                    .defense = static_cast<int>(c->base.defense),
                    .agility = static_cast<int>(c->base.agility),
                    .intel = static_cast<int>(c->base.intelligence)};
    for (int lvl = current_level; lvl < new_level; ++lvl)
    {
        PartyEditorNoteLevelUp(char_id);
        CalcLevelGains row{};
        CalcLevelUpGains(ops, &rules, char_id, lvl, &row);
        const bool with_master =
            c->master_id < MASTER_COUNT && std::cmp_greater_equal(lvl, c->master_level);
        AccumulateLevelUpGains(stats, row, c, with_master);
        EnsureNaturalAbility(char_id, row.ability);
        EnsureNaturalAbility(char_id, row.extra_ability);
    }
    c->level = static_cast<u8>(new_level);
    StoreCappedBaseStats(c, ops, &rules, stats);
    Char_RebuildStats(c);
    SyncActivePartyMirror(char_id);
}

uint32_t PartyEditorNextLevelExp(int index)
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
    return CalcNextLevelExp(CalcDefaultOps(), ActiveRules(), index, (int)level);
}

#include "games/bof3/formulas/calc_abilities.h"

int AbilityScalingCategory(int ability_id)
{
    return AbilityScalingCategoryFor(ability_id);
}

int AbilityIsOffensiveMagic(int ability_id)
{
    const int category = AbilityScalingCategoryFor(ability_id);
    return (category == CALC_VALUE_MAGIC_ATTACK || category == CALC_VALUE_DRAGON) ? 1 : 0;
}

int PartyEditorReadSlot(int slot)
{
    if (slot < 0 || slot >= kActivePartySlots)
    {
        return -1;
    }
    const u8 char_id = g_SaveData.party.order[PARTY_ORDER_FIELD][slot];
    return char_id == CHAR_ID_BLANK ? -1 : static_cast<int>(char_id);
}

int PartyEditorSwapSlot(int slot, int char_id)
{
    if (slot < 0 || slot >= kActivePartySlots)
    {
        return 0;
    }
    u8 target_id = CHAR_ID_BLANK;
    if (char_id == -1)
    {
        if (slot == 0)
        {
            return 0;
        }
        target_id = CHAR_ID_BLANK;
    }
    else if (char_id >= 0 && char_id < CHAR_ID_SLOT_COUNT)
    {
        target_id = static_cast<u8>(char_id);
    }
    else
    {
        return 0;
    }
    bof3::PartyTriple field_order{};
    bof3::PartyTriple battle_order{};
    for (int i = 0; i < kActivePartySlots; ++i)
    {
        field_order[static_cast<std::size_t>(i)] = g_SaveData.party.order[PARTY_ORDER_FIELD][i];
        battle_order[static_cast<std::size_t>(i)] = g_SaveData.party.order[PARTY_ORDER_BATTLE][i];
    }
    if (!bof3::ApplyPartyOrderSwap(field_order, battle_order, slot, target_id))
    {
        return 0;
    }
    if (!bof3::IsSupportedPartyOrder(field_order))
    {
        return 0;
    }
    const bool in_battle = g_GameMode == GAME_MODE_BATTLE;
    (void)bof3::PartyLineupSync::FlushAndRebuild(field_order, battle_order, in_battle);
    return 1;
}
