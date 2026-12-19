#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/state.h"

#include "common/util.h"
#include "engine/party/character/character.h"
#include "formulas/ability_scaling.h"
#include "formulas/formula_canonical.h"
#include "formulas/formula_profile.h"
#include "formulas/formula_values.h"
#include "formulas/progression.h"
#include "menu/save_data.h"
#include "party_editor.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern Character g_NewGameCharacters[CHAR_INDEX_COUNT];
extern int FormulaTestSetHookCap(const char* name, int value);
extern int FormulaTestClearHookCap(const char* name);

/* Intentional tuning assertions for the non-retail presets (not game-supplied defaults). */
enum
{
    kExtendedMaxLevel = 150,
    kExtendedExpCeiling = 25000000,
    kExtendedStatCap = 2999,
    kExtendedHpCap = 2999,
    kExtendedApCap = 2999,
    kUnboundedStatCap = 4999,
    kUnboundedHpCap = 9999,
    kUnboundedApCap = 9999,
    kProgressionTailWindow = 19,
    kProbeMidLevel = 50,
};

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
    const int retail_cap = FormulaLimitDefault(FORMULA_LIMIT_LEVEL);
    const int caps[] = {retail_cap, retail_cap, kExtendedMaxLevel, UINT8_MAX};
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
    CHECK(zeroed.progression.extended_exp_base == UINT16_MAX);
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
    stats[SCALING_STAT_INTELLIGENCE] = FormulaLimitDefault(FORMULA_LIMIT_STAT);
    CHECK(MagicScalePercent(attack, stats) == 100 + FormulaLimitDefault(FORMULA_LIMIT_STAT));
    stats[SCALING_STAT_INTELLIGENCE] = 100;
    CHECK(MagicScaleApply(100, attack, stats, INT_MAX) == 200);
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
    stats[SCALING_STAT_LEVEL] = UINT8_MAX;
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
    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    const int32_t byte_chance_ceiling = UINT8_MAX;
    const int32_t ap_cost_cap = retail.economy.ap_cost_cap;
    const int32_t shop_min = retail.economy.shop_min_price;
    const int32_t shop_max = retail.economy.shop_max_price;
    const int32_t reward_cap = FormulaLimitDefault(FORMULA_LIMIT_ZENNY);

    CHECK(ChanceWithPity(20, byte_chance_ceiling, 0, 10, 5) == 20);
    CHECK(ChanceWithPity(20, byte_chance_ceiling, 2, 10, 5) == 40);
    CHECK(ChanceWithPity(20, byte_chance_ceiling, 5, 10, 5) == byte_chance_ceiling);
    CHECK(ChanceWithPity(20, byte_chance_ceiling, 99, 10, 5) == byte_chance_ceiling);
    CHECK(ChanceWithPity(byte_chance_ceiling + 45, byte_chance_ceiling, 0, 10, 5) ==
          byte_chance_ceiling);
    CHECK(ChanceWithPity(20, byte_chance_ceiling, 2, 10, 0) == 20);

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

    CHECK(FormulaApCostApply(10, 50, ap_cost_cap) == 5);
    CHECK(FormulaApCostApply(1, 50, ap_cost_cap) == 1);
    CHECK(FormulaApCostApply(10, 0, ap_cost_cap) == 0);
    CHECK(FormulaApCostApply(0, 50, ap_cost_cap) == 0);
    CHECK(FormulaApCostApply(200, 200, ap_cost_cap) == ap_cost_cap);
    CHECK(FormulaApCostApply(10, 150, ap_cost_cap) == 15);

    CHECK(FormulaShopPriceApply(100, 80, shop_min, shop_max) == 80);
    CHECK(FormulaShopPriceApply(1, 1, shop_min, shop_max) == shop_min);
    CHECK(FormulaShopPriceApply(0, 80, shop_min, shop_max) == 0);
    CHECK(FormulaShopPriceApply(shop_max, 300, shop_min, shop_max) == shop_max);
    CHECK(FormulaShopSellPriceApply(100, 80, 125, 1, shop_min, shop_max) == 80);
    CHECK(FormulaShopSellPriceApply(100, 80, 125, 0, shop_min, shop_max) == 125);
    CHECK(FormulaShopSellPriceApply(100, 100, 50, 0, shop_min, shop_max) == 50);

    CHECK(FormulaEncounterThresholdApply(100, 100) == 100);
    CHECK(FormulaEncounterThresholdApply(100, 200) == 50);
    CHECK(FormulaEncounterThresholdApply(100, 50) == 200);
    CHECK(FormulaEncounterThresholdApply(0, 100) == 0);
    CHECK(FormulaEncounterThresholdApply(100, 0) == INT_MAX);
    CHECK(FormulaEncounterThresholdApply(100, 1000) == 10);

    CHECK(FormulaRewardScaleApply(100, 5, reward_cap) == 500);
    CHECK(FormulaRewardScaleApply(100, 1, reward_cap) == 100);
    CHECK(FormulaRewardScaleApply(0, 5, reward_cap) == 0);
    CHECK(FormulaRewardScaleApply(100, 100, 1000) == 1000);
    CHECK(ChanceScaleApply(100, 2, byte_chance_ceiling) == 200);
    CHECK(ChanceScaleApply(200, 2, byte_chance_ceiling) == byte_chance_ceiling);
    CHECK(ChanceScaleApply(50, 1, byte_chance_ceiling) == 50);
    CHECK(ChanceScaleApply(0, 2, byte_chance_ceiling) == 0);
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
    const int retail_levels = retail.progression.max_level;
    const int32_t stat_cap = FormulaLimitDefault(FORMULA_LIMIT_STAT);
    CHECK(retail_levels == FormulaLimitDefault(FORMULA_LIMIT_LEVEL));

    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, retail_levels, &retail) == 0U);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, retail_levels, &retail).hp == 0);

    uint32_t retail_total = 0U;
    for (int row = 1; row < retail_levels; ++row)
    {
        retail_total += (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp;
    }
    CHECK(ProgressionTotalExpForLevel(CHAR_INDEX_RYU, retail_levels, &retail) == retail_total);
    CHECK(ProgressionTotalExpForLevel(CHAR_INDEX_RYU, 1, &retail) == 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, retail_levels, &retail) == 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, 0, &retail) == 0U);

    ResetAllSaveState();
    for (int level = 1; level <= retail_levels; ++level)
    {
        CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, level) == 1);
        const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
        CHECK(ryu->level == (u8)level);
        CHECK(ryu->exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, level, &retail));
        if (level < retail_levels)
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
    CHECK(ProgressionLevelForExp(CHAR_INDEX_RYU, UINT32_MAX, &retail) == retail_levels);

    CHECK(ProgressionApplyStatCap(stat_cap, &retail, PROGRESSION_STAT_POWER) == stat_cap);
    CHECK(ProgressionApplyStatCap(stat_cap + 2000, &retail, PROGRESSION_STAT_POWER) == stat_cap);
    CHECK(ProgressionApplyStatCap(stat_cap + 2000, &retail, PROGRESSION_STAT_HP) ==
          FormulaLimitDefault(FORMULA_LIMIT_HP));

    FormulaProfile extended;
    FormulaProfileLoadPreset(&extended, FORMULA_PRESET_EXTENDED);
    CHECK(extended.progression.max_level == kExtendedMaxLevel);
    CHECK(extended.progression.exp_ceiling == kExtendedExpCeiling);
    CHECK(extended.progression.stat_hard_cap == kExtendedStatCap);
    CHECK(extended.progression.hp_cap == kExtendedHpCap);
    CHECK(extended.progression.ap_cap == kExtendedApCap);
    const uint32_t ext_base = extended.progression.extended_exp_base;
    const uint32_t ext_step = extended.progression.extended_exp_step;
    CHECK(ext_base == UINT16_MAX);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, retail_levels, &extended) == ext_base + ext_step);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, retail_levels + 1, &extended) ==
          ext_base + ext_step * 2U);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, kExtendedMaxLevel, &extended) == 0U);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, retail_levels - 30, &extended).ability == 0);
    CHECK(ProgressionRowGains(CHAR_INDEX_RYU, kExtendedMaxLevel - 1, &extended).ability == 0);

    int tail[6] = {0};
    const int tail_last = retail_levels - 1;
    for (int row = tail_last - kProgressionTailWindow + 1; row <= tail_last; ++row)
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
    for (int row = retail_levels; row < retail_levels + kProgressionTailWindow; ++row)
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
    const uint32_t extended_total =
        ProgressionTotalExpForLevel(CHAR_INDEX_RYU, kExtendedMaxLevel, &extended);
    CHECK(extended_total > retail_total);
    CHECK(extended_total < extended.progression.exp_ceiling);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, kExtendedMaxLevel, &extended) == 0U);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, kExtendedMaxLevel - 1, &extended) > 0U);

    const int probe_levels[] = {2,
                                kProbeMidLevel,
                                retail_levels,
                                retail_levels + 1,
                                kExtendedMaxLevel - 30,
                                kExtendedMaxLevel};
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

    const int ext_soft = extended.progression.stat_soft_cap;
    CHECK(ProgressionApplyStatCap(ext_soft, &extended, PROGRESSION_STAT_POWER) == ext_soft);
    CHECK(ProgressionApplyStatCap(ext_soft + 1000, &extended, PROGRESSION_STAT_POWER) ==
          ext_soft + 1000 * extended.progression.post_cap_efficiency_pct / 100);
    CHECK(ProgressionApplyStatCap(ext_soft + 10000, &extended, PROGRESSION_STAT_POWER) ==
          extended.progression.stat_hard_cap);
    CHECK(ProgressionApplyStatCap(ext_soft + 10000, &extended, PROGRESSION_STAT_HP) ==
          extended.progression.hp_cap);

    FormulaProfile unbounded;
    FormulaProfileLoadPreset(&unbounded, FORMULA_PRESET_UNBOUNDED);
    CHECK(unbounded.progression.max_level == UINT8_MAX);
    CHECK(unbounded.progression.stat_hard_cap == kUnboundedStatCap);
    CHECK(unbounded.progression.hp_cap == kUnboundedHpCap);
    CHECK(unbounded.progression.ap_cap == kUnboundedApCap);
    const int unbounded_soft = unbounded.progression.stat_soft_cap;
    CHECK(ProgressionApplyStatCap(unbounded_soft + 1000, &unbounded, PROGRESSION_STAT_POWER) ==
          unbounded_soft + 1000 * unbounded.progression.post_cap_efficiency_pct / 100);
    CHECK(ProgressionApplyStatCap(unbounded_soft + 100000, &unbounded, PROGRESSION_STAT_POWER) ==
          unbounded.progression.stat_hard_cap);
    CHECK(ProgressionApplyStatCap(unbounded_soft + 100000, &unbounded, PROGRESSION_STAT_HP) ==
          unbounded.progression.hp_cap);
    CHECK(ProgressionApplyStatCap(unbounded_soft + 100000, &unbounded, PROGRESSION_STAT_AP) ==
          unbounded.progression.ap_cap);
    const uint32_t unbounded_total =
        ProgressionTotalExpForLevel(CHAR_INDEX_RYU, unbounded.progression.max_level, &unbounded);
    CHECK(unbounded_total < unbounded.progression.exp_ceiling);
    CHECK(ProgressionRowExp(CHAR_INDEX_RYU, unbounded.progression.max_level - 1, &unbounded) > 0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, unbounded.progression.max_level - 1, &unbounded) >
          0U);
    CHECK(ProgressionNextLevelExp(CHAR_INDEX_RYU, unbounded.progression.max_level, &unbounded) ==
          0U);
    return true;
}

