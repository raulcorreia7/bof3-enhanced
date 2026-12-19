// Implements the C ABI declared in formula_profile.h with C++ internals.
#include "formula_profile.h"

#include <algorithm>
#include <climits>
#include <cstdint>

namespace
{

int32_t ClampI32(int32_t value, int32_t low, int32_t high)
{
    return std::clamp(value, low, high);
}

int32_t ClampI64ToI32(int64_t value, int32_t low, int32_t high)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, low, high));
}

static void SetRule(MagicScaleRule* rule, int enabled, int32_t base_percent, uint8_t stat1,
                    int32_t per1, uint8_t stat2, int32_t per2, int32_t min_percent,
                    int32_t max_percent, int32_t soft_cap, int32_t post_cap_efficiency)
{
    *rule = MagicScaleRule{};
    rule->enabled = enabled;
    rule->base_percent = base_percent;
    rule->terms[0].stat = stat1;
    rule->terms[0].per_100_stat = per1;
    rule->terms[1].stat = stat2;
    rule->terms[1].per_100_stat = per2;
    rule->min_percent = min_percent;
    rule->max_percent = max_percent;
    rule->stat_soft_cap = soft_cap;
    rule->post_cap_efficiency_pct = post_cap_efficiency;
}

static void SetFieldRegenRule(FieldRegenRule* rule, int enabled, int32_t interval_steps,
                              int32_t rate_basis_points, int32_t min_flat)
{
    rule->enabled = enabled;
    rule->interval_steps = interval_steps;
    rule->rate_basis_points = rate_basis_points;
    rule->min_flat = min_flat;
}

static void LoadRetail(FormulaProfile* p)
{
    *p = FormulaProfile{};
    p->version = FORMULA_PROFILE_VERSION;
    p->progression = ProgressionProfile{
        .max_level = 99,
        .exp_ceiling = 9999999U,
        .stat_soft_cap = 999,
        .post_cap_efficiency_pct = 100,
        .stat_hard_cap = 999,
        .hp_cap = 999,
        .ap_cap = 999,
        .extended_exp_base = 65535U,
        .extended_exp_step = 4096U,
    };

    constexpr MagicScaleRule neutral{
        .enabled = 1,
        .base_percent = 100,
        .terms = {{SCALING_STAT_NONE, 0}, {SCALING_STAT_NONE, 0}, {SCALING_STAT_NONE, 0}},
        .min_percent = 25,
        .max_percent = 40000,
        .stat_soft_cap = 999,
        .post_cap_efficiency_pct = 100};
    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        p->magic[i] = neutral;
    }
    SetRule(&p->magic[ABILITY_CAT_ATTACK], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 25, 40000, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_HEAL], 1, 100, SCALING_STAT_INTELLIGENCE, 100, SCALING_STAT_NONE,
            0, 25, 40000, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_DRAGON], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 25, 40000, 999, 100);

    p->field_regen.hp = FieldRegenRule{0, 10, 100, 1};
    p->field_regen.ap = FieldRegenRule{0, 20, 50, 1};
    p->rng = RngProfile{0, 0, 0, 0, 0, 0, 0};
    p->economy = EconomyProfile{
        .ap_cost_percent = 100,
        .dragon_ap_percent = 100,
        .ap_cost_cap = 255,
        .shop_buy_percent = 100,
        .shop_sell_percent = 100,
        .shop_min_price = 1,
        .shop_max_price = 9999999,
        .enforce_no_arbitrage = 1,
        .encounter_rate_percent = 100,
    };
}

static void LoadBalanced(FormulaProfile* p)
{
    LoadRetail(p);
    /* Keep vanilla linear INT until level-appropriate soft cap, then taper so late buffs do not
     * explode quadratically. Other families stay neutral until configured. */
    const int32_t max_pct = 1000;
    SetRule(&p->magic[ABILITY_CAT_ATTACK], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 50, max_pct, 250, 50);
    SetRule(&p->magic[ABILITY_CAT_HEAL], 1, 100, SCALING_STAT_INTELLIGENCE, 100, SCALING_STAT_NONE,
            0, 50, max_pct, 250, 50);
    SetRule(&p->magic[ABILITY_CAT_DRAGON], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 50, max_pct, 250, 50);
    SetRule(&p->magic[ABILITY_CAT_STATUS], 1, 100, SCALING_STAT_NONE, 0, SCALING_STAT_NONE, 0, 50,
            500, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_STAT_CHANGE], 1, 100, SCALING_STAT_NONE, 0, SCALING_STAT_NONE, 0,
            50, 500, 999, 100);

    /* HP recovers faster than AP: AP is the tactical resource, HP is attrition recovery. */
    SetFieldRegenRule(&p->field_regen.hp, 1, 10, 100, 1);
    SetFieldRegenRule(&p->field_regen.ap, 1, 20, 50, 1);
    p->rng = RngProfile{4, 12, 32, 6, 1, 4, 1};
    p->economy.enforce_no_arbitrage = 1;
}

