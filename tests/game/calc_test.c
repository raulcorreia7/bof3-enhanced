#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/state.h"

#include "common/util.h"
#include "engine/party/character/character.h"
#include "formulas/calc.h"
#include "formulas/calc_abilities.h"
#include "formulas/game_canonical.h"
#include "formulas/game_limits.h"
#include "menu/save_data.h"
#include "party/party_editor.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern Character g_NewGameCharacters[CHAR_INDEX_COUNT];
extern int CalcTestSetHookCap(const char* name, int64_t value);
extern int CalcTestClearHookCap(const char* name);

/* Non-retail preset tuning assertions. */
enum
{
    kExtendedMaxLevel = 150,
    kExtendedExpCeiling = 25000000,
    kExtendedStatCap = 2999,
    kUnboundedStatCap = 32767,
    kUnboundedHpCap = 32767,
    kUnboundedApCap = 32767,
    kUnboundedExpCeiling = 2000000000U,
    kTailWindowRows = 49,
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
    const int retail_cap = GameLimitDefault(GAME_LIMIT_LEVEL);
    const int caps[] = {retail_cap, retail_cap, kExtendedMaxLevel, UINT8_MAX};
    for (int preset = 0; preset < CALC_PRESET_COUNT; ++preset)
    {
        CalcRules rules;
        memset(&rules, 0xA5, sizeof(rules));
        CalcRulesLoadPreset(&rules, (CalcPreset)preset);
        CHECK(rules.version == CALC_RULES_VERSION);
        CHECK(CalcRulesValidate(&rules) == 1);
        CHECK(rules.levels.max_level == caps[preset]);
        CHECK(CalcPresetName((CalcPreset)preset) != 0);
        CHECK(CalcPresetDescription((CalcPreset)preset)[0] != '\0');
    }
    CHECK(strcmp(CalcPresetName(CALC_PRESET_RETAIL), "retail") == 0);
    CHECK(strcmp(CalcPresetName(CALC_PRESET_UNBOUNDED), "unbounded") == 0);
    CHECK(strcmp(CalcPresetName(CALC_PRESET_COUNT), "custom") == 0);

    CalcRules zeroed;
    memset(&zeroed, 0, sizeof(zeroed));
    CHECK(CalcRulesValidate(&zeroed) == 0);
    CalcRulesNormalize(&zeroed);
    CHECK(zeroed.version == CALC_RULES_VERSION && zeroed.levels.max_level == 1);
    CHECK(zeroed.levels.past_table_exp_base == UINT16_MAX);
    CHECK(CalcRulesValidate(&zeroed) == 1);
    zeroed.levels.max_level = 0;
    CHECK(CalcRulesValidate(&zeroed) == 0);
    CalcRulesNormalize(&zeroed);
    CHECK(zeroed.levels.max_level == 1);

    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);
    const int32_t full = GameCanonicalPercentFull();
    CHECK(retail.levels.max_level == LEVEL_GROWTH_LEVEL_COUNT);
    CHECK(retail.levels.exp_ceiling == (uint32_t)GameLimitDefault(GAME_LIMIT_EXP));
    CHECK(retail.levels.hp_cap == GameLimitDefault(GAME_LIMIT_HP));
    CHECK(retail.levels.ap_cap == GameLimitDefault(GAME_LIMIT_AP));
    CHECK(retail.levels.stat_hard_cap == GameLimitDefault(GAME_LIMIT_STAT));
    CHECK(retail.economy.shop_max_price == GameLimitDefault(GAME_LIMIT_ZENNY));
    CHECK(retail.economy.ap_cost_percent == full && retail.economy.ap_cost_cap == UINT8_MAX);
    CHECK(retail.economy.shop_buy_percent == full && retail.economy.shop_sell_percent == full / 2 &&
          retail.economy.encounter_rate_percent == full);
    return true;
}