static bool CheckPartyEditorProfileIntegration(void)
{
    ResetAllSaveState();
    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    const int retail_levels = retail.progression.max_level;
    CHECK(PartyEditorSetFormulaProfile(&retail) == 1);
    CHECK(PartyEditorLevelCap() == retail_levels);
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, retail_levels) == 1);
    const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    const Stats retail_max = ryu->base;
    const uint32_t retail_max_exp = ryu->exp;
    CHECK(retail_max_exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, retail_levels, &retail));
    CHECK(Bof3PartyEditorNextLevelExp(CHAR_INDEX_RYU) == 0U);

    FormulaProfile extended;
    FormulaProfileLoadPreset(&extended, FORMULA_PRESET_EXTENDED);
    CHECK(PartyEditorSetFormulaProfile(&extended) == 1);
    CHECK(PartyEditorLevelCap() == extended.progression.max_level);
    FormulaProfile loaded;
    CHECK(PartyEditorGetFormulaProfile(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);

    const int extended_probe = extended.progression.max_level - 30;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, extended_probe) == 1);
    CHECK(ryu->level == (u8)extended_probe);
    CHECK(ryu->exp == ProgressionTotalExpForLevel(CHAR_INDEX_RYU, extended_probe, &extended));
    CHECK(ryu->exp > retail_max_exp);
    CHECK(ryu->base.max_hp >= retail_max.max_hp);
    CHECK(ryu->base.max_ap >= retail_max.max_ap);
    CHECK(ryu->base.power >= retail_max.power);
    CHECK(ryu->base.defense >= retail_max.defense);
    CHECK(ryu->base.agility >= retail_max.agility);
    CHECK(ryu->base.intelligence >= retail_max.intelligence);
    CHECK(ryu->base.max_hp <= extended.progression.hp_cap);
    CHECK(ryu->base.power <= extended.progression.stat_hard_cap);

    const int clamp_target = extended.progression.max_level + 100;
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, clamp_target) == 1);
    CHECK(ryu->level == (u8)extended.progression.max_level);
    CHECK(ryu->exp ==
          ProgressionTotalExpForLevel(CHAR_INDEX_RYU, extended.progression.max_level, &extended));
    CHECK(ryu->base.max_hp <= extended.progression.hp_cap);

    const int32_t over_cap = extended.progression.stat_hard_cap + 5000;
    Bof3PartyEditorEdit edit = {
        .base_hp = over_cap,
        .base_ap = over_cap,
        .base_power = over_cap,
        .base_defense = over_cap,
        .base_agility = over_cap,
        .base_intelligence = over_cap,
        .master_id = -1,
        .master_level = 0,
    };
    CHECK(Bof3PartyEditorWrite(CHAR_INDEX_RYU, &edit) == 1);
    CHECK(ryu->base.max_hp == extended.progression.hp_cap &&
          ryu->base.max_ap == extended.progression.ap_cap);
    CHECK(ryu->base.power == extended.progression.stat_hard_cap &&
          ryu->base.defense == extended.progression.stat_hard_cap);
    CHECK(ryu->base.agility == extended.progression.stat_hard_cap &&
          ryu->base.intelligence == extended.progression.stat_hard_cap);

    FormulaProfile invalid;
    FormulaProfileLoadPreset(&invalid, FORMULA_PRESET_RETAIL);
    invalid.version = 0;
    CHECK(FormulaProfileValidate(&invalid) == 0);
    CHECK(PartyEditorSetFormulaProfile(&invalid) == 0);
    CHECK(PartyEditorGetFormulaProfile(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);
    CHECK(PartyEditorLevelCap() == extended.progression.max_level);

    CHECK(PartyEditorSetFormulaProfile(0) == 1);
    CHECK(PartyEditorLevelCap() == retail_levels);
    CHECK(Bof3PartyEditorSetLevel(CHAR_INDEX_RYU, extended.progression.max_level + 1) == 1);
    CHECK(ryu->level == (u8)retail_levels);
    CHECK(ryu->exp == retail_max_exp);
    CHECK(ryu->base.max_hp == retail_max.max_hp);
    CHECK(ryu->base.max_ap == retail_max.max_ap);
    CHECK(ryu->base.power == retail_max.power);
    CHECK(ryu->base.defense == retail_max.defense);
    CHECK(ryu->base.agility == retail_max.agility);
    CHECK(ryu->base.intelligence == retail_max.intelligence);
    CHECK(PartyEditorGetFormulaProfile(0) == 0);
    return true;
}