static void LoadExtended(FormulaProfile* p)
{
    LoadBalanced(p);
    p->progression.max_level = 150;
    p->progression.exp_ceiling = 25000000U;
    p->progression.post_cap_efficiency_pct = 75;
    p->progression.stat_hard_cap = 2999;
    p->progression.hp_cap = 2999;
    p->progression.ap_cap = 2999;

    SetRule(&p->magic[ABILITY_CAT_ATTACK], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 50, 1000, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_HEAL], 1, 100, SCALING_STAT_INTELLIGENCE, 100, SCALING_STAT_NONE,
            0, 50, 1000, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_DRAGON], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_NONE, 0, 50, 1000, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_STATUS], 1, 100, SCALING_STAT_INTELLIGENCE, 25,
            SCALING_STAT_LEVEL, 5, 50, 300, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_STAT_CHANGE], 1, 100, SCALING_STAT_INTELLIGENCE, 25,
            SCALING_STAT_LEVEL, 5, 50, 300, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_HP], 1, 100, SCALING_STAT_INTELLIGENCE, 50,
            SCALING_STAT_NONE, 0, 50, 400, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_AP], 1, 100, SCALING_STAT_INTELLIGENCE, 25,
            SCALING_STAT_NONE, 0, 50, 300, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_PERCENT_HP], 1, 100, SCALING_STAT_LEVEL, 5, SCALING_STAT_NONE, 0,
            50, 150, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_INSTANT_DEATH], 1, 100, SCALING_STAT_INTELLIGENCE, 25,
            SCALING_STAT_NONE, 0, 50, 200, 250, 60);
    SetRule(&p->magic[ABILITY_CAT_BREATH], 1, 100, SCALING_STAT_LEVEL, 5, SCALING_STAT_NONE, 0, 50,
            200, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_HYBRID_PHYSICAL], 1, 100, SCALING_STAT_LEVEL, 5,
            SCALING_STAT_NONE, 0, 50, 150, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_REVIVE], 1, 100, SCALING_STAT_INTELLIGENCE, 25, SCALING_STAT_NONE,
            0, 50, 200, 250, 60);

    SetFieldRegenRule(&p->field_regen.hp, 1, 8, 200, 1);
    SetFieldRegenRule(&p->field_regen.ap, 1, 16, 100, 1);
    p->rng = RngProfile{6, 10, 48, 5, 1, 6, 1};
}

