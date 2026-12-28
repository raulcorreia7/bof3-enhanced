#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct RewardOptions
    {
        int32_t leveling_speed;
        int32_t zenny_multiplier;
        int32_t drop_rate_multiplier;
        int32_t item_multiplier;
        int32_t fish_multiplier;
        uint8_t second_wind;
        uint8_t shared_training;
        uint8_t keep_fishing_lure;
        uint8_t no_random_encounters;
        int32_t encounter_rate_percent;
        int32_t bench_exp_percent;
        int32_t learn_rate_mode;
        int32_t steal_rate_mode;
        int32_t escape_rate_mode;
        int32_t learn_rate_percent;
        int32_t steal_rate_percent;
        int32_t escape_rate_percent;
        int32_t rng_mode;
        int32_t scaling_curve;
        int32_t enemy_pack_scaling;
        int32_t boss_scaling_mode;
        int32_t max_level;
        int32_t master_penalty_mode;
        int32_t master_level_mode;
        int32_t post_battle_recovery;
        int32_t battle_regen_percent;
        int32_t magic_int_scaling;
        int32_t healing_int_scaling;
        int32_t skill_pwr_scaling;
        int32_t crit_agi_scaling;
        int32_t turn_speed_scaling;
        int32_t spell_crit_percent;
        int32_t difficulty_scaling_mode;
        int32_t monster_level_scaling;
        int32_t monster_level_offset;
        int32_t monster_level_target;
        int32_t world_tier;
        int32_t dragon_trial_director;
        int32_t enemy_action_tickets;
        int32_t enemy_ticket_attackers;
        int32_t enemy_ticket_aoe;
        int32_t enemy_ticket_support;
        int32_t enemy_ticket_defend;
        uint8_t enemy_ticket_anti_dogpile;
        uint8_t enemy_ticket_allow_examine;
        int32_t field_step_regen;
        int32_t field_step_regen_percent;
        int32_t ap_cost_percent;
        int32_t dragon_ap_percent;
        int32_t shop_buy_percent;
        int32_t shop_sell_percent;
        int32_t fairy_speed;
        int32_t fishing_tension_mode;
        int32_t desert_water_mode;
        uint8_t always_run;
        uint8_t master_learn_all;
        uint8_t free_skill_notes;
        uint8_t always_sort;
        uint8_t uncapped_damage;
        uint8_t desert_compass;
        uint8_t debug_noclip;
        int32_t party_change_anywhere;
        uint8_t explicit_zeros;
        uint32_t level_lock;
    } RewardOptions;

    typedef struct CalcAbilityInfo CalcAbilityInfo;
    typedef struct Character Character;
    typedef void (*RewardsLevelUpFn)(int char_id);
    typedef void (*RewardsExtendedLevelUpFn)(int char_id, int max_level, int scaling_curve);
    typedef void (*RewardsAutoSortFn)(int list_id, int character_index, int ability_id,
                                      const int32_t* orders, size_t count);
    typedef uint32_t (*RewardsNextLevelExpFn)(int char_index);
    typedef int (*RewardsAbilityMagicFn)(int ability_id);
    typedef int (*RewardsAbilityCategoryFn)(int ability_id);
    typedef bool (*RewardsAbilityInfoFn)(int ability_id, CalcAbilityInfo* out);
    typedef void (*RewardsQueueEnemySpawnFn)(uint16_t enemy_index, int32_t x, int32_t y);
    typedef void (*RewardsRebuildStatsFn)(Character* target);
    typedef void (*RewardsSpellCritVisualFn)(int actor);

    typedef struct ReinforcementFootprint
    {
        int32_t x;
        int32_t y;
        uint8_t reach;
        uint8_t height;
    } ReinforcementFootprint;

    typedef struct ReinforcementEnemyCandidate
    {
        uint16_t enemy_type;
        uint8_t reach;
        uint8_t height;
    } ReinforcementEnemyCandidate;

    typedef struct ReinforcementOffset
    {
        int32_t x;
        int32_t y;
    } ReinforcementOffset;

    typedef struct ReinforcementStep
    {
        int8_t x;
        int8_t y;
    } ReinforcementStep;

    typedef struct ReinforcementPlacementCallbacks
    {
        void* user;
        bool (*check_reach)(void* user, int32_t x, int32_t y, uint8_t reach);
        bool (*can_walk_between)(void* user, int16_t from_x, int16_t from_y, int16_t to_x,
                                 int16_t to_y);
        bool (*is_footprint_on_screen)(void* user, int32_t x, int32_t y, uint8_t reach,
                                       uint8_t height);
        bool (*project_screen)(void* user, int32_t x, int32_t y, int16_t* out_sx, int16_t* out_sy);
    } ReinforcementPlacementCallbacks;

    typedef struct ReinforcementPlacementInput
    {
        int32_t origin_x;
        int32_t origin_y;
        uint8_t scroll_dir;
        int32_t existing_enemy_count;
        int32_t requested_count;
        uint8_t spawn_reach;
        uint8_t spawn_height;
        const ReinforcementFootprint* obstacles;
        size_t obstacle_count;
        const ReinforcementFootprint* party;
        size_t party_count;
        const ReinforcementOffset* enemy_offsets;
        size_t enemy_offset_count;
        const ReinforcementStep* spawn_offsets;
        size_t spawn_offset_count;
        ReinforcementPlacementCallbacks callbacks;
        const ReinforcementEnemyCandidate* candidates;
        size_t candidate_count;
        uint8_t large_existing_count;
    } ReinforcementPlacementInput;

    typedef struct ReinforcementPlacementResult
    {
        ReinforcementOffset positions[8];
        int32_t placed_count;
        uint16_t enemy_types[8];
        uint8_t reaches[8];
        uint8_t heights[8];
    } ReinforcementPlacementResult;

    // NOLINTBEGIN(readability-identifier-naming)
    ReinforcementPlacementResult
    Rewards_PlanReinforcementSpawns(const ReinforcementPlacementInput* input);
    void Rewards_Configure(const RewardOptions* options);
    void Rewards_SetLevelUpFn(RewardsLevelUpFn fn);
    void Rewards_SetLevelUpNoteFn(RewardsLevelUpFn fn);
    void Rewards_SetExtendedLevelUpFn(RewardsExtendedLevelUpFn fn);
    void Rewards_SetAutoSortFn(RewardsAutoSortFn fn);
    void Rewards_SetNextLevelExpFn(RewardsNextLevelExpFn fn);
    void Rewards_SetAbilityMagicFn(RewardsAbilityMagicFn fn);
    void Rewards_SetAbilityCategoryFn(RewardsAbilityCategoryFn fn);
    void Rewards_SetAbilityInfoFn(RewardsAbilityInfoFn fn);
    void Rewards_SetQueueEnemySpawnFn(RewardsQueueEnemySpawnFn fn);
    void Rewards_SetRebuildStatsFn(RewardsRebuildStatsFn fn);
    typedef void (*RewardsGameLoadedFn)(void);
    void Rewards_SetSpellCritVoiceFn(RewardsSpellCritVisualFn fn);
    void Rewards_SetSpellCritFlashFn(RewardsSpellCritVisualFn fn);
    void Rewards_SetGameLoadedFn(RewardsGameLoadedFn fn);
    void Rewards_ResetRuntime(void);
    bool Rewards_ConsumeLastSpellCrit(void);
    int Rewards_GetEffectiveWorldTier(void);
    int Rewards_GetBaselineWorldTier(void);
    int Rewards_GetDirectorPhase(void);
    int Rewards_GetDirectorStompStreak(void);
    int Rewards_GetDirectorStruggleStreak(void);
    int Rewards_GetDirectorCooldown(void);
    int64_t Rewards_MasterLevels(int64_t required);
    void Rewards_SetSortOrders(const int32_t* orders, size_t count);
    int Rewards_PollSortOrders(int32_t* out, size_t capacity, size_t* count_out);
    bool Rewards_LevelLocked(int char_index);
    void Rewards_SetLevelLocked(int char_index, bool locked);
    uint32_t Rewards_LevelLockExpCap(int char_index);
    int Rewards_CharApplyLevelUpsFuncId(void);
    int Rewards_HandleLevelUpFunc(int id, int32_t* out_ret, va_list args);
    int64_t Rewards_FilterValue(int id, int64_t value, va_list context);
    int Rewards_OnEvent(int id, va_list context);
    // NOLINTEND(readability-identifier-naming)

#ifdef __cplusplus
}
#endif