static bool CheckCanonicalValuesAndHooks(void)
{
    const FormulaCanonicalCounts* counts = FormulaCanonicalCountsGet();
    CHECK(counts != 0);
    CHECK(counts->growth_character_count == LEVEL_GROWTH_CHARACTER_COUNT);
    CHECK(counts->growth_level_count == LEVEL_GROWTH_LEVEL_COUNT);
    CHECK(counts->ability_count == ABILITY_COUNT);
    CHECK(counts->character_ability_count == CHARACTER_ABILITY_COUNT);
    CHECK(counts->character_count == CHAR_INDEX_COUNT);
    CHECK(counts->item_stack_max == ITEM_STACK_MAX);
    CHECK(FormulaCanonicalAbilityCount() == ABILITY_COUNT);
    CHECK(FormulaCanonicalLevelGrowthRowSize() == (int)sizeof(LevelGrowth));
    CHECK(FormulaLevelGrowthTable() == (const void*)&g_LevelGrowth[0][0]);

    static const char* const keys[FORMULA_LIMIT_COUNT] = {
        "hp", "ap", "stat", "level", "damage", "zenny", "exp", "stack",
    };
    for (int i = 0; i < FORMULA_LIMIT_COUNT; ++i)
    {
        CHECK(FormulaLimitKey((FormulaLimit)i) != 0);
        CHECK(strcmp(FormulaLimitKey((FormulaLimit)i), keys[i]) == 0);
        CHECK(FormulaLimitDefault((FormulaLimit)i) > 0);
    }
    CHECK(FormulaLimitKey(FORMULA_LIMIT_COUNT) == 0);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_COUNT) == 0);
    CHECK(FormulaLimitHook(FORMULA_LIMIT_COUNT) == 0);
    FormulaLimitDefaultsGet(0);
    FormulaLimitHooksGet(0);

    FormulaProfile retail;
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_LEVEL) == counts->growth_level_count);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_STACK) == counts->item_stack_max);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_HP) == retail.progression.hp_cap);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_AP) == retail.progression.ap_cap);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_STAT) == retail.progression.stat_hard_cap);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_EXP) == (int32_t)retail.progression.exp_ceiling);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_ZENNY) == retail.economy.shop_max_price);

    FormulaLimitValues defaults;
    FormulaLimitValues hooks;
    memset(&defaults, 0xA5, sizeof(defaults));
    memset(&hooks, 0xA5, sizeof(hooks));
    FormulaLimitDefaultsGet(&defaults);
    FormulaLimitHooksGet(&hooks);
    for (int i = 0; i < FORMULA_LIMIT_COUNT; ++i)
    {
        CHECK(defaults.values[i] == FormulaLimitDefault((FormulaLimit)i));
        CHECK(hooks.values[i] == defaults.values[i]);
    }

    const int overridden_hp = defaults.values[FORMULA_LIMIT_HP] + 235;
    CHECK(FormulaTestSetHookCap("hp", overridden_hp) == 1);
    CHECK(FormulaLimitHook(FORMULA_LIMIT_HP) == overridden_hp);
    CHECK(FormulaLimitDefault(FORMULA_LIMIT_HP) == defaults.values[FORMULA_LIMIT_HP]);
    CHECK(FormulaLimitHook(FORMULA_LIMIT_AP) == defaults.values[FORMULA_LIMIT_AP]);
    FormulaLimitHooksGet(&hooks);
    CHECK(hooks.values[FORMULA_LIMIT_HP] == overridden_hp);
    CHECK(hooks.values[FORMULA_LIMIT_AP] == defaults.values[FORMULA_LIMIT_AP]);
    CHECK(FormulaTestClearHookCap("hp") == 1);
    CHECK(FormulaLimitHook(FORMULA_LIMIT_HP) == defaults.values[FORMULA_LIMIT_HP]);
    CHECK(FormulaTestSetHookCap(0, 1) == 0);
    CHECK(FormulaTestClearHookCap(0) == 0);
    return true;
}

