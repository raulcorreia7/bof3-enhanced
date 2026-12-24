#include "features/cheats/cheats.h"

#include "base/math.h"
#include "engine/settings/options.h"
#include "features/cheats/cheat_settings.h"
#include "features/feature_registry.h"
#include "features/registry.h"
#include "runtime/gameplay.h"
#include "runtime/scaling_constants.h"
#include "runtime/scaling_math.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <utility>

namespace runtime
{

namespace
{
constexpr int kMaxLearnRateMode = 4;
constexpr int kMaxStealRateMode = 4;
constexpr int kMaxEscapeRateMode = 3;
constexpr int kMaxMasterPenaltyMode = 3;
constexpr int kMaxMasterLevelMode = 3;
constexpr int kMaxPostBattleRecovery = runtime::kPostBattleRecoveryFull;
constexpr int kMaxFishingTensionMode = 3;
constexpr int kMaxDesertWaterMode = 2;
constexpr int kMaxLevelLockMask = 0xFF;
} // namespace

int ClampCheatMultiplier(int value) noexcept
{
    return core::Clamp(value, kMinCheatMultiplier, kMaxCheatMultiplier);
}

std::uint16_t TurboConfirm::Apply(std::uint16_t port1, bool enabled, std::int64_t frame,
                                  std::uint16_t confirm_bit) noexcept
{
    if (!enabled || (port1 & confirm_bit) == 0U)
    {
        Reset();
        return port1;
    }
    if (frame != last_frame)
    {
        last_frame = frame;
        if (held_frames < std::numeric_limits<std::uint32_t>::max())
        {
            ++held_frames;
        }
    }
    if (held_frames <= kTurboConfirmDelayFrames)
    {
        return port1;
    }
    if (((held_frames - kTurboConfirmDelayFrames) & 1U) != 0U)
    {
        return static_cast<std::uint16_t>(port1 & static_cast<std::uint16_t>(~confirm_bit));
    }
    return port1;
}

namespace
{
void FillCheatFrameEconomy(runtime::CheatFrame& out, const CheatSettings& s, bool hardcore_locked,
                           int rng_mode) noexcept
{
    out.no_random_encounters = s.no_random_encounters;
    out.fast_run = s.fast_run;
    out.fast_run_speed_percent = s.fast_run_speed;
    out.leveling_speed = s.leveling_speed;
    out.currency_multiplier = s.zenny_multiplier;
    out.drop_rate_multiplier = s.drop_rate_multiplier;
    out.item_multiplier = s.item_multiplier;
    out.fish_multiplier = s.fish_multiplier;
    out.encounter_rate_percent = s.encounter_rate;
    out.bench_exp_percent = s.bench_exp_percent;
    out.learn_rate_mode = s.learn_rate_mode;
    out.steal_rate_mode = s.steal_rate_mode;
    out.escape_rate_mode = s.escape_rate_mode;
    out.learn_rate_percent = s.learn_rate_percent;
    out.steal_rate_percent = s.steal_rate_percent;
    out.escape_rate_percent = s.escape_rate_percent;
    out.rng_mode = hardcore_locked ? 0 : rng_mode;
}

void FillCheatFrameScalingAndFlags(runtime::CheatFrame& out, const CheatSettings& s) noexcept
{
    out.scaling_curve = s.scaling_curve;
    out.overdrive_scaling = s.overdrive_scaling;
    out.enemy_pack_scaling = s.enemy_pack_scaling;
    out.boss_scaling_mode = s.boss_scaling_mode;
    out.max_level = s.max_level;
    out.master_penalty_mode = s.master_penalty_mode;
    out.master_level_mode = s.master_level_mode;
    out.post_battle_recovery = s.post_battle_recovery;
    out.battle_regen_percent = s.battle_regen_percent;
    out.magic_int_scaling = s.magic_int_scaling;
    out.healing_int_scaling = s.healing_int_scaling;
    out.skill_pwr_scaling = s.skill_pwr_scaling;
    out.crit_agi_scaling = s.crit_agi_scaling;
    out.turn_speed_scaling = s.turn_speed_scaling;
    out.spell_crit_percent = s.spell_crit_percent;
    out.difficulty_scaling_mode = s.difficulty_scaling_mode;
    out.monster_level_scaling = s.monster_level_scaling;
    out.monster_level_offset = s.monster_level_offset;
    out.monster_level_target = s.monster_level_target;
    out.world_tier = s.world_tier;
    out.dragon_trial_director = s.dragon_trial_director;
    out.field_step_regen = s.field_step_regen;
    out.field_step_regen_percent = s.field_step_regen_percent;
    out.ap_cost_percent = s.ap_cost_percent;
    out.dragon_ap_percent = s.dragon_ap_percent;
    out.shop_buy_percent = s.shop_buy_percent;
    out.shop_sell_percent = s.shop_sell_percent;
    out.fairy_speed = s.fairy_speed;
    out.fishing_tension_mode = s.fishing_tension_mode;
    out.desert_water_mode = s.desert_water_mode;
    out.always_run = s.always_run;
    out.always_sort = s.always_sort;
    out.second_wind = s.second_wind;
    out.shared_training = s.shared_training;
    out.keep_fishing_lure = s.keep_fishing_lure;
    out.master_learn_all = s.master_learn_all;
    out.free_skill_notes = s.free_skill_notes;
    out.uncapped_damage = s.uncapped_damage;
    out.desert_compass = s.desert_compass;
    out.debug_noclip = s.debug_noclip;
    out.party_change_anywhere = s.party_change_anywhere;
    out.level_lock = static_cast<std::uint32_t>(s.level_lock);
}
} // namespace

runtime::CheatFrame CCheats::Frame() const noexcept
{
    runtime::CheatFrame frame{};
    FillCheatFrameEconomy(frame, m_settings, m_hardcore_locked, m_rng_mode);
    FillCheatFrameScalingAndFlags(frame, m_settings);
    return frame;
}

namespace
{
CheatSettings NeutralCheatSettings() noexcept
{
    CheatSettings neutral{};
    neutral.leveling_speed = kLevelingSpeedNeutralPercent;
    neutral.difficulty_scaling_mode = runtime::kDifficultyModeOff;
    neutral.monster_level_scaling = runtime::kAreaScalingOff;
    neutral.monster_level_offset = runtime::kAreaScalingOffsetDefault;
    neutral.monster_level_target = 0;
    neutral.world_tier = runtime::detail::kWorldTierNeutral;
    neutral.dragon_trial_director = runtime::kDirectorOff;
    return neutral;
}

void ReconcileDifficultyMode(CheatSettings& out) noexcept
{
    // Strict mutual exclusion between Dragon Trial and Enemy Level Scaling.
    if (out.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial)
    {
        out.monster_level_scaling = runtime::kAreaScalingOff;
    }
    else if (out.difficulty_scaling_mode == runtime::kDifficultyModeEnemyLevel)
    {
        out.world_tier = runtime::detail::kWorldTierNeutral;
    }
    else if (out.world_tier != runtime::detail::kWorldTierNeutral)
    {
        out.difficulty_scaling_mode = runtime::kDifficultyModeDragonTrial;
        out.monster_level_scaling = runtime::kAreaScalingOff;
    }
    else if (out.monster_level_scaling > runtime::kAreaScalingOff)
    {
        out.difficulty_scaling_mode = runtime::kDifficultyModeEnemyLevel;
        out.world_tier = runtime::detail::kWorldTierNeutral;
    }
    else
    {
        out.world_tier = runtime::detail::kWorldTierNeutral;
        out.monster_level_scaling = runtime::kAreaScalingOff;
    }
    if (out.difficulty_scaling_mode != runtime::kDifficultyModeDragonTrial)
    {
        out.dragon_trial_director = runtime::kDirectorOff;
    }
}

void ClampCombatScalingSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.battle_regen_percent =
        core::Clamp(settings.battle_regen_percent, runtime::kCombatScalingMinPercent,
                    runtime::kCombatScalingMaxPercent);
    out.magic_int_scaling =
        core::Clamp(settings.magic_int_scaling, runtime::kCombatScalingMinPercent,
                    runtime::kCombatScalingMaxPercent);
    out.healing_int_scaling =
        core::Clamp(settings.healing_int_scaling, runtime::kCombatScalingMinPercent,
                    runtime::kCombatScalingMaxPercent);
    out.skill_pwr_scaling =
        core::Clamp(settings.skill_pwr_scaling, runtime::kCombatScalingMinPercent,
                    runtime::kCombatScalingMaxPercent);
    out.crit_agi_scaling = core::Clamp(settings.crit_agi_scaling, runtime::kCombatScalingMinPercent,
                                       runtime::kCombatScalingMaxPercent);
    out.turn_speed_scaling =
        core::Clamp(settings.turn_speed_scaling, runtime::kCombatScalingMinPercent,
                    runtime::kCombatScalingMaxPercent);
    out.spell_crit_percent =
        core::Clamp(settings.spell_crit_percent, runtime::detail::kSpellCritPercentMin,
                    runtime::detail::kSpellCritPercentMax);
    out.difficulty_scaling_mode =
        core::Clamp(settings.difficulty_scaling_mode, runtime::kDifficultyModeOff,
                    runtime::detail::kMaxDifficultyMode);
    out.monster_level_scaling = core::Clamp(settings.monster_level_scaling,
                                            runtime::kAreaScalingOff, runtime::kAreaScalingCustom);
    out.monster_level_offset =
        core::Clamp(settings.monster_level_offset, runtime::kAreaScalingOffsetMin,
                    runtime::kAreaScalingOffsetMax);
    out.monster_level_target =
        core::Clamp(settings.monster_level_target, runtime::kAreaScalingTargetMin,
                    runtime::kAreaScalingTargetMax);
    out.world_tier = core::Clamp(settings.world_tier, runtime::detail::kWorldTierMin,
                                 runtime::detail::kWorldTierMax);
    out.dragon_trial_director = core::Clamp(settings.dragon_trial_director, runtime::kDirectorOff,
                                            runtime::detail::kMaxDirectorMode);
    ReconcileDifficultyMode(out);
}

void ClampEconomyAndModeSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.learn_rate_mode = core::Clamp(settings.learn_rate_mode, 0, kMaxLearnRateMode);
    out.steal_rate_mode = core::Clamp(settings.steal_rate_mode, 0, kMaxStealRateMode);
    out.escape_rate_mode = core::Clamp(settings.escape_rate_mode, 0, kMaxEscapeRateMode);
    out.learn_rate_percent =
        core::Clamp(settings.learn_rate_percent, runtime::detail::kRatePercentMin,
                    runtime::detail::kLearnRatePercentMax);
    out.steal_rate_percent =
        core::Clamp(settings.steal_rate_percent, runtime::detail::kRatePercentMin,
                    runtime::detail::kStealRatePercentMax);
    out.escape_rate_percent =
        core::Clamp(settings.escape_rate_percent, runtime::detail::kRatePercentMin,
                    runtime::detail::kEscapeRatePercentMax);
    out.scaling_curve = core::Clamp(settings.scaling_curve, 0, runtime::detail::kMaxScaleCurve);
    out.overdrive_scaling = settings.overdrive_scaling;
    out.enemy_pack_scaling =
        core::Clamp(settings.enemy_pack_scaling, runtime::detail::kEnemyPackOff,
                    runtime::detail::kMaxEnemyPackScaling);
    out.boss_scaling_mode =
        core::Clamp(settings.boss_scaling_mode, runtime::detail::kBossScalingNative,
                    runtime::detail::kMaxBossScalingMode);
    out.max_level = core::Clamp(settings.max_level, runtime::detail::kMaxLevelRetail,
                                runtime::detail::kMaxLevelUnlocked);
    out.master_penalty_mode = core::Clamp(settings.master_penalty_mode, 0, kMaxMasterPenaltyMode);
    out.master_level_mode = core::Clamp(settings.master_level_mode, 0, kMaxMasterLevelMode);
    out.post_battle_recovery =
        core::Clamp(settings.post_battle_recovery, 0, kMaxPostBattleRecovery);
    out.field_step_regen = core::Clamp(settings.field_step_regen, runtime::kFieldStepRegenOff,
                                       runtime::kFieldStepRegenCustom);
    out.field_step_regen_percent =
        core::Clamp(settings.field_step_regen_percent, runtime::kFieldStepRegenPercentMin,
                    runtime::kFieldStepRegenPercentMax);
    out.ap_cost_percent =
        core::Clamp(settings.ap_cost_percent, kApCostPercentMin, kApCostPercentMax);
    out.dragon_ap_percent =
        core::Clamp(settings.dragon_ap_percent, kApCostPercentMin, kApCostPercentMax);
    out.shop_buy_percent =
        core::Clamp(settings.shop_buy_percent, runtime::detail::kShopPricePercentMin,
                    runtime::detail::kShopPricePercentMax);
    out.party_change_anywhere = core::Clamp(settings.party_change_anywhere,
                                            runtime::kPartyChangeOff, runtime::kMaxPartyChangeMode);
    out.shop_sell_percent =
        core::Clamp(settings.shop_sell_percent, runtime::detail::kShopPricePercentMin,
                    runtime::detail::kShopPricePercentMax);
    out.fairy_speed = core::Clamp(settings.fairy_speed, runtime::detail::kFairySpeedMin,
                                  runtime::detail::kFairySpeedMax);
    out.fishing_tension_mode =
        core::Clamp(settings.fishing_tension_mode, 0, kMaxFishingTensionMode);
    out.desert_water_mode = core::Clamp(settings.desert_water_mode, 0, kMaxDesertWaterMode);
    out.level_lock = core::Clamp(settings.level_lock, 0, kMaxLevelLockMask);
}