static void LoadUnbounded(FormulaProfile* p)
{
    LoadExtended(p);
    p->progression.max_level = 255;
    p->progression.exp_ceiling = 99999999U;
    p->progression.post_cap_efficiency_pct = 50;
    p->progression.stat_hard_cap = 4999;
    p->progression.hp_cap = 9999;
    p->progression.ap_cap = 9999;

    SetRule(&p->magic[ABILITY_CAT_ATTACK], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_LEVEL, 10, 50, 2000, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_HEAL], 1, 100, SCALING_STAT_INTELLIGENCE, 100, SCALING_STAT_LEVEL,
            10, 50, 2000, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_DRAGON], 1, 100, SCALING_STAT_INTELLIGENCE, 100,
            SCALING_STAT_LEVEL, 10, 50, 2000, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_STATUS], 1, 100, SCALING_STAT_INTELLIGENCE, 50,
            SCALING_STAT_LEVEL, 5, 50, 400, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_STAT_CHANGE], 1, 100, SCALING_STAT_INTELLIGENCE, 50,
            SCALING_STAT_LEVEL, 5, 50, 400, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_HP], 1, 100, SCALING_STAT_INTELLIGENCE, 75,
            SCALING_STAT_LEVEL, 5, 50, 500, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_AP], 1, 100, SCALING_STAT_INTELLIGENCE, 25,
            SCALING_STAT_LEVEL, 5, 50, 300, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_PERCENT_HP], 1, 100, SCALING_STAT_LEVEL, 10, SCALING_STAT_NONE, 0,
            50, 250, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_INSTANT_DEATH], 1, 100, SCALING_STAT_INTELLIGENCE, 30,
            SCALING_STAT_LEVEL, 5, 50, 250, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_BREATH], 1, 100, SCALING_STAT_LEVEL, 10, SCALING_STAT_MAX_HP, 10,
            50, 250, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_HYBRID_PHYSICAL], 1, 100, SCALING_STAT_AGILITY, 10,
            SCALING_STAT_LEVEL, 5, 50, 150, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_REVIVE], 1, 100, SCALING_STAT_INTELLIGENCE, 25, SCALING_STAT_NONE,
            0, 50, 200, 999, 50);
    SetRule(&p->magic[ABILITY_CAT_CLEANSE], 1, 100, SCALING_STAT_NONE, 0, SCALING_STAT_NONE, 0, 100,
            100, 999, 100);
    SetRule(&p->magic[ABILITY_CAT_UTILITY], 1, 100, SCALING_STAT_NONE, 0, SCALING_STAT_NONE, 0, 100,
            100, 999, 100);

    SetFieldRegenRule(&p->field_regen.hp, 1, 5, 500, 1);
    SetFieldRegenRule(&p->field_regen.ap, 1, 10, 200, 1);
    p->rng = RngProfile{8, 8, 64, 4, 1, 7, 1};
}

} // namespace

void FormulaProfileLoadPreset(FormulaProfile* out, FormulaPreset preset)
{
    if (out == nullptr)
    {
        return;
    }
    switch (preset)
    {
    case FORMULA_PRESET_BALANCED:
        LoadBalanced(out);
        break;
    case FORMULA_PRESET_EXTENDED:
        LoadExtended(out);
        break;
    case FORMULA_PRESET_UNBOUNDED:
        LoadUnbounded(out);
        break;
    case FORMULA_PRESET_RETAIL:
    default:
        LoadRetail(out);
        break;
    }
    FormulaProfileNormalize(out);
}

const char* FormulaProfilePresetName(FormulaPreset preset)
{
    switch (preset)
    {
    case FORMULA_PRESET_RETAIL:
        return "retail";
    case FORMULA_PRESET_BALANCED:
        return "balanced";
    case FORMULA_PRESET_EXTENDED:
        return "extended";
    case FORMULA_PRESET_UNBOUNDED:
        return "unbounded";
    default:
        return "custom";
    }
}

const char* FormulaProfilePresetDescription(FormulaPreset preset)
{
    switch (preset)
    {
    case FORMULA_PRESET_RETAIL:
        return "Exact vanilla formulas, caps and level 99 progression.";
    case FORMULA_PRESET_BALANCED:
        return "Vanilla level cap with tapered late INT, smooth RNG pity, split HP/AP field regen "
               "and "
               "no shop arbitrage.";
    case FORMULA_PRESET_EXTENDED:
        return "Level 150, soft-capped post-99 growth, mild non-INT scaling for every magic family "
               "and "
               "stronger field recovery.";
    case FORMULA_PRESET_UNBOUNDED:
        return "Level 255, diminishing returns past 999 stats, every magic family scales with its "
               "relevant stats and capped RNG pity.";
    default:
        return "Custom formula profile.";
    }
}