static bool CheckCanonicalValuesAndHooks(void)
{
    const GameCanonicalCounts* counts = GameCanonicalCountsGet();
    CHECK(counts != 0);
    CHECK(counts->growth_character_count == LEVEL_GROWTH_CHARACTER_COUNT);
    CHECK(counts->growth_level_count == LEVEL_GROWTH_LEVEL_COUNT);
    CHECK(counts->ability_count == ABILITY_COUNT);
    CHECK(counts->character_ability_count == CHARACTER_ABILITY_COUNT);
    CHECK(counts->character_count == CHAR_INDEX_COUNT);
    CHECK(counts->item_stack_max == ITEM_STACK_MAX);
    CHECK(GameCanonicalAbilityCount() == ABILITY_COUNT);
    CHECK(GameCanonicalLevelGrowthRowSize() == (int)sizeof(LevelGrowth));
    CHECK(GameCanonicalLevelGrowthTable() == (const void*)&g_LevelGrowth[0][0]);
    CHECK(GameCanonicalPercentFull() == PERCENT_FULL);

    static const char* const keys[GAME_LIMIT_COUNT] = {
        "hp", "ap", "stat", "level", "damage", "zenny", "exp", "stack", "enemy_level",
    };
    for (int i = 0; i < GAME_LIMIT_COUNT; ++i)
    {
        CHECK(strcmp(GameLimitKey((GameLimit)i), keys[i]) == 0);
        CHECK(GameLimitDefault((GameLimit)i) > 0);
    }
    CHECK(GameLimitKey(GAME_LIMIT_COUNT) == 0 && GameLimitDefault(GAME_LIMIT_COUNT) == 0);
    GameLimitDefaultsGet(0);
    GameLimitHooksGet(0);

    GameLimitValues defaults;
    GameLimitValues hooks;
    memset(&defaults, 0xA5, sizeof(defaults));
    memset(&hooks, 0xA5, sizeof(hooks));
    GameLimitDefaultsGet(&defaults);
    GameLimitHooksGet(&hooks);
    for (int i = 0; i < GAME_LIMIT_COUNT; ++i)
    {
        CHECK(hooks.values[i] == defaults.values[i]);
    }

    const int overridden_hp = defaults.values[GAME_LIMIT_HP] + 235;
    CHECK(CalcTestSetHookCap("hp", overridden_hp) == 1);
    CHECK(GameLimitHook(GAME_LIMIT_HP) == overridden_hp);
    CHECK(GameLimitDefault(GAME_LIMIT_HP) == defaults.values[GAME_LIMIT_HP]);
    CHECK(GameLimitHook(GAME_LIMIT_AP) == defaults.values[GAME_LIMIT_AP]);
    CHECK(CalcTestClearHookCap("hp") == 1);
    CHECK(GameLimitHook(GAME_LIMIT_HP) == defaults.values[GAME_LIMIT_HP]);
    CHECK(CalcTestSetHookCap(0, 1) == 0 && CalcTestClearHookCap(0) == 0);
    /* Wide 64-bit caps and unlocked level caps above retail 99. */
    const int64_t huge_exp = 5000000000LL;
    CHECK(CalcTestSetHookCap("exp", huge_exp) == 1);
    CHECK(GameLimitHookWide(GAME_LIMIT_EXP) == huge_exp);
    CHECK(CalcTestClearHookCap("exp") == 1);
    CHECK(CalcTestSetHookCap("level", 250) == 1);
    CHECK(GameLimitHookWide(GAME_LIMIT_LEVEL) == 250);
    CHECK(CalcTestClearHookCap("level") == 1);
    return true;
}

