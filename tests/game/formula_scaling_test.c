#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/state.h"

#include "common/util.h"
#include "engine/party/character/character.h"
#include "formulas/ability_scaling.h"
#include "formulas/formula_profile.h"
#include "formulas/progression.h"
#include "menu/save_data.h"
#include "party_editor.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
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

static void ResetAllSaveState(void)
{
    memset(&g_SaveData, 0, sizeof(g_SaveData));
    memset(&g_Game, 0, sizeof(g_Game));
    memcpy(g_SaveData.characters, g_NewGameCharacters, sizeof(g_NewGameCharacters));
}

static bool CheckPresets(void)
{
    static const int caps[] = {99, 99, 150, 255};
    for (int preset = 0; preset < FORMULA_PRESET_COUNT; ++preset)
    {
        FormulaProfile profile;
        memset(&profile, 0xA5, sizeof(profile));
        FormulaProfileLoadPreset(&profile, (FormulaPreset)preset);
        CHECK(profile.version == FORMULA_PROFILE_VERSION);
        CHECK(FormulaProfileValidate(&profile) == 1);
        CHECK(profile.progression.max_level == caps[preset]);
        CHECK(FormulaProfilePresetName((FormulaPreset)preset) != 0);
        CHECK(FormulaProfilePresetDescription((FormulaPreset)preset) != 0);
        CHECK(FormulaProfilePresetDescription((FormulaPreset)preset)[0] != '\0');
    }
    CHECK(strcmp(FormulaProfilePresetName(FORMULA_PRESET_RETAIL), "retail") == 0);
    CHECK(strcmp(FormulaProfilePresetName(FORMULA_PRESET_BALANCED), "balanced") == 0);
    CHECK(strcmp(FormulaProfilePresetName(FORMULA_PRESET_EXTENDED), "extended") == 0);
    CHECK(strcmp(FormulaProfilePresetName(FORMULA_PRESET_UNBOUNDED), "unbounded") == 0);
    CHECK(strcmp(FormulaProfilePresetName(FORMULA_PRESET_COUNT), "custom") == 0);

    FormulaProfile zeroed;
    memset(&zeroed, 0, sizeof(zeroed));
    CHECK(FormulaProfileValidate(&zeroed) == 0);
    FormulaProfileNormalize(&zeroed);
    CHECK(zeroed.version == FORMULA_PROFILE_VERSION);
    CHECK(zeroed.progression.max_level == 1);
    CHECK(zeroed.progression.extended_exp_base == 65535U);
    CHECK(FormulaProfileValidate(&zeroed) == 1);
    zeroed.progression.max_level = 0;
    CHECK(FormulaProfileValidate(&zeroed) == 0);
    FormulaProfileNormalize(&zeroed);
    CHECK(zeroed.progression.max_level == 1);
    return true;
}