void FormulaProfileNormalize(FormulaProfile* profile)
{
    if (profile == nullptr)
    {
        return;
    }
    profile->version = FORMULA_PROFILE_VERSION;
    ProgressionProfile* pr = &profile->progression;
    pr->max_level = ClampI32(pr->max_level, 1, 255);
    pr->exp_ceiling = (uint32_t)ClampI64ToI32((int64_t)pr->exp_ceiling, 1, 2000000000);
    pr->stat_soft_cap = ClampI32(pr->stat_soft_cap, 1, 65535);
    pr->post_cap_efficiency_pct = ClampI32(pr->post_cap_efficiency_pct, 0, 100);
    pr->stat_hard_cap = ClampI32(pr->stat_hard_cap, pr->stat_soft_cap, 65535);
    pr->hp_cap = ClampI32(pr->hp_cap, 1, 65535);
    pr->ap_cap = ClampI32(pr->ap_cap, 0, 65535);
    if (pr->extended_exp_base == 0U)
    {
        pr->extended_exp_base = 65535U;
    }
    if (pr->extended_exp_base > 1000000000U)
    {
        pr->extended_exp_base = 1000000000U;
    }
    if (pr->extended_exp_step > 1000000000U)
    {
        pr->extended_exp_step = 1000000000U;
    }

    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        MagicScaleRule* rule = &profile->magic[i];
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->base_percent = ClampI32(rule->base_percent, 0, 100000);
        for (int t = 0; t < SCALING_MAX_TERMS; ++t)
        {
            if (rule->terms[t].stat >= (uint8_t)SCALING_STAT_COUNT)
            {
                rule->terms[t].stat = SCALING_STAT_NONE;
                rule->terms[t].per_100_stat = 0;
            }
            rule->terms[t].per_100_stat = ClampI32(rule->terms[t].per_100_stat, -1000, 1000);
        }
        rule->min_percent = ClampI32(rule->min_percent, 1, 100000);
        rule->max_percent = ClampI32(rule->max_percent, rule->min_percent, 100000);
        rule->stat_soft_cap = ClampI32(rule->stat_soft_cap, 0, 65535);
        rule->post_cap_efficiency_pct = ClampI32(rule->post_cap_efficiency_pct, 0, 100);
    }

    FieldRegenRule* rules[2] = {&profile->field_regen.hp, &profile->field_regen.ap};
    for (int i = 0; i < 2; ++i)
    {
        FieldRegenRule* rule = rules[i];
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->interval_steps = ClampI32(rule->interval_steps, 1, 100000);
        rule->rate_basis_points = ClampI32(rule->rate_basis_points, 0, 100000);
        rule->min_flat = ClampI32(rule->min_flat, 0, 65535);
    }

    RngProfile* rng = &profile->rng;
    rng->drop_pity_step = ClampI32(rng->drop_pity_step, 0, 255);
    rng->drop_pity_max_misses = ClampI32(rng->drop_pity_max_misses, 0, 1000);
    rng->steal_pity_step = ClampI32(rng->steal_pity_step, 0, 256);
    rng->steal_pity_max_misses = ClampI32(rng->steal_pity_max_misses, 0, 1000);
    rng->learn_pity_shift_step = ClampI32(rng->learn_pity_shift_step, 0, 8);
    rng->learn_pity_max_shift = ClampI32(rng->learn_pity_max_shift, 0, 31);
    rng->escape_double_chance = ClampI32(rng->escape_double_chance, 0, 1);

    EconomyProfile* ec = &profile->economy;
    ec->ap_cost_percent = ClampI32(ec->ap_cost_percent, 0, 1000);
    ec->dragon_ap_percent = ClampI32(ec->dragon_ap_percent, 0, 1000);
    ec->ap_cost_cap = ClampI32(ec->ap_cost_cap, 1, 255);
    ec->shop_buy_percent = ClampI32(ec->shop_buy_percent, 1, 10000);
    ec->shop_sell_percent = ClampI32(ec->shop_sell_percent, 1, 10000);
    ec->shop_min_price = ClampI32(ec->shop_min_price, 1, 9999999);
    ec->shop_max_price = ClampI32(ec->shop_max_price, ec->shop_min_price, 9999999);
    ec->enforce_no_arbitrage = ec->enforce_no_arbitrage != 0 ? 1 : 0;
    ec->encounter_rate_percent = ClampI32(ec->encounter_rate_percent, 0, 1000);
}