static bool CheckScaling(void)
{
    const int32_t full = GameCanonicalPercentFull();
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    CalcSources sources;
    memset(&sources, 0, sizeof(sources));

    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);
    const CalcScaleRule* attack = &retail.scaling[CALC_VALUE_MAGIC_ATTACK];
    CHECK(CalcScalePercent(attack, &sources) == full);
    sources.value[CALC_SOURCE_INTELLIGENCE] = 100;
    CHECK(CalcScalePercent(attack, &sources) == 2 * full);
    sources.value[CALC_SOURCE_INTELLIGENCE] = stat_cap;
    CHECK(CalcScalePercent(attack, &sources) == full + stat_cap);
    sources.value[CALC_SOURCE_INTELLIGENCE] = 100;
    CHECK(CalcApplyScaleRule(100, attack, &sources, INT_MAX) == 200);
    CHECK(CalcApplyScaleRule(100, attack, &sources, 150) == 150);
    CHECK(CalcApplyScaleRule(0, attack, &sources, 150) == 0);
    CHECK(CalcScalePercent(attack, 0) == full);
    CHECK(CalcScalePercent(&retail.scaling[CALC_VALUE_HEAL], &sources) == 200);
    CHECK(CalcScalePercent(&retail.scaling[CALC_VALUE_STATUS], &sources) == full);
    CHECK(CalcPercent(250, 40) == 100 && CalcPercent(1, 50) == 0);

    /* Every target value defaults to neutral; every numeric source can drive a term. */
    memset(&sources, 0, sizeof(sources));
    for (int value = 0; value < CALC_VALUE_COUNT; ++value)
    {
        CHECK(CalcScalePercent(&retail.scaling[value], &sources) == full);
    }
    for (int src = (int)CALC_SOURCE_NONE + 1; src < CALC_SOURCE_COUNT; ++src)
    {
        CalcScaleRule probe = retail.scaling[CALC_VALUE_STATUS];
        probe.base_percent = 0;
        probe.min_percent = 1;
        probe.max_percent = 100000;
        probe.source_soft_cap = 0;
        probe.terms[0].source = (uint8_t)src;
        probe.terms[0].per_100_source = full;
        CalcSources srcs;
        memset(&srcs, 0, sizeof(srcs));
        srcs.value[src] = 100;
        CHECK(CalcScalePercent(&probe, &srcs) == 100);
    }

    CalcRules balanced;
    CalcRulesLoadPreset(&balanced, CALC_PRESET_BALANCED);
    const CalcScaleRule* balanced_attack = &balanced.scaling[CALC_VALUE_MAGIC_ATTACK];
    memset(&sources, 0, sizeof(sources));
    sources.value[CALC_SOURCE_INTELLIGENCE] = 500;
    CHECK(CalcScaleEffectiveSource(500, balanced_attack) == 375);
    CHECK(CalcScalePercent(balanced_attack, &sources) == 522);
    sources.value[CALC_SOURCE_INTELLIGENCE] = 10000;
    CHECK(CalcScaleEffectiveSource(10000, balanced_attack) == 5125);
    CHECK(CalcScalePercent(balanced_attack, &sources) == 5747);
    sources.value[CALC_SOURCE_POWER] = 100;
    sources.value[CALC_SOURCE_AGILITY] = 100;
    sources.value[CALC_SOURCE_INTELLIGENCE] = 100;
    sources.value[CALC_SOURCE_LEVEL] = 100;
    sources.value[CALC_SOURCE_MAX_HP] = 100;
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_PHYSICAL_ATTACK], &sources) == 143);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_HYBRID_PHYSICAL], &sources) == 143);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_STATUS], &sources) == 130);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_DRAIN_HP], &sources) == 135);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_DRAIN_AP], &sources) == 125);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_PERCENT_HP], &sources) == 115);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_INSTANT_DEATH], &sources) == 125);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_BREATH], &sources) == 120);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_REVIVE], &sources) == 130);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_CRIT_CHANCE], &sources) == 125);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_REPRISAL], &sources) == 125);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_SPEED], &sources) == 135);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_WALK_SPEED], &sources) == 100);
    CHECK(balanced.scaling[CALC_VALUE_WALK_SPEED].min_percent == 50 &&
          balanced.scaling[CALC_VALUE_WALK_SPEED].max_percent == 300);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_CLEANSE], &sources) == 100);
    CHECK(CalcScalePercent(&balanced.scaling[CALC_VALUE_UTILITY], &sources) == 100);

    CalcRules extended;
    CalcRulesLoadPreset(&extended, CALC_PRESET_EXTENDED);
    memset(&sources, 0, sizeof(sources));
    sources.value[CALC_SOURCE_INTELLIGENCE] = 100;
    sources.value[CALC_SOURCE_LEVEL] = 100;
    sources.value[CALC_SOURCE_POWER] = 100;
    sources.value[CALC_SOURCE_AGILITY] = 100;
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_MAGIC_ATTACK], &sources) == 220);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_PHYSICAL_ATTACK], &sources) == 147);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_STATUS], &sources) == 140);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_DRAIN_HP], &sources) == 160);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_BREATH], &sources) == 115);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_HYBRID_PHYSICAL], &sources) == 115);
    CHECK(CalcScalePercent(&extended.scaling[CALC_VALUE_CLEANSE], &sources) == 100);

    CalcRules unbounded;
    CalcRulesLoadPreset(&unbounded, CALC_PRESET_UNBOUNDED);
    memset(&sources, 0, sizeof(sources));
    sources.value[CALC_SOURCE_INTELLIGENCE] = 100;
    sources.value[CALC_SOURCE_LEVEL] = UINT8_MAX;
    sources.value[CALC_SOURCE_AGILITY] = 100;
    sources.value[CALC_SOURCE_POWER] = 100;
    CHECK(CalcScalePercent(&unbounded.scaling[CALC_VALUE_MAGIC_ATTACK], &sources) == 245);
    CHECK(CalcScalePercent(&unbounded.scaling[CALC_VALUE_PHYSICAL_ATTACK], &sources) == 155);
    CHECK(CalcScalePercent(&unbounded.scaling[CALC_VALUE_HYBRID_PHYSICAL], &sources) == 132);
    sources.value[CALC_SOURCE_INTELLIGENCE] = 1000;
    sources.value[CALC_SOURCE_LEVEL] = 200;
    CHECK(CalcScalePercent(&unbounded.scaling[CALC_VALUE_STATUS], &sources) == 619);
    sources.value[CALC_SOURCE_INTELLIGENCE] = 2000;
    sources.value[CALC_SOURCE_LEVEL] = 0;
    CHECK(CalcScaleEffectiveSource(2000, &unbounded.scaling[CALC_VALUE_MAGIC_ATTACK]) == 1499);
    CHECK(CalcScalePercent(&unbounded.scaling[CALC_VALUE_MAGIC_ATTACK], &sources) == 1758);

    CalcScaleRule disabled = *attack;
    disabled.enabled = 0;
    CHECK(CalcScalePercent(&disabled, &sources) == full);
    CalcScaleRule clamped = *attack;
    clamped.base_percent = 0;
    memset(clamped.terms, 0, sizeof(clamped.terms));
    clamped.min_percent = 50;
    clamped.max_percent = 80;
    CHECK(CalcScalePercent(&clamped, &sources) == 50);
    clamped.base_percent = 300;
    CHECK(CalcScalePercent(&clamped, &sources) == 80);
    return true;
}