static bool CheckMagicScaling(void)
{
    int32_t stats[SCALING_STAT_COUNT] = {0};
    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    const MagicScaleRule* attack = &retail.magic[ABILITY_CAT_ATTACK];
    stats[SCALING_STAT_INTELLIGENCE] = 0;
    CHECK(MagicScalePercent(attack, stats) == 100);
    stats[SCALING_STAT_INTELLIGENCE] = 100;
    CHECK(MagicScalePercent(attack, stats) == 200);
    stats[SCALING_STAT_INTELLIGENCE] = 250;
    CHECK(MagicScalePercent(attack, stats) == 350);
    stats[SCALING_STAT_INTELLIGENCE] = 999;
    CHECK(MagicScalePercent(attack, stats) == 1099);
    stats[SCALING_STAT_INTELLIGENCE] = 100;
    CHECK(MagicScaleApply(100, attack, stats, 32767) == 200);
    CHECK(MagicScaleApply(100, attack, stats, 150) == 150);
    CHECK(MagicScaleApply(0, attack, stats, 150) == 0);
    CHECK(MagicScalePercent(attack, 0) == 100);
    CHECK(MagicScalePercent(&retail.magic[ABILITY_CAT_HEAL], stats) == 200);
    CHECK(MagicScalePercent(&retail.magic[ABILITY_CAT_STATUS], stats) == 100);

    FormulaProfile balanced;
    FormulaProfileLoadPreset(&balanced, FORMULA_PRESET_BALANCED);
    const MagicScaleRule* balanced_attack = &balanced.magic[ABILITY_CAT_ATTACK];
    stats[SCALING_STAT_INTELLIGENCE] = 250;
    CHECK(MagicScalePercent(balanced_attack, stats) == 350);
    stats[SCALING_STAT_INTELLIGENCE] = 500;
    CHECK(MagicScaleEffectiveStat(500, balanced_attack) == 375);
    CHECK(MagicScalePercent(balanced_attack, stats) == 475);
    stats[SCALING_STAT_INTELLIGENCE] = 10000;
    CHECK(MagicScaleEffectiveStat(10000, balanced_attack) == 5125);
    CHECK(MagicScalePercent(balanced_attack, stats) == 1000);

    FormulaProfile extended;
    FormulaProfileLoadPreset(&extended, FORMULA_PRESET_EXTENDED);
    memset(stats, 0, sizeof(stats));
    stats[SCALING_STAT_INTELLIGENCE] = 100;
    stats[SCALING_STAT_LEVEL] = 100;
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_ATTACK], stats) == 200);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_STATUS], stats) == 130);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_STAT_CHANGE], stats) == 130);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_DRAIN_HP], stats) == 150);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_DRAIN_AP], stats) == 125);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_PERCENT_HP], stats) == 105);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_INSTANT_DEATH], stats) == 125);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_BREATH], stats) == 105);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_HYBRID_PHYSICAL], stats) == 105);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_REVIVE], stats) == 125);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_CLEANSE], stats) == 100);
    CHECK(MagicScalePercent(&extended.magic[ABILITY_CAT_UTILITY], stats) == 100);

    FormulaProfile unbounded;
    FormulaProfileLoadPreset(&unbounded, FORMULA_PRESET_UNBOUNDED);
    memset(stats, 0, sizeof(stats));
    stats[SCALING_STAT_INTELLIGENCE] = 100;
    stats[SCALING_STAT_LEVEL] = 255;
    stats[SCALING_STAT_AGILITY] = 100;
    CHECK(MagicScalePercent(&unbounded.magic[ABILITY_CAT_ATTACK], stats) == 225);
    CHECK(MagicScalePercent(&unbounded.magic[ABILITY_CAT_HEAL], stats) == 225);
    CHECK(MagicScalePercent(&unbounded.magic[ABILITY_CAT_HYBRID_PHYSICAL], stats) == 122);
    stats[SCALING_STAT_INTELLIGENCE] = 1000;
    stats[SCALING_STAT_LEVEL] = 200;
    CHECK(MagicScalePercent(&unbounded.magic[ABILITY_CAT_STATUS], stats) == 400);
    stats[SCALING_STAT_INTELLIGENCE] = 2000;
    stats[SCALING_STAT_LEVEL] = 0;
    CHECK(MagicScaleEffectiveStat(2000, &unbounded.magic[ABILITY_CAT_ATTACK]) == 1499);
    CHECK(MagicScalePercent(&unbounded.magic[ABILITY_CAT_ATTACK], stats) == 1599);
    CHECK(FormulaScalePercent(250, 40) == 100);
    CHECK(FormulaScalePercent(1, 50) == 0);

    MagicScaleRule disabled = attack[0];
    disabled.enabled = 0;
    CHECK(MagicScalePercent(&disabled, stats) == 100);
    MagicScaleRule min_clamped = attack[0];
    min_clamped.base_percent = 0;
    memset(min_clamped.terms, 0, sizeof(min_clamped.terms));
    min_clamped.min_percent = 50;
    min_clamped.max_percent = 80;
    CHECK(MagicScalePercent(&min_clamped, stats) == 50);
    min_clamped.base_percent = 300;
    CHECK(MagicScalePercent(&min_clamped, stats) == 80);
    return true;
}