int FormulaProfileValidate(const FormulaProfile* profile)
{
    if (profile == nullptr || profile->version != FORMULA_PROFILE_VERSION)
    {
        return 0;
    }
    const ProgressionProfile* pr = &profile->progression;
    if (pr->max_level < 1 || pr->max_level > 255 || pr->exp_ceiling < 1U ||
        pr->exp_ceiling > 2000000000U || pr->stat_soft_cap < 1 || pr->stat_soft_cap > 65535 ||
        pr->post_cap_efficiency_pct < 0 || pr->post_cap_efficiency_pct > 100 ||
        pr->stat_hard_cap < pr->stat_soft_cap || pr->stat_hard_cap > 65535 || pr->hp_cap < 1 ||
        pr->hp_cap > 65535 || pr->ap_cap < 0 || pr->ap_cap > 65535 || pr->extended_exp_base < 1U ||
        pr->extended_exp_base > 1000000000U || pr->extended_exp_step > 1000000000U)
    {
        return 0;
    }
    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        const MagicScaleRule* rule = &profile->magic[i];
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->base_percent < 0 ||
            rule->base_percent > 100000 || rule->min_percent < 1 ||
            rule->max_percent < rule->min_percent || rule->max_percent > 100000 ||
            rule->stat_soft_cap < 0 || rule->stat_soft_cap > 65535 ||
            rule->post_cap_efficiency_pct < 0 || rule->post_cap_efficiency_pct > 100)
        {
            return 0;
        }
        for (int t = 0; t < SCALING_MAX_TERMS; ++t)
        {
            if (rule->terms[t].stat >= (uint8_t)SCALING_STAT_COUNT ||
                rule->terms[t].per_100_stat < -1000 || rule->terms[t].per_100_stat > 1000)
            {
                return 0;
            }
        }
    }
    const FieldRegenRule* regen[2] = {&profile->field_regen.hp, &profile->field_regen.ap};
    for (int i = 0; i < 2; ++i)
    {
        const FieldRegenRule* rule = regen[i];
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->interval_steps < 1 ||
            rule->interval_steps > 100000 || rule->rate_basis_points < 0 ||
            rule->rate_basis_points > 100000 || rule->min_flat < 0 || rule->min_flat > 65535)
        {
            return 0;
        }
    }
    const RngProfile* rng = &profile->rng;
    if (rng->drop_pity_step < 0 || rng->drop_pity_step > 255 || rng->drop_pity_max_misses < 0 ||
        rng->drop_pity_max_misses > 1000 || rng->steal_pity_step < 0 ||
        rng->steal_pity_step > 256 || rng->steal_pity_max_misses < 0 ||
        rng->steal_pity_max_misses > 1000 || rng->learn_pity_shift_step < 0 ||
        rng->learn_pity_shift_step > 8 || rng->learn_pity_max_shift < 0 ||
        rng->learn_pity_max_shift > 31 ||
        (rng->escape_double_chance != 0 && rng->escape_double_chance != 1))
    {
        return 0;
    }
    const EconomyProfile* ec = &profile->economy;
    if (ec->ap_cost_percent < 0 || ec->ap_cost_percent > 1000 || ec->dragon_ap_percent < 0 ||
        ec->dragon_ap_percent > 1000 || ec->ap_cost_cap < 1 || ec->ap_cost_cap > 255 ||
        ec->shop_buy_percent < 1 || ec->shop_buy_percent > 10000 || ec->shop_sell_percent < 1 ||
        ec->shop_sell_percent > 10000 || ec->shop_min_price < 1 ||
        ec->shop_max_price < ec->shop_min_price || ec->shop_max_price > 9999999 ||
        (ec->enforce_no_arbitrage != 0 && ec->enforce_no_arbitrage != 1) ||
        ec->encounter_rate_percent < 0 || ec->encounter_rate_percent > 1000)
    {
        return 0;
    }
    return 1;
}