static bool CheckFieldRegen(void)
{
    CalcRules balanced;
    CalcRulesLoadPreset(&balanced, CALC_PRESET_BALANCED);
    CalcRegenState state = {0};
    CalcRegenInput input = {0};
    CalcRegenDelta delta;
    const CalcOps* ops = CalcDefaultOps();

    input.steps = 9;
    input.current_hp = 100;
    input.max_hp = 500;
    input.current_ap = 50;
    input.max_ap = 300;
    CalcAdvanceFieldRegen(ops, &balanced, &state, &input, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);
    CHECK(state.hp_steps == 9U && state.ap_steps == 9U);
    input.steps = 1;
    CalcAdvanceFieldRegen(ops, &balanced, &state, &input, &delta);
    CHECK(delta.hp_delta == 5 && delta.ap_delta == 0 && delta.hp_ticks == 1);
    input.steps = 10;
    CalcAdvanceFieldRegen(ops, &balanced, &state, &input, &delta);
    CHECK(delta.hp_delta == 5 && delta.ap_delta == 1);
    CHECK(state.hp_steps == 0U && state.ap_steps == 0U);
    input.steps = 20;
    input.current_hp = 500;
    input.current_ap = 300;
    CalcAdvanceFieldRegen(ops, &balanced, &state, &input, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);
    input.current_hp = 0;
    input.current_ap = 0;
    CalcAdvanceFieldRegen(ops, &balanced, &state, &input, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 1);

    CalcRules unbounded;
    CalcRulesLoadPreset(&unbounded, CALC_PRESET_UNBOUNDED);
    CHECK(unbounded.regen.hp.enabled == 1 && unbounded.regen.ap.enabled == 1);
    CHECK(unbounded.regen.hp.interval_steps < unbounded.regen.ap.interval_steps);
    memset(&state, 0, sizeof(state));
    input.steps = 10;
    input.current_hp = 500;
    input.max_hp = 1000;
    input.current_ap = 500;
    input.max_ap = 1000;
    CalcAdvanceFieldRegen(ops, &unbounded, &state, &input, &delta);
    CHECK(delta.hp_delta == 100 && delta.ap_delta == 20);
    CalcAdvanceFieldRegen(ops, &balanced, 0, &input, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);

    // Negative regen rate drains non-lethally (HP stops at 1, AP stops at 0).
    CalcRules drain = balanced;
    drain.regen.hp.rate_basis_points = -drain.regen.hp.rate_basis_points;
    drain.regen.ap.rate_basis_points = -drain.regen.ap.rate_basis_points;
    CHECK(CalcRulesValidate(&drain) == 1);
    memset(&state, 0, sizeof(state));
    input.steps = 10;
    input.current_hp = 3;
    input.max_hp = 500;
    input.current_ap = 2;
    input.max_ap = 300;
    CalcAdvanceFieldRegen(ops, &drain, &state, &input, &delta);
    CHECK(delta.hp_delta == -2 && delta.ap_delta == 0);
    input.steps = 10;
    CalcAdvanceFieldRegen(ops, &drain, &state, &input, &delta);
    CHECK(delta.hp_delta == -2 && delta.ap_delta == -1);
    input.current_hp = 1;
    input.current_ap = 0;
    input.steps = 20;
    CalcAdvanceFieldRegen(ops, &drain, &state, &input, &delta);
    CHECK(delta.hp_delta == 0 && delta.ap_delta == 0);
    return true;
}

static bool CheckChanceAndEconomy(void)
{
    const CalcOps* ops = CalcDefaultOps();
    const int32_t byte_ceiling = UINT8_MAX;
    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);

    CalcChanceInput chance = {0};
    chance.kind = CALC_CHANCE_PITY;
    chance.ceiling = byte_ceiling;
    chance.step = 10;
    chance.max_misses = 5;
    chance.base = 20;
    chance.misses = 2;
    CHECK(CalcChance(ops, &retail, &chance) == 40);
    chance.misses = 5;
    CHECK(CalcChance(ops, &retail, &chance) == byte_ceiling);
    chance.misses = 2;
    chance.base = byte_ceiling + 45;
    CHECK(CalcChance(ops, &retail, &chance) == byte_ceiling);
    chance.base = 20;
    chance.max_misses = 0;
    CHECK(CalcChance(ops, &retail, &chance) == 20);

    CalcRules balanced;
    CalcRulesLoadPreset(&balanced, CALC_PRESET_BALANCED);
    chance.step = 0;
    chance.max_misses = 0;
    CHECK(CalcChance(ops, &balanced, &chance) == 28);

    chance.kind = CALC_CHANCE_LEARN;
    chance.base = 64;
    chance.step = 1;
    chance.max_shift = 4;
    chance.attempts = 0;
    CHECK(CalcChance(ops, &retail, &chance) == 64);
    chance.attempts = 3;
    CHECK(CalcChance(ops, &retail, &chance) == 8);
    chance.attempts = 99;
    chance.max_shift = 31;
    CHECK(CalcChance(ops, &retail, &chance) == 1);
    chance.base = 1;
    CHECK(CalcChance(ops, &retail, &chance) == 1);

    chance.kind = CALC_CHANCE_ESCAPE;
    chance.base = 20;
    chance.ceiling = 64;
    chance.double_chance = 1;
    CHECK(CalcChance(ops, &retail, &chance) == 40);
    chance.base = 40;
    CHECK(CalcChance(ops, &retail, &chance) == 64);
    chance.base = 0;
    CHECK(CalcChance(ops, &retail, &chance) == 0);

    const int32_t shop_min = retail.economy.shop_min_price;
    const int32_t shop_max = retail.economy.shop_max_price;
    CHECK(CalcShopPrice(ops, &retail, 1, 100) == 50);
    const int32_t reward_cap = GameLimitDefault(GAME_LIMIT_ZENNY);
    CalcRules custom = retail;
    custom.economy.ap_cost_percent = 50;
    CHECK(CalcApCost(ops, &custom, 0, 10) == 5);
    CHECK(CalcApCost(ops, &custom, 0, 1) == 1);
    custom.economy.ap_cost_percent = 200;
    CHECK(CalcApCost(ops, &custom, 0, 200) == custom.economy.ap_cost_cap);
    custom.economy.dragon_ap_percent = 50;
    CHECK(CalcApCost(ops, &custom, 1, 10) == 5);

    custom.economy.shop_buy_percent = 80;
    custom.economy.shop_sell_percent = 125;
    custom.economy.enforce_no_arbitrage = 1;
    CHECK(CalcShopPrice(ops, &custom, 0, 100) == 80);
    CHECK(CalcShopPrice(ops, &custom, 0, 0) == 0);
    custom.economy.shop_buy_percent = 1;
    CHECK(CalcShopPrice(ops, &custom, 0, 1) == shop_min);
    custom.economy.shop_buy_percent = 300;
    CHECK(CalcShopPrice(ops, &custom, 0, shop_max) == shop_max);
    custom.economy.shop_buy_percent = 80;
    CHECK(CalcShopPrice(ops, &custom, 1, 100) == 80);
    custom.economy.enforce_no_arbitrage = 0;
    CHECK(CalcShopPrice(ops, &custom, 1, 100) == 125);

    custom.economy.encounter_rate_percent = 100;
    CHECK(CalcEncounterSteps(ops, &custom, 100) == 100);
    custom.economy.encounter_rate_percent = 200;
    CHECK(CalcEncounterSteps(ops, &custom, 100) == 50);
    custom.economy.encounter_rate_percent = 0;
    CHECK(CalcEncounterSteps(ops, &custom, 100) == INT_MAX);
    custom.economy.encounter_rate_percent = 1000;
    CHECK(CalcEncounterSteps(ops, &custom, 100) == 10);

    CHECK(CalcScaleReward(ops, 100, 5, reward_cap) == 500);
    CHECK(CalcScaleReward(ops, 100, 100, 1000) == 1000);
    CHECK(CalcScaleChance(ops, 100, 2, byte_ceiling) == 200);
    CHECK(CalcScaleChance(ops, 200, 2, byte_ceiling) == byte_ceiling);
    return true;
}