static bool CheckFieldRegen(void)
{
    FormulaProfile balanced;
    FormulaProfileLoadPreset(&balanced, FORMULA_PRESET_BALANCED);
    FieldRegenState state;
    FieldRegenReset(&state);
    FieldRegenDelta delta;

    FieldRegenAdvance(&state, &balanced.field_regen, 9, 100, 500, 50, 300, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);
    CHECK(state.hp_steps == 9U && state.ap_steps == 9U);

    FieldRegenAdvance(&state, &balanced.field_regen, 1, 100, 500, 50, 300, &delta);
    CHECK(delta.hp_delta == 5 && delta.ap_delta == 0);
    CHECK(delta.hp_ticks == 1 && delta.ap_ticks == 0);
    CHECK(state.hp_steps == 0U && state.ap_steps == 10U);

    FieldRegenAdvance(&state, &balanced.field_regen, 10, 100, 500, 50, 300, &delta);
    CHECK(delta.hp_delta == 5 && delta.ap_delta == 1);
    CHECK(delta.hp_ticks == 1 && delta.ap_ticks == 1);
    CHECK(state.hp_steps == 0U && state.ap_steps == 0U);

    FieldRegenAdvance(&state, &balanced.field_regen, 20, 499, 500, 299, 300, &delta);
    CHECK(delta.hp_delta == 1 && delta.ap_delta == 1);
    FieldRegenAdvance(&state, &balanced.field_regen, 20, 500, 500, 300, 300, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0 && delta.hp_ticks == 0 && delta.ap_ticks == 0);
    FieldRegenAdvance(&state, &balanced.field_regen, 20, 0, 500, 0, 300, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 1);

    FieldRegenConfig tiny = balanced.field_regen;
    tiny.hp.rate_basis_points = 1;
    tiny.hp.interval_steps = 1;
    tiny.hp.min_flat = 1;
    tiny.ap.rate_basis_points = 0;
    tiny.ap.interval_steps = 1;
    tiny.ap.min_flat = 1;
    FieldRegenReset(&state);
    FieldRegenAdvance(&state, &tiny, 1, 0, 1, 0, 1, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 1);

    FieldRegenConfig disabled = balanced.field_regen;
    disabled.hp.enabled = 0;
    disabled.ap.enabled = 0;
    FieldRegenReset(&state);
    FieldRegenAdvance(&state, &disabled, 100, 1, 500, 1, 300, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0 && delta.hp_ticks == 0 && delta.ap_ticks == 0);
    CHECK(state.hp_steps == 0U && state.ap_steps == 0U);

    FormulaProfile unbounded;
    FormulaProfileLoadPreset(&unbounded, FORMULA_PRESET_UNBOUNDED);
    CHECK(unbounded.field_regen.hp.enabled == 1 && unbounded.field_regen.ap.enabled == 1);
    CHECK(unbounded.field_regen.hp.interval_steps < unbounded.field_regen.ap.interval_steps);
    CHECK(unbounded.field_regen.hp.rate_basis_points > unbounded.field_regen.ap.rate_basis_points);
    FieldRegenReset(&state);
    FieldRegenAdvance(&state, &unbounded.field_regen, 10, 500, 1000, 500, 1000, &delta);
    CHECK(delta.hp_delta == 100 && delta.ap_delta == 20);
    CHECK(delta.hp_delta > delta.ap_delta);
    FieldRegenReset(&state);
    FieldRegenAdvance(&state, 0, 10, 1, 2, 1, 2, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);
    return true;
}