CheatSettings ClampCheatSettings(const CheatSettings& settings) noexcept
{
    CheatSettings out = settings;
    out.fast_run_speed = core::Clamp(settings.fast_run_speed, runtime::kFastRunSpeedMinPercent,
                                     runtime::kFastRunSpeedMaxPercent);
    out.leveling_speed =
        core::Clamp(settings.leveling_speed, kLevelingSpeedMinPercent, kLevelingSpeedMaxPercent);
    out.zenny_multiplier = ClampCheatMultiplier(settings.zenny_multiplier);
    out.drop_rate_multiplier = ClampCheatMultiplier(settings.drop_rate_multiplier);
    out.item_multiplier = ClampCheatMultiplier(settings.item_multiplier);
    out.fish_multiplier =
        core::Clamp(settings.fish_multiplier, kMinCheatMultiplier, kMaxFishMultiplier);
    out.encounter_rate =
        core::Clamp(settings.encounter_rate, runtime::detail::kEncounterRateMinPercent,
                    runtime::detail::kEncounterRateMaxPercent);
    out.bench_exp_percent =
        core::Clamp(settings.bench_exp_percent, runtime::detail::kBenchExpMinPercent,
                    runtime::detail::kBenchExpMaxPercent);
    ClampCombatScalingSettings(out, settings);
    ClampEconomyAndModeSettings(out, settings);
    return out;
}
} // namespace