static bool CheckAbilityManifest(void)
{
    CHECK(AbilityScalingValidate() == 1);
    const int count = AbilityScalingCount();
    const FormulaCanonicalCounts* counts = FormulaCanonicalCountsGet();
    CHECK(count == counts->ability_count);
    CHECK(count == ABILITY_COUNT);
    CHECK(AbilityScalingSpecFor(0) == 0);
    CHECK(AbilityScalingSpecFor(count) == 0);
    CHECK(AbilityScalingCategoryFor(0) == -1);
    CHECK(AbilityScalingCategoryFor(count) == -1);
    for (int id = 1; id < count; ++id)
    {
        const AbilityScalingSpec* spec = AbilityScalingSpecFor(id);
        CHECK(spec != 0);
        CHECK(spec->category < ABILITY_CAT_COUNT);
        CHECK(spec->flags != ABILITY_FLAG_NONE);
        CHECK(spec->primary_stat < SCALING_STAT_COUNT);
        CHECK(spec->secondary_stat < SCALING_STAT_COUNT);
        CHECK(AbilityScalingCategoryFor(id) == (int)spec->category);
        FormulaCanonicalAbility canonical;
        CHECK(FormulaCanonicalAbilityInfo(id, &canonical) == 1);
    }

    const AbilityScalingSpec* heal = AbilityScalingSpecFor(ABILITY_HEAL);
    CHECK(heal != 0 && heal->category == ABILITY_CAT_HEAL);
    CHECK((heal->flags & ABILITY_FLAG_HEAL) != 0U);
    CHECK(heal->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(heal->secondary_stat == SCALING_STAT_MAX_HP);

    const AbilityScalingSpec* flare = AbilityScalingSpecFor(ABILITY_FLARE);
    CHECK(flare != 0 && flare->category == ABILITY_CAT_ATTACK);
    CHECK(flare->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(flare->secondary_stat == SCALING_STAT_LEVEL);
    CHECK(AbilityScalingSpecFor(ABILITY_FIRE_WHIP) != 0 &&
          AbilityScalingSpecFor(ABILITY_FIRE_WHIP)->category == ABILITY_CAT_ATTACK);
    CHECK(AbilityScalingSpecFor(ABILITY_FLARE_SKILL) != 0 &&
          AbilityScalingSpecFor(ABILITY_FLARE_SKILL)->category == ABILITY_CAT_ATTACK);

    const AbilityScalingSpec* mind_sword = AbilityScalingSpecFor(ABILITY_MIND_SWORD);
    CHECK(mind_sword != 0 && mind_sword->category == ABILITY_CAT_HYBRID_PHYSICAL);
    CHECK(mind_sword->primary_stat == SCALING_STAT_INTELLIGENCE);
    CHECK(mind_sword->secondary_stat == SCALING_STAT_POWER);
    CHECK((mind_sword->flags & ABILITY_FLAG_DAMAGE) != 0U);
    const AbilityScalingSpec* snap = AbilityScalingSpecFor(ABILITY_SNAP);
    CHECK(snap != 0 && snap->category == ABILITY_CAT_HYBRID_PHYSICAL);
    CHECK((snap->flags & ABILITY_FLAG_PHYSICAL) != 0U);

    CHECK(AbilityScalingSpecFor(ABILITY_KYRIE) != 0 &&
          AbilityScalingSpecFor(ABILITY_KYRIE)->category == ABILITY_CAT_INSTANT_DEATH);
    CHECK(AbilityScalingSpecFor(ABILITY_DEATH) != 0 &&
          AbilityScalingSpecFor(ABILITY_DEATH)->category == ABILITY_CAT_INSTANT_DEATH);
    CHECK(AbilityScalingSpecFor(ABILITY_LEECH_POWER) != 0 &&
          AbilityScalingSpecFor(ABILITY_LEECH_POWER)->category == ABILITY_CAT_DRAIN_AP);
    CHECK(AbilityScalingSpecFor(ABILITY_DRAIN) != 0 &&
          AbilityScalingSpecFor(ABILITY_DRAIN)->category == ABILITY_CAT_DRAIN_HP);
    CHECK(AbilityScalingSpecFor(ABILITY_DRAIN_SKILL) != 0 &&
          AbilityScalingSpecFor(ABILITY_DRAIN_SKILL)->category == ABILITY_CAT_DRAIN_HP);
    CHECK(AbilityScalingSpecFor(ABILITY_FIREBREATH) != 0 &&
          AbilityScalingSpecFor(ABILITY_FIREBREATH)->category == ABILITY_CAT_BREATH);
    CHECK(AbilityScalingSpecFor(ABILITY_WHELP_BREATH) != 0 &&
          AbilityScalingSpecFor(ABILITY_WHELP_BREATH)->category == ABILITY_CAT_BREATH);
    CHECK((AbilityScalingSpecFor(ABILITY_WHELP_BREATH)->flags & ABILITY_FLAG_DRAGON_GENE) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_AURA_BREATH) != 0 &&
          AbilityScalingSpecFor(ABILITY_AURA_BREATH)->category == ABILITY_CAT_BREATH);
    CHECK(AbilityScalingSpecFor(ABILITY_COMBUSTION) != 0 &&
          AbilityScalingSpecFor(ABILITY_COMBUSTION)->category == ABILITY_CAT_DRAGON);
    CHECK(AbilityScalingSpecFor(ABILITY_PARALYZER) != 0 &&
          AbilityScalingSpecFor(ABILITY_PARALYZER)->category == ABILITY_CAT_STATUS);
    CHECK((AbilityScalingSpecFor(ABILITY_PARALYZER)->flags & ABILITY_FLAG_PHYSICAL) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_SNOOZE) != 0 &&
          AbilityScalingSpecFor(ABILITY_SNOOZE)->category == ABILITY_CAT_STATUS);
    CHECK((AbilityScalingSpecFor(ABILITY_SNOOZE)->flags & ABILITY_FLAG_HEAL) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_TIMED_BLOW) != 0 &&
          AbilityScalingSpecFor(ABILITY_TIMED_BLOW)->category == ABILITY_CAT_PERCENT_HP);
    CHECK((AbilityScalingSpecFor(ABILITY_TIMED_BLOW)->flags & ABILITY_FLAG_PHYSICAL) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_TRANSFER) != 0 &&
          AbilityScalingSpecFor(ABILITY_TRANSFER)->category == ABILITY_CAT_HEAL);
    CHECK(AbilityScalingSpecFor(ABILITY_CURE) != 0 &&
          AbilityScalingSpecFor(ABILITY_CURE)->category == ABILITY_CAT_HEAL);
    CHECK((AbilityScalingSpecFor(ABILITY_CURE)->flags & ABILITY_FLAG_CLEANSE) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_CHARM) != 0 &&
          AbilityScalingSpecFor(ABILITY_CHARM)->category == ABILITY_CAT_UTILITY);
    CHECK(AbilityScalingSpecFor(ABILITY_STEAL) != 0 &&
          AbilityScalingSpecFor(ABILITY_STEAL)->category == ABILITY_CAT_UTILITY);
    CHECK((AbilityScalingSpecFor(ABILITY_STEAL)->flags & ABILITY_FLAG_STEAL) != 0U);
    CHECK(AbilityScalingSpecFor(ABILITY_DOUSE) != 0 &&
          AbilityScalingSpecFor(ABILITY_DOUSE)->category == ABILITY_CAT_UTILITY);
    CHECK(AbilityScalingSpecFor(ABILITY_PURIFY_SKILL) != 0 &&
          AbilityScalingSpecFor(ABILITY_PURIFY_SKILL)->category == ABILITY_CAT_CLEANSE);
    return true;
}

int main(void)
{
    return CheckPresets() && CheckCanonicalValuesAndHooks() && CheckMagicScaling() &&
                   CheckFieldRegen() && CheckChanceAndEconomyHelpers() && CheckProgression() &&
                   CheckPartyEditorProfileIntegration() && CheckAbilityManifest()
               ? 0
               : 1;
}