static bool CheckChanceAndEconomyHelpers(void)
{
    CHECK(ChanceWithPity(20, 255, 0, 10, 5) == 20);
    CHECK(ChanceWithPity(20, 255, 2, 10, 5) == 40);
    CHECK(ChanceWithPity(20, 255, 5, 10, 5) == 255);
    CHECK(ChanceWithPity(20, 255, 99, 10, 5) == 255);
    CHECK(ChanceWithPity(300, 255, 0, 10, 5) == 255);
    CHECK(ChanceWithPity(20, 255, 2, 10, 0) == 20);

    CHECK(LearnDenominatorWithPity(64, 0, 1, 4) == 64);
    CHECK(LearnDenominatorWithPity(64, 1, 1, 4) == 32);
    CHECK(LearnDenominatorWithPity(64, 3, 1, 4) == 8);
    CHECK(LearnDenominatorWithPity(64, 9, 1, 4) == 4);
    CHECK(LearnDenominatorWithPity(64, 99, 1, 31) == 1);
    CHECK(LearnDenominatorWithPity(1, 99, 1, 4) == 1);

    CHECK(EscapeChanceApply(20, 1, 64) == 40);
    CHECK(EscapeChanceApply(40, 1, 64) == 64);
    CHECK(EscapeChanceApply(20, 0, 64) == 20);
    CHECK(EscapeChanceApply(0, 1, 64) == 0);

    CHECK(FormulaApCostApply(10, 50, 255) == 5);
    CHECK(FormulaApCostApply(1, 50, 255) == 1);
    CHECK(FormulaApCostApply(10, 0, 255) == 0);
    CHECK(FormulaApCostApply(0, 50, 255) == 0);
    CHECK(FormulaApCostApply(200, 200, 255) == 255);
    CHECK(FormulaApCostApply(10, 150, 255) == 15);

    CHECK(FormulaShopPriceApply(100, 80, 1, 9999999) == 80);
    CHECK(FormulaShopPriceApply(1, 1, 1, 9999999) == 1);
    CHECK(FormulaShopPriceApply(0, 80, 1, 9999999) == 0);
    CHECK(FormulaShopPriceApply(9999999, 300, 1, 9999999) == 9999999);
    CHECK(FormulaShopSellPriceApply(100, 80, 125, 1, 1, 9999999) == 80);
    CHECK(FormulaShopSellPriceApply(100, 80, 125, 0, 1, 9999999) == 125);
    CHECK(FormulaShopSellPriceApply(100, 100, 50, 0, 1, 9999999) == 50);

    CHECK(FormulaEncounterThresholdApply(100, 100) == 100);
    CHECK(FormulaEncounterThresholdApply(100, 200) == 50);
    CHECK(FormulaEncounterThresholdApply(100, 50) == 200);
    CHECK(FormulaEncounterThresholdApply(0, 100) == 0);
    CHECK(FormulaEncounterThresholdApply(100, 0) == INT_MAX);
    CHECK(FormulaEncounterThresholdApply(100, 1000) == 10);

    CHECK(FormulaRewardScaleApply(100, 5, 9999999) == 500);
    CHECK(FormulaRewardScaleApply(100, 1, 9999999) == 100);
    CHECK(FormulaRewardScaleApply(0, 5, 9999999) == 0);
    CHECK(FormulaRewardScaleApply(100, 100, 1000) == 1000);
    CHECK(ChanceScaleApply(100, 2, 255) == 200);
    CHECK(ChanceScaleApply(200, 2, 255) == 255);
    CHECK(ChanceScaleApply(50, 1, 255) == 50);
    CHECK(ChanceScaleApply(0, 2, 255) == 0);
    return true;
}