void CCheats::SetSettings(const CheatSettings& settings) noexcept
{
    m_settings = ClampCheatSettings(settings);
    if (m_hardcore_locked)
    {
        Disable();
        return;
    }
    if (m_apply != nullptr)
    {
        m_apply(Frame());
    }
    m_enabled = !(m_settings == NeutralCheatSettings()) || m_rng_mode != 0 ||
                m_restore_party_pending || m_max_zenny_pending;
}

void CCheats::BindSortPersistence(LoadSortOrdersFn load_fn, PollSortOrdersFn poll_fn,
                                  std::filesystem::path settings_file,
                                  runtime::Settings* target_settings)
{
    m_load_sort_orders = load_fn;
    m_poll_sort_orders = poll_fn;
    m_settings_file = std::move(settings_file);
    m_target_settings = target_settings;
    if (m_load_sort_orders != nullptr && m_target_settings != nullptr)
    {
        m_load_sort_orders(m_target_settings->sort_orders);
    }
}

namespace
{
void PollAndPersistSortOrders(CCheats::PollSortOrdersFn poll_fn,
                              const std::filesystem::path& settings_file,
                              runtime::Settings* target_settings)
{
    if (poll_fn == nullptr)
    {
        return;
    }
    std::array<int, runtime::kMaxSortLists> orders = kDefaultSortOrders;
    if (!poll_fn(orders))
    {
        return;
    }
    if (target_settings != nullptr)
    {
        target_settings->sort_orders = orders;
    }
    if (!settings_file.empty())
    {
        (void)SaveSortOrders(settings_file, orders);
    }
}
} // namespace

