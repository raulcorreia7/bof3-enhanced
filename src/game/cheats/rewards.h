#pragma once

#include <stdarg.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct RewardOptions
    {
        int32_t exp_multiplier;
        int32_t zenny_multiplier;
        int32_t drop_rate_multiplier;
        int32_t item_multiplier;
        uint8_t bounty;
        uint8_t second_wind;
        uint8_t shared_training;
        uint8_t no_random_encounters;
        int32_t encounter_rate_percent;
        int32_t bench_exp_percent;
        int32_t learn_rate_mode;
        int32_t steal_rate_mode;
        int32_t escape_rate_mode;
        int32_t master_penalty_mode;
        int32_t master_level_mode;
        int32_t post_battle_recovery;
        int32_t field_step_regen;
        int32_t ap_cost_percent;
        int32_t dragon_ap_percent;
        int32_t shop_buy_percent;
        int32_t shop_sell_percent;
        int32_t fairy_speed;
        int32_t fishing_tension_mode;
        int32_t desert_water_mode;
        uint8_t always_run;
        uint8_t master_learn_all;
    } RewardOptions;

    typedef void (*RewardsLevelUpFn)(int char_id);

    void Rewards_Configure(const RewardOptions* options);
    void Rewards_SetLevelUpFn(RewardsLevelUpFn fn);
    void Rewards_SetLevelUpNoteFn(RewardsLevelUpFn fn);
    void Rewards_ResetRuntime(void);
    int64_t Rewards_MasterLevels(int64_t required);
    int64_t Rewards_FilterValue(int id, int64_t value, va_list context);
    int Rewards_OnEvent(int id, va_list context);

#ifdef __cplusplus
}
#endif