static bool CheckProgression(void)
{
    ResetAllSaveState();
    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);

    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 0, &retail) == 0U);
    for (int row = 1; row < LEVEL_GROWTH_LEVEL_COUNT; ++row)
    {
        CHECK(ProgressionRowExp(CHAR_INDEX_RYU, row, &retail) ==
              (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp);
        const LevelGains gains = ProgressionRowGains(CHAR_INDEX_RYU, row, &retail);
        const LevelGrowth* raw = &g_LevelGrowth[CHAR_INDEX_RYU][row];
        CHECK(gains.hp == raw->hp && gains.ap == raw->ap);
        CHECK(gains.power == (int)(raw->power_defense >> 4));
        CHECK(gains.defense == (int)(raw->power_defense & 0xFU));
        CHECK(gains.agility == (int)(raw->agility_intelligence >> 4));
        CHECK(gains.intelligence == (int)(raw->agility_intelligence & 0xFU));
        CHECK(gains.ability == raw->ability);
        CHECK(gains.extra_ability == raw->extra_ability);
    }
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 99, &retail) == 0U);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, 99, &retail).hp == 0);

    uint32_t retail_total = 0U;
    for (int row = 1; row < LEVEL_GROWTH_LEVEL_COUNT; ++row)
    {
        retail_total += (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp;
    }
    CHECK(ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 99, &retail) == retail_total);
    CHECK(ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 1, &retail) == 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 99, &retail) == 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 0, &retail) == 0U);

    ResetAllSaveState();
    for (int level = 1; level <= 99; ++level)
    {
        CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, level) == 1);
        const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
        CHECK(ryu->level == (u8)level);
        CHECK(ryu->exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, level, &retail));
        if (level < 99)
        {
            uint32_t expected_next = 0U;
            for (int row = 1; row <= level; ++row)
            {
                expected_next += (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp;
            }
            CHECK(Bof3PartyEditorNextLevelExp(CHAR_INDEX_RYU) == expected_next);
            CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, level, &retail) == expected_next);
        }
        else
        {
            CHECK(Bof3PartyEditorNextLevelExp(CHAR_INDEX_RYU) == 0U);
        }
    }

    const uint32_t next2 = ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 2, &retail);
    CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, 0U, &retail) == 1);
    CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, next2 - 1U, &retail) == 1);
    CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, next2, &retail) == 2);
    CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, UINT32_MAX, &retail) == 99);

    CHECK(ProgressionApplyStatCap(999, &retail, PROGRESSION_STAT_POWER) == 999);
    CHECK(ProgressionApplyStatCap(2000, &retail, PROGRESSION_STAT_POWER) == 999);
    CHECK(ProgressionApplyStatCap(2000, &retail, PROGRESSION_STAT_HP) == 999);

    FormulaProfile extended;
    FormulaProfileLoadPreset(&extended, FORMULA_PRESET_EXTENDED);
    CHECK(extended.progression.max_level == 150);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 99, &extended) == 65535U + 4096U);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 100, &extended) == 65535U + 4096U * 2U);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 150, &extended) == 0U);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, 120, &extended).ability == 0);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, 149, &extended).ability == 0);

    int tail[6] = {0};
    for (int row = 80; row <= 98; ++row)
    {
        const LevelGains g = ProgressionRowGains(CHAR_INDEX_RYU, row, &retail);
        tail[0] += g.hp;
        tail[1] += g.ap;
        tail[2] += g.power;
        tail[3] += g.defense;
        tail[4] += g.agility;
        tail[5] += g.intelligence;
    }
    int extended_tail[6] = {0};
    for (int row = 99; row <= 117; ++row)
    {
        const LevelGains g = ProgressionRowGains(CHAR_INDEX_RYU, row, &extended);
        CHECK(g.hp >= 0 && g.ap >= 0 && g.power >= 0 && g.defense >= 0 && g.agility >= 0 &&
              g.intelligence >= 0);
        CHECK(g.ability == 0 && g.extra_ability == 0);
        extended_tail[0] += g.hp;
        extended_tail[1] += g.ap;
        extended_tail[2] += g.power;
        extended_tail[3] += g.defense;
        extended_tail[4] += g.agility;
        extended_tail[5] += g.intelligence;
    }
    for (int i = 0; i < 6; ++i)
    {
        CHECK(extended_tail[i] == tail[i]);
    }
    const uint32_t extended150 = ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 150, &extended);
    CHECK(extended150 > retail_total);
    CHECK(extended150 < extended.progression.exp_ceiling);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 150, &extended) == 0U);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 149, &extended) > 0U);

    const int probe_levels[] = {2, 50, 99, 100, 120, 150};
    for (unsigned i = 0; i < sizeof(probe_levels) / sizeof(probe_levels[0]); ++i)
    {
        const int level = probe_levels[i];
        const uint32_t exp = ProgressionTotalExpForLevel(CHAR_INDEX_RYU, level, &extended);
        CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, exp, &extended) == level);
        if (level > 2)
        {
            CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, exp - 1U, &extended) == level - 1);
        }
    }

    CHECK(ProgressionApplyStatCap(999, &extended, PROGRESSION_STAT_POWER) == 999);
    CHECK(ProgressionApplyStatCap(1999, &extended, PROGRESSION_STAT_POWER) == 1749);
    CHECK(ProgressionApplyStatCap(10000, &extended, PROGRESSION_STAT_POWER) == 2999);
    CHECK(ProgressionApplyStatCap(10000, &extended, PROGRESSION_STAT_HP) == 2999);

    FormulaProfile unbounded;
    FormulaProfileLoadPreset(&unbounded, FORMULA_PRESET_UNBOUNDED);
    CHECK(unbounded.progression.max_level == 255);
    CHECK(ProgressionApplyStatCap(1999, &unbounded, PROGRESSION_STAT_POWER) == 1499);
    CHECK(ProgressionApplyStatCap(100000, &unbounded, PROGRESSION_STAT_POWER) == 4999);
    CHECK(ProgressionApplyStatCap(100000, &unbounded, PROGRESSION_STAT_HP) == 9999);
    CHECK(ProgressionApplyStatCap(100000, &unbounded, PROGRESSION_STAT_AP) == 9999);
    const uint32_t unbounded255 = ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 255, &unbounded);
    CHECK(unbounded255 < unbounded.progression.exp_ceiling);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, 254, &unbounded) > 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 254, &unbounded) > 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 255, &unbounded) == 0U);
    return true;
}