static bool CheckLevelProgress(void)
{
    ResetAllSaveState();
    const CalcOps* ops = CalcDefaultOps();
    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);

    CHECK(CalcLevelUpExp(ops, &retail, CHAR_INDEX_RYU, 0) == 0U);
    for (int row = 1; row < LEVEL_GROWTH_LEVEL_COUNT; ++row)
    {
        CHECK(CalcLevelUpExp(ops, &retail, CHAR_INDEX_RYU, row) ==
              (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp);
        CalcLevelGains gains;
        CalcLevelUpGains(ops, &retail, CHAR_INDEX_RYU, row, &gains);
        const LevelGrowth* raw = &g_LevelGrowth[CHAR_INDEX_RYU][row];
        CHECK(gains.hp == raw->hp && gains.ap == raw->ap);
        CHECK(gains.power == (int)(raw->power_defense >> 4));
        CHECK(gains.defense == (int)(raw->power_defense & 0xFU));
        CHECK(gains.agility == (int)(raw->agility_intelligence >> 4));
        CHECK(gains.intelligence == (int)(raw->agility_intelligence & 0xFU));
        CHECK(gains.ability == raw->ability && gains.extra_ability == raw->extra_ability);
    }
    const int retail_levels = retail.levels.max_level;
    CHECK(retail_levels == GameLimitDefault(GAME_LIMIT_LEVEL));
    CHECK(CalcLevelUpExp(ops, &retail, CHAR_INDEX_RYU, retail_levels) == 0U);

    uint32_t retail_total = 0U;
    for (int row = 1; row < retail_levels; ++row)
    {
        retail_total += (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp;
    }
    CHECK(CalcTotalExpForLevel(ops, &retail, CHAR_INDEX_RYU, retail_levels) == retail_total);
    CHECK(CalcNextLevelExp(ops, &retail, CHAR_INDEX_RYU, retail_levels) == 0U);

    ResetAllSaveState();
    const int retail_probes[] = {1, 2, kProbeMidLevel, retail_levels};
    for (unsigned i = 0; i < sizeof(retail_probes) / sizeof(retail_probes[0]); ++i)
    {
        const int level = retail_probes[i];
        CHECK(PartyEditorSetLevel(CHAR_INDEX_RYU, level) == 1);
        const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
        CHECK(ryu->level == (u8)level);
        CHECK(ryu->exp == CalcTotalExpForLevel(ops, &retail, CHAR_INDEX_RYU, level));
        if (level < retail_levels)
        {
            uint32_t expected_next = 0U;
            for (int row = 1; row <= level; ++row)
            {
                expected_next += (uint32_t)g_LevelGrowth[CHAR_INDEX_RYU][row].exp;
            }
            CHECK(CalcNextLevelExp(ops, &retail, CHAR_INDEX_RYU, level) == expected_next);
            CHECK(PartyEditorNextLevelExp(CHAR_INDEX_RYU) == expected_next);
        }
        else
        {
            CHECK(PartyEditorNextLevelExp(CHAR_INDEX_RYU) == 0U);
        }
    }

    const uint32_t next2 = CalcTotalExpForLevel(ops, &retail, CHAR_INDEX_RYU, 2);
    CHECK(CalcLevelForExp(ops, &retail, CHAR_INDEX_RYU, 0U) == 1);
    CHECK(CalcLevelForExp(ops, &retail, CHAR_INDEX_RYU, next2 - 1U) == 1);
    CHECK(CalcLevelForExp(ops, &retail, CHAR_INDEX_RYU, next2) == 2);
    CHECK(CalcLevelForExp(ops, &retail, CHAR_INDEX_RYU, UINT32_MAX) == retail_levels);
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    CHECK(CalcCapStat(ops, &retail, CALC_VALUE_POWER, stat_cap) == stat_cap);
    CHECK(CalcCapStat(ops, &retail, CALC_VALUE_POWER, stat_cap + 2000) == stat_cap);
    CHECK(CalcCapStat(ops, &retail, CALC_VALUE_MAX_HP, stat_cap + 2000) ==
          GameLimitDefault(GAME_LIMIT_HP));

    CalcRules extended;
    CalcRulesLoadPreset(&extended, CALC_PRESET_EXTENDED);
    CHECK(extended.levels.max_level == kExtendedMaxLevel);
    CHECK(extended.levels.exp_ceiling == kExtendedExpCeiling);
    CHECK(extended.levels.stat_hard_cap == kExtendedStatCap);
    const uint32_t ext_base = extended.levels.past_table_exp_base;
    const uint32_t ext_step = extended.levels.past_table_exp_step;
    CHECK(ext_base == UINT16_MAX);
    CHECK(CalcLevelUpExp(ops, &extended, CHAR_INDEX_RYU, retail_levels) == ext_base + ext_step);
    CHECK(CalcLevelUpExp(ops, &extended, CHAR_INDEX_RYU, retail_levels + 1) ==
          ext_base + ext_step * 2U);
    CHECK(CalcLevelUpExp(ops, &extended, CHAR_INDEX_RYU, kExtendedMaxLevel) == 0U);
    CalcLevelGains ext_gain;
    CalcLevelUpGains(ops, &extended, CHAR_INDEX_RYU, kExtendedMaxLevel - 1, &ext_gain);
    CHECK(ext_gain.ability == 0 && ext_gain.extra_ability == 0);

    int tail[6] = {0};
    const int tail_last = retail_levels - 1;
    for (int row = tail_last - kTailWindowRows + 1; row <= tail_last; ++row)
    {
        CalcLevelGains g;
        CalcLevelUpGains(ops, &retail, CHAR_INDEX_RYU, row, &g);
        tail[0] += g.hp;
        tail[1] += g.ap;
        tail[2] += g.power;
        tail[3] += g.defense;
        tail[4] += g.agility;
        tail[5] += g.intelligence;
    }
    int extended_tail[6] = {0};
    for (int row = retail_levels; row < retail_levels + kTailWindowRows; ++row)
    {
        CalcLevelGains g;
        CalcLevelUpGains(ops, &extended, CHAR_INDEX_RYU, row, &g);
        CHECK(g.ability == 0 && g.extra_ability == 0);
        extended_tail[0] += g.hp;
        extended_tail[1] += g.ap;
        extended_tail[2] += g.power;
        extended_tail[3] += g.defense;
        extended_tail[4] += g.agility;
        extended_tail[5] += g.intelligence;
    }
    CHECK(extended_tail[0] >= tail[0]);
    for (int i = 1; i < 6; ++i)
    {
        CHECK(extended_tail[i] == tail[i]);
    }
    const uint32_t extended_total =
        CalcTotalExpForLevel(ops, &extended, CHAR_INDEX_RYU, kExtendedMaxLevel);
    CHECK(extended_total > retail_total && extended_total < extended.levels.exp_ceiling);
    CHECK(CalcNextLevelExp(ops, &extended, CHAR_INDEX_RYU, kExtendedMaxLevel) == 0U);

    const int probe_levels[] = {2,
                                kProbeMidLevel,
                                retail_levels,
                                retail_levels + 1,
                                kExtendedMaxLevel - 30,
                                kExtendedMaxLevel};
    for (unsigned i = 0; i < sizeof(probe_levels) / sizeof(probe_levels[0]); ++i)
    {
        const int level = probe_levels[i];
        const uint32_t exp = CalcTotalExpForLevel(ops, &extended, CHAR_INDEX_RYU, level);
        CHECK(CalcLevelForExp(ops, &extended, CHAR_INDEX_RYU, exp) == level);
        if (level > 2)
        {
            CHECK(CalcLevelForExp(ops, &extended, CHAR_INDEX_RYU, exp - 1U) == level - 1);
        }
    }

    const int ext_soft = extended.levels.stat_soft_cap;
    CHECK(CalcCapStat(ops, &extended, CALC_VALUE_POWER, ext_soft + 1000) ==
          ext_soft + 1000 * extended.levels.post_cap_efficiency_pct / 100);
    CHECK(CalcCapStat(ops, &extended, CALC_VALUE_POWER, ext_soft + 10000) ==
          extended.levels.stat_hard_cap);
    CHECK(CalcCapStat(ops, &extended, CALC_VALUE_MAX_HP, ext_soft + 10000) ==
          extended.levels.hp_cap);

    CalcRules unbounded;
    CalcRulesLoadPreset(&unbounded, CALC_PRESET_UNBOUNDED);
    CHECK(unbounded.levels.max_level == UINT8_MAX);
    CHECK(unbounded.levels.exp_ceiling == kUnboundedExpCeiling);
    CHECK(unbounded.levels.stat_hard_cap == kUnboundedStatCap);
    CHECK(unbounded.levels.hp_cap == kUnboundedHpCap && unbounded.levels.ap_cap == kUnboundedApCap);
    const int unbounded_soft = unbounded.levels.stat_soft_cap;
    CHECK(CalcCapStat(ops, &unbounded, CALC_VALUE_POWER, unbounded_soft + 100000) ==
          unbounded.levels.stat_hard_cap);
    const uint32_t unbounded_total =
        CalcTotalExpForLevel(ops, &unbounded, CHAR_INDEX_RYU, unbounded.levels.max_level);
    CHECK(unbounded_total < unbounded.levels.exp_ceiling);
    CHECK(CalcNextLevelExp(ops, &unbounded, CHAR_INDEX_RYU, unbounded.levels.max_level) == 0U);
    return true;
}

static bool CheckPartyEditorIntegration(void)
{
    ResetAllSaveState();
    const CalcOps* ops = CalcDefaultOps();
    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);
    const int retail_levels = retail.levels.max_level;
    CHECK(PartyEditorSetCalcRules(&retail) == 1);
    CHECK(PartyEditorLevelCap() == retail_levels);
    CHECK(PartyEditorSetLevel(CHAR_INDEX_RYU, retail_levels) == 1);
    const Character* ryu = &g_SaveData.characters[CHAR_INDEX_RYU];
    const Stats retail_max = ryu->base;
    const uint32_t retail_max_exp = ryu->exp;
    CHECK(retail_max_exp == CalcTotalExpForLevel(ops, &retail, CHAR_INDEX_RYU, retail_levels));
    CHECK(PartyEditorNextLevelExp(CHAR_INDEX_RYU) == 0U);

    CalcRules extended;
    CalcRulesLoadPreset(&extended, CALC_PRESET_EXTENDED);
    CHECK(PartyEditorSetCalcRules(&extended) == 1);
    CalcRules loaded;
    CHECK(PartyEditorGetCalcRules(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);

    const int extended_probe = extended.levels.max_level - 30;
    CHECK(PartyEditorSetLevel(CHAR_INDEX_RYU, extended_probe) == 1);
    CHECK(ryu->level == (u8)extended_probe);
    CHECK(ryu->exp == CalcTotalExpForLevel(ops, &extended, CHAR_INDEX_RYU, extended_probe));
    CHECK(ryu->exp > retail_max_exp);
    CHECK(ryu->base.max_hp >= retail_max.max_hp && ryu->base.power >= retail_max.power);
    CHECK(ryu->base.max_hp <= extended.levels.hp_cap);
    CHECK(ryu->base.power <= extended.levels.stat_hard_cap);

    const int32_t over_cap = extended.levels.stat_hard_cap + 5000;
    PartyEditorEdit edit = {
        .base_hp = over_cap,
        .base_ap = over_cap,
        .base_power = over_cap,
        .base_defense = over_cap,
        .base_agility = over_cap,
        .base_intelligence = over_cap,
        .master_id = -1,
        .master_level = 0,
    };
    CHECK(PartyEditorWrite(CHAR_INDEX_RYU, &edit) == 1);
    CHECK(ryu->base.max_hp == extended.levels.hp_cap && ryu->base.max_ap == extended.levels.ap_cap);
    CHECK(ryu->base.power == extended.levels.stat_hard_cap &&
          ryu->base.intelligence == extended.levels.stat_hard_cap);

    CalcRules invalid;
    CalcRulesLoadPreset(&invalid, CALC_PRESET_RETAIL);
    invalid.version = 0;
    CHECK(PartyEditorSetCalcRules(&invalid) == 0);
    CHECK(PartyEditorGetCalcRules(&loaded) == 1);
    CHECK(memcmp(&loaded, &extended, sizeof(loaded)) == 0);

    CHECK(PartyEditorSetCalcRules(0) == 1);
    CHECK(PartyEditorLevelCap() == retail_levels);
    CHECK(PartyEditorSetLevel(CHAR_INDEX_RYU, extended.levels.max_level + 1) == 1);
    CHECK(ryu->level == (u8)retail_levels && ryu->exp == retail_max_exp);
    CHECK(ryu->base.max_hp == retail_max.max_hp && ryu->base.power == retail_max.power);
    CHECK(PartyEditorGetCalcRules(0) == 0);
    return true;
}

static bool CheckAbilityManifest(void)
{
    CHECK(AbilityScalingValidate() == 1);
    const int count = AbilityScalingCount();
    CHECK(count == GameCanonicalCountsGet()->ability_count && count == ABILITY_COUNT);
    CHECK(AbilityScalingSpecFor(0) == 0 && AbilityScalingSpecFor(count) == 0);
    CHECK(AbilityScalingCategoryFor(0) == -1 && AbilityScalingCategoryFor(count) == -1);
    for (int id = 1; id < count; ++id)
    {
        const AbilityScalingSpec* spec = AbilityScalingSpecFor(id);
        CHECK(spec != 0);
        CHECK(spec->category < CALC_VALUE_COUNT && spec->flags != ABILITY_FLAG_NONE);
        CHECK(spec->primary_stat < CALC_SOURCE_COUNT && spec->secondary_stat < CALC_SOURCE_COUNT);
        CHECK(AbilityScalingCategoryFor(id) == (int)spec->category);
        GameCanonicalAbility canonical;
        CHECK(GameCanonicalAbilityInfo(id, &canonical) == 1);
    }

    const AbilityScalingSpec* heal = AbilityScalingSpecFor(ABILITY_HEAL);
    CHECK(heal != 0 && heal->category == CALC_VALUE_HEAL);
    CHECK(heal->primary_stat == CALC_SOURCE_INTELLIGENCE);
    const AbilityScalingSpec* flare = AbilityScalingSpecFor(ABILITY_FLARE);
    CHECK(flare != 0 && flare->category == CALC_VALUE_MAGIC_ATTACK);
    const AbilityScalingSpec* mind_sword = AbilityScalingSpecFor(ABILITY_MIND_SWORD);
    CHECK(mind_sword != 0 && mind_sword->category == CALC_VALUE_HYBRID_PHYSICAL);
    const AbilityScalingSpec* kyrie = AbilityScalingSpecFor(ABILITY_KYRIE);
    CHECK(kyrie != 0 && kyrie->category == CALC_VALUE_INSTANT_DEATH);
    const AbilityScalingSpec* combustion = AbilityScalingSpecFor(ABILITY_COMBUSTION);
    CHECK(combustion != 0 && combustion->category == CALC_VALUE_DRAGON);
    const AbilityScalingSpec* paralyzer = AbilityScalingSpecFor(ABILITY_PARALYZER);
    CHECK(paralyzer != 0 && paralyzer->category == CALC_VALUE_HYBRID_PHYSICAL);
    CHECK((paralyzer->flags &
           (ABILITY_FLAG_DAMAGE | ABILITY_FLAG_STATUS | ABILITY_FLAG_DRAGON_GENE)) ==
          (ABILITY_FLAG_DAMAGE | ABILITY_FLAG_STATUS | ABILITY_FLAG_DRAGON_GENE));
    CHECK(paralyzer->primary_stat == CALC_SOURCE_POWER &&
          paralyzer->secondary_stat == CALC_SOURCE_AGILITY);
    const AbilityScalingSpec* steal = AbilityScalingSpecFor(ABILITY_STEAL);
    CHECK(steal != 0 && steal->category == CALC_VALUE_UTILITY);
    CHECK((steal->flags & ABILITY_FLAG_STEAL) != 0U);
    return true;
}

static int32_t CustomScale(void* context, const CalcRules* rules, uint8_t value, int32_t base,
                           const CalcSources* sources, int32_t cap)
{
    (void)rules;
    (void)value;
    (void)sources;
    (void)cap;
    return (int32_t)(intptr_t)context + base * 2;
}

static int32_t CustomEconomy(void* context, const CalcRules* rules,
                             const CalcEconomyRequest* request)
{
    (void)rules;
    (void)request;
    return (int32_t)(intptr_t)context;
}

static bool CheckReplaceableOps(void)
{
    const CalcOps* default_ops = CalcDefaultOps();
    CHECK(default_ops != 0 && CalcOpsValid(default_ops) == 1 && CalcOpsValid(0) == 0);

    CalcRules retail;
    CalcRulesLoadPreset(&retail, CALC_PRESET_RETAIL);
    CalcSources sources;
    memset(&sources, 0, sizeof(sources));

    CalcOps ops = *default_ops;
    ops.context = (void*)(intptr_t)7;
    ops.scale_value = &CustomScale;
    ops.economy = &CustomEconomy;
    CHECK(CalcOpsValid(&ops) == 1);
    CHECK(CalcScaleValue(&ops, &retail, CALC_VALUE_MAGIC_ATTACK, 10, &sources, 0) == 27);
    CHECK(CalcApCost(&ops, &retail, 0, 10) == 7);
    CHECK(CalcScaleValue(0, &retail, CALC_VALUE_MAGIC_ATTACK, 10, 0, 0) == 10);

    CalcOps invalid = *default_ops;
    invalid.version = 0;
    CHECK(CalcOpsValid(&invalid) == 0);
    CHECK(CalcScaleValue(&invalid, &retail, CALC_VALUE_MAGIC_ATTACK, 10, &sources, 0) == 10);
    return true;
}

int RunCalcTest(void)
{
    return CheckPresets() && CheckCanonicalValuesAndHooks() && CheckScaling() &&
                   CheckFieldRegen() && CheckChanceAndEconomy() && CheckLevelProgress() &&
                   CheckPartyEditorIntegration() && CheckAbilityManifest() && CheckReplaceableOps()
               ? 0
               : 1;
}