int32_t MagicScaleEffectiveStat(int32_t stat, const MagicScaleRule* rule)
{
    if (stat <= 0)
    {
        return 0;
    }
    if (rule == nullptr || rule->stat_soft_cap <= 0 || stat <= rule->stat_soft_cap ||
        rule->post_cap_efficiency_pct >= 100)
    {
        return stat;
    }
    const int64_t excess = (int64_t)(stat - rule->stat_soft_cap);
    const int64_t scaled =
        (int64_t)rule->stat_soft_cap + excess * (int64_t)rule->post_cap_efficiency_pct / 100;
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

int32_t MagicScalePercent(const MagicScaleRule* rule, const int32_t stats[SCALING_STAT_COUNT])
{
    if (rule == nullptr || rule->enabled == 0)
    {
        return 100;
    }
    int64_t percent = rule->base_percent;
    if (stats != nullptr)
    {
        for (int i = 0; i < SCALING_MAX_TERMS; ++i)
        {
            const uint8_t stat = rule->terms[i].stat;
            if (stat == (uint8_t)SCALING_STAT_NONE || stat >= (uint8_t)SCALING_STAT_COUNT)
            {
                continue;
            }
            const int32_t effective = MagicScaleEffectiveStat(stats[stat], rule);
            percent += (int64_t)effective * (int64_t)rule->terms[i].per_100_stat / 100;
        }
    }
    int64_t low = rule->min_percent > 0 ? rule->min_percent : 1;
    int64_t high = rule->max_percent >= low ? rule->max_percent : low;
    if (percent < low)
    {
        percent = low;
    }
    if (percent > high)
    {
        percent = high;
    }
    return ClampI64ToI32(percent, 1, 100000);
}

int32_t FormulaScalePercent(int32_t value, int32_t percent)
{
    return ClampI64ToI32((int64_t)value * (int64_t)percent / 100, INT_MIN, INT_MAX);
}

int32_t MagicScaleApply(int32_t value, const MagicScaleRule* rule,
                        const int32_t stats[SCALING_STAT_COUNT], int32_t cap)
{
    if (value <= 0)
    {
        return value;
    }
    const int32_t percent = MagicScalePercent(rule, stats);
    int64_t scaled = (int64_t)value * (int64_t)percent / 100;
    if (scaled < 1)
    {
        scaled = 1;
    }
    if (cap > 0 && scaled > cap)
    {
        scaled = cap;
    }
    return ClampI64ToI32(scaled, INT_MIN, INT_MAX);
}

void FieldRegenReset(FieldRegenState* state)
{
    if (state != nullptr)
    {
        *state = FieldRegenState{};
    }
}

namespace
{

void AdvanceRule(uint32_t* step_counter, const FieldRegenRule* rule, int32_t steps, int32_t current,
                 int32_t max_value, int32_t* out_ticks, int32_t* out_delta)
{
    *out_ticks = 0;
    *out_delta = 0;
    if (rule == nullptr || rule->enabled == 0 || rule->interval_steps <= 0 || steps <= 0 ||
        max_value <= 0 || current >= max_value)
    {
        return;
    }
    if (current < 0)
    {
        current = 0;
    }
    if (current == 0 && max_value == 0)
    {
        return;
    }
    const uint64_t next = (uint64_t)*step_counter + (uint64_t)steps;
    const uint64_t ticks = next / (uint64_t)rule->interval_steps;
    *step_counter = (uint32_t)(next % (uint64_t)rule->interval_steps);
    if (ticks == 0U)
    {
        return;
    }
    int64_t per_tick = (int64_t)max_value * (int64_t)rule->rate_basis_points / 10000;
    if (rule->min_flat > 0 && per_tick < (int64_t)rule->min_flat)
    {
        per_tick = rule->min_flat;
    }
    if (per_tick <= 0)
    {
        return;
    }
    int64_t total = per_tick * (int64_t)ticks;
    const int64_t room = (int64_t)max_value - current;
    if (total > room)
    {
        total = room;
    }
    *out_ticks = ClampI64ToI32((int64_t)ticks, 0, INT_MAX);
    *out_delta = ClampI64ToI32(total, 0, INT_MAX);
}

} // namespace

void FieldRegenAdvance(FieldRegenState* state, const FieldRegenConfig* config, int32_t steps,
                       int32_t current_hp, int32_t max_hp, int32_t current_ap, int32_t max_ap,
                       FieldRegenDelta* out)
{
    if (out == nullptr)
    {
        return;
    }
    *out = FieldRegenDelta{};
    if (state == nullptr || config == nullptr || steps <= 0)
    {
        return;
    }
    if (current_hp > 0)
    {
        AdvanceRule(&state->hp_steps, &config->hp, steps, current_hp, max_hp, &out->hp_ticks,
                    &out->hp_delta);
    }
    AdvanceRule(&state->ap_steps, &config->ap, steps, current_ap, max_ap, &out->ap_ticks,
                &out->ap_delta);
}

int32_t ChanceWithPity(int32_t base_chance, int32_t ceiling, int32_t misses, int32_t step,
                       int32_t max_misses)
{
    if (ceiling <= 0)
    {
        return 0;
    }
    base_chance = ClampI32(base_chance, 0, ceiling);
    if (max_misses <= 0 || misses <= 0)
    {
        return base_chance;
    }
    if (misses >= max_misses || step <= 0)
    {
        return misses >= max_misses ? ceiling : base_chance;
    }
    const int64_t adjusted = (int64_t)base_chance + (int64_t)misses * (int64_t)step;
    return ClampI64ToI32(adjusted, 0, ceiling);
}

int32_t LearnDenominatorWithPity(int32_t denominator, int32_t attempts, int32_t shift_step,
                                 int32_t max_shift)
{
    if (denominator <= 1)
    {
        return 1;
    }
    if (attempts <= 0 || shift_step <= 0 || max_shift <= 0)
    {
        return denominator;
    }
    int64_t shift = (int64_t)attempts * (int64_t)shift_step;
    if (shift > max_shift)
    {
        shift = max_shift;
    }
    if (shift >= 31)
    {
        return 1;
    }
    const int32_t shifted = denominator >> (int)shift;
    return shifted < 1 ? 1 : shifted;
}

int32_t EscapeChanceApply(int32_t base_escape, int32_t double_chance, int32_t ceiling)
{
    if (ceiling <= 0 || base_escape <= 0)
    {
        return 0;
    }
    int64_t value = ClampI32(base_escape, 0, ceiling);
    if (double_chance != 0)
    {
        value *= 2;
    }
    if (value > ceiling)
    {
        value = ceiling;
    }
    return (int32_t)value;
}

int32_t FormulaApCostApply(int32_t base_cost, int32_t cost_percent, int32_t cap)
{
    if (base_cost <= 0 || cost_percent <= 0)
    {
        return 0;
    }
    int64_t value = (int64_t)base_cost * (int64_t)cost_percent / 100;
    if (value < 1)
    {
        value = 1;
    }
    if (cap > 0 && value > cap)
    {
        value = cap;
    }
    return ClampI64ToI32(value, 0, INT_MAX);
}

int32_t FormulaShopPriceApply(int32_t base_price, int32_t percent, int32_t min_price,
                              int32_t max_price)
{
    if (base_price <= 0)
    {
        return 0;
    }
    if (percent <= 0)
    {
        percent = 1;
    }
    int64_t value = (int64_t)base_price * (int64_t)percent / 100;
    if (min_price > 0 && value < min_price)
    {
        value = min_price;
    }
    if (max_price > 0 && value > max_price)
    {
        value = max_price;
    }
    return ClampI64ToI32(value, 0, INT_MAX);
}

int32_t FormulaShopSellPriceApply(int32_t base_price, int32_t buy_percent, int32_t sell_percent,
                                  int32_t enforce_no_arbitrage, int32_t min_price,
                                  int32_t max_price)
{
    const int32_t sell = FormulaShopPriceApply(base_price, sell_percent, min_price, max_price);
    if (base_price <= 0 || enforce_no_arbitrage == 0)
    {
        return sell;
    }
    const int32_t buy = FormulaShopPriceApply(base_price, buy_percent, min_price, max_price);
    return sell > buy ? buy : sell;
}

int32_t FormulaEncounterThresholdApply(int32_t base_threshold, int32_t encounter_rate_percent)
{
    if (encounter_rate_percent <= 0)
    {
        return INT_MAX;
    }
    if (base_threshold <= 0 || encounter_rate_percent == 100)
    {
        return base_threshold;
    }
    int64_t value = (int64_t)base_threshold * 100 / encounter_rate_percent;
    if (value < 1)
    {
        value = 1;
    }
    return ClampI64ToI32(value, 1, INT_MAX);
}

int32_t FormulaRewardScaleApply(int32_t value, int32_t multiplier, int32_t cap)
{
    if (value <= 0 || multiplier <= 1)
    {
        return ClampI32(value, 0, cap > 0 ? cap : INT_MAX);
    }
    int64_t scaled = (int64_t)value * (int64_t)multiplier;
    if (cap > 0 && scaled > cap)
    {
        scaled = cap;
    }
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

int32_t ChanceScaleApply(int32_t base_chance, int32_t multiplier, int32_t cap)
{
    if (base_chance <= 0)
    {
        return 0;
    }
    int32_t value = base_chance;
    if (multiplier > 1)
    {
        const int64_t scaled = (int64_t)base_chance * (int64_t)multiplier;
        value = scaled > INT_MAX ? INT_MAX : (int32_t)scaled;
    }
    if (cap > 0 && value > cap)
    {
        value = cap;
    }
    return value;
}