static bool CheckPartyEditorProfileIntegration(void)
{
    ResetAllSaveState();
    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    CHECK(PartyEditorSetFormulaProfile(&retail) == 1);
    CHECK(PartyEditorLevelCap() == 99);
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 99) == 1);
    const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    const Stats retail99 = ryu->base;
    const uint32_t retail99_exp = ryu->exp;
    CHECK(retail99_exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 99, &retail));
    CHECK(Bof3PartyEditorNextLevelExp(CHAR_INDEX_RYU) == 0U);

    FormulaProfile extended;
    FormulaProfileLoadPreset(&extended, FORMULA_PRESET_EXTENDED);
    CHECK(PartyEditorSetFormulaProfile(&extended) == 1);
    CHECK(PartyEditorLevelCap() == 150);
    FormulaProfile loaded;
    CHECK(PartyEditorGetFormulaProfile(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);

    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 120) == 1);
    CHECK(ryu->level == 120);
    CHECK(ryu->exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 120, &extended));
    CHECK(ryu->exp > retail99_exp);
    CHECK(ryu->base.max_hp >= retail99.max_hp);
    CHECK(ryu->base.max_ap >= retail99.max_ap);
    CHECK(ryu->base.power >= retail99.power);
    CHECK(ryu->base.defense >= retail99.defense);
    CHECK(ryu->base.agility >= retail99.agility);
    CHECK(ryu->base.intelligence >= retail99.intelligence);
    CHECK(ryu->base.max_hp <= extended.progression.hp_cap);
    CHECK(ryu->base.power <= extended.progression.stat_hard_cap);

    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 500) == 1);
    CHECK(ryu->level == 150);
    CHECK(ryu->exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 150, &extended));
    CHECK(ryu->base.max_hp <= extended.progression.hp_cap);

    Bof3PartyEditorEdit edit = {
        .base_hp = 5000,
        .base_ap = 5000,
        .base_power = 5000,
        .base_defense = 5000,
        .base_agility = 5000,
        .base_intelligence = 5000,
        .master_id = -1,
        .master_level = 0,
    };
    CHECK(Bof3PartyEditorWrite(CHAR_INDEX_RYU, &edit) == 1);
    CHECK(ryu->base.max_hp == 2999 && ryu->base.max_ap == 2999);
    CHECK(ryu->base.power == 2999 && ryu->base.defense == 2999);
    CHECK(ryu->base.agility == 2999 && ryu->base.intelligence == 2999);

    FormulaProfile invalid;
    FormulaProfileLoadPreset(&invalid, FORMULA_PRESET_RETAIL);
    invalid.version = 0;
    CHECK(FormulaProfileValidate(&invalid) == 0);
    CHECK(PartyEditorSetFormulaProfile(&invalid) == 0);
    CHECK(PartyEditorGetFormulaProfile(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);
    CHECK(PartyEditorLevelCap() == 150);

    CHECK(PartyEditorSetFormulaProfile(0) == 1);
    CHECK(PartyEditorLevelCap() == 99);
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, 150) == 1);
    CHECK(ryu->level == 99);
    CHECK(ryu->exp == retail99_exp);
    CHECK(ryu->base.max_hp == retail99.max_hp);
    CHECK(ryu->base.max_ap == retail99.max_ap);
    CHECK(ryu->base.power == retail99.power);
    CHECK(ryu->base.defense == retail99.defense);
    CHECK(ryu->base.agility == retail99.agility);
    CHECK(ryu->base.intelligence == retail99.intelligence);
    CHECK(PartyEditorGetFormulaProfile(0) == 0);
    return true;
}