void CCheats::BeforeFrame()
{
    if (m_hardcore_locked)
    {
        Disable();
        return;
    }
    runtime::CheatFrame frame = Frame();
    frame.restore_party = std::exchange(m_restore_party_pending, false);
    frame.max_currency = std::exchange(m_max_zenny_pending, false);
    if (m_apply != nullptr)
    {
        m_apply(frame);
    }
    PollAndPersistSortOrders(m_poll_sort_orders, m_settings_file, m_target_settings);
    if (m_settings == NeutralCheatSettings() && m_rng_mode == 0)
    {
        m_enabled = false;
    }
}

void CCheats::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (ctx.before_step)
    {
        BeforeFrame();
    }
}

void CCheats::OnSettings(const runtime::Settings& settings)
{
    m_rng_mode = m_hardcore_locked ? 0
                                   : core::Clamp(static_cast<int>(settings.rng_mode), 0,
                                                 runtime::detail::kMaxRngMode);
    CheatSettings next = settings.cheats;
    next.debug_noclip = settings.debug_noclip || settings.cheats.debug_noclip;
    SetSettings(next);
}

int NextCheatMultiplier(int current) noexcept
{
    constexpr std::array<int, 7> kSteps = {1, 2, 5, 10, 25, 50, 100};
    for (std::size_t i = 0U; i < kSteps.size(); ++i)
    {
        if (kSteps[i] == current)
        {
            return kSteps[(i + 1U) % kSteps.size()];
        }
    }
    return 1;
}

int NextLevelingSpeed(int current) noexcept
{
    constexpr std::array<int, 11> kSteps = {50, 75, 100, 125, 150, 175, 200, 250, 300, 500, 1000};
    for (std::size_t i = 0U; i < kSteps.size(); ++i)
    {
        if (kSteps[i] == current)
        {
            return kSteps[(i + 1U) % kSteps.size()];
        }
    }
    return kLevelingSpeedNeutralPercent;
}

} // namespace engine