static bool CheckAbilityManifest(void)
{
    CHECK(AbilityScalingValidate() == 1);
    CHECK(AbilityScalingSpecFor(0) == 0);
    CHECK(AbilityScalingSpecFor(ABILITY_SCALING_COUNT) == 0);
    CHECK(AbilityScalingCategoryFor(0) == -1);
    CHECK(AbilityScalingCategoryFor(ABILITY_SCALING_COUNT) == -1);
    for (int id = 1; id < ABILITY_SCALING_COUNT; ++id)
    {
        const AbilityScalingSpec* spec = AbilityScalingSpecFor(id);
        CHECK(spec != 0);
        CHECK(spec->category < ABILITY_CAT_COUNT);
        CHECK(spec->flags != ABILITY_FLAG_NONE);
        CHECK(spec->primary_stat < SCALING_STAT_COUNT);
        CHECK(spec->secondary_stat < SCALING_STAT_COUNT);
        CHECK(AbilityScalingCategoryFor(id) == (int)spec->category);
    }

    const AbilityScalingSpec* heal = AbilityScalingSpecFor(70);
    CHECK(heal != 0 && heal->category == ABILITY_CAT_HEAL);
    CHECK((heal->flags & ABILITY_FLAG_HEAL) != 0U);
    CHECK(heal->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(heal->secondary_stat == SCALING_STAT_MAX_HP);

    const AbilityScalingSpec* flare = AbilityScalingSpecFor(91);
    CHECK(flare != 0 && flare->category == ABILITY_CAT_ATTACK);
    CHECK(flare->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(flare->secondary_stat == SCALING_STAT_LEVEL);
    CHECK(AbilityScalingSpecFor(114) != 0 &&
          AbilityScalingSpecFor(114)->category == ABILITY_CAT_ATTACK);
    CHECK(AbilityScalingSpecFor(193) != 0 &&
          AbilityScalingSpecFor(193)->category == ABILITY_CAT_ATTACK);

    const AbilityScalingSpec* mind_sword = AbilityScalingSpecFor(6);
    CHECK(mind_sword != 0 && mind_sword->category == ABILITY_CAT_HYBRID_PHYSICAL);
    CHECK(mind_sword->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(mind_sword->secondary_stat == SCALING_STAT_POWER);
    CHECK((mind_sword->flags & ABILITY_FLAG_DAMAGE) != 0U);
    const AbilityScalingSpec* snap = AbilityScalingSpecFor(13);
    CHECK(snap != 0 && snap->category == ABILITY_CAT_HYBRID_PHYSICAL);
    CHECK((snap->flags & ABILITY_FLAG_PHYSICAL) != 0U);

    CHECK(AbilityScalingSpecFor(105) != 0 &&
          AbilityScalingSpecFor(105)->category == ABILITY_CAT_INSTANT_DEATH);
    CHECK(AbilityScalingSpecFor(106) != 0 &&
          AbilityScalingSpecFor(106)->category == ABILITY_CAT_INSTANT_DEATH);
    CHECK(AbilityScalingSpecFor(78) != 0 &&
          AbilityScalingSpecFor(78)->category == ABILITY_CAT_DRAIN_AP);
    CHECK(AbilityScalingSpecFor(79) != 0 &&
          AbilityScalingSpecFor(79)->category == ABILITY_CAT_DRAIN_HP);
    CHECK(AbilityScalingSpecFor(183) != 0 &&
          AbilityScalingSpecFor(183)->category == ABILITY_CAT_DRAIN_HP);
    CHECK(AbilityScalingSpecFor(46) != 0 &&
          AbilityScalingSpecFor(46)->category == ABILITY_CAT_BREATH);
    CHECK(AbilityScalingSpecFor(120) != 0 &&
          AbilityScalingSpecFor(120)->category == ABILITY_CAT_BREATH);
    CHECK((AbilityScalingSpecFor(120)->flags & ABILITY_FLAG_DRAGON_GENE) != 0U);
    CHECK(AbilityScalingSpecFor(218) != 0 &&
          AbilityScalingSpecFor(218)->category == ABILITY_CAT_BREATH);
    CHECK(AbilityScalingSpecFor(222) != 0 &&
          AbilityScalingSpecFor(222)->category == ABILITY_CAT_DRAGON);
    CHECK(AbilityScalingSpecFor(139) != 0 &&
          AbilityScalingSpecFor(139)->category == ABILITY_CAT_STATUS);
    CHECK((AbilityScalingSpecFor(139)->flags & ABILITY_FLAG_PHYSICAL) != 0U);
    CHECK(AbilityScalingSpecFor(152) != 0 &&
          AbilityScalingSpecFor(152)->category == ABILITY_CAT_STATUS);
    CHECK((AbilityScalingSpecFor(152)->flags & ABILITY_FLAG_HEAL) != 0U);
    CHECK(AbilityScalingSpecFor(161) != 0 &&
          AbilityScalingSpecFor(161)->category == ABILITY_CAT_PERCENT_HP);
    CHECK((AbilityScalingSpecFor(161)->flags & ABILITY_FLAG_PHYSICAL) != 0U);
    CHECK(AbilityScalingSpecFor(162) != 0 &&
          AbilityScalingSpecFor(162)->category == ABILITY_CAT_HEAL);
    CHECK(AbilityScalingSpecFor(168) != 0 &&
          AbilityScalingSpecFor(168)->category == ABILITY_CAT_HEAL);
    CHECK((AbilityScalingSpecFor(168)->flags & ABILITY_FLAG_CLEANSE) != 0U);
    CHECK(AbilityScalingSpecFor(158) != 0 &&
          AbilityScalingSpecFor(158)->category == ABILITY_CAT_UTILITY);
    CHECK(AbilityScalingSpecFor(216) != 0 &&
          AbilityScalingSpecFor(216)->category == ABILITY_CAT_UTILITY);
    CHECK((AbilityScalingSpecFor(216)->flags & ABILITY_FLAG_STEAL) != 0U);
    CHECK(AbilityScalingSpecFor(149) != 0 &&
          AbilityScalingSpecFor(149)->category == ABILITY_CAT_UTILITY);
    CHECK(AbilityScalingSpecFor(179) != 0 &&
          AbilityScalingSpecFor(179)->category == ABILITY_CAT_CLEANSE);
    return true;
}

int main(void)
{
    return CheckPresets() && CheckMagicScaling() && CheckFieldRegen() && CheckChanceAndEconomyHelpers() &&
                   CheckProgression() && CheckPartyEditorProfileIntegration() && CheckAbilityManifest()
               ? 0
               : 1;
}
