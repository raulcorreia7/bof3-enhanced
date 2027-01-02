#include "engine/cheats/cheats.h"

#include "engine/core/math/math.h"
#include "engine/features/feature_registry.h"
#include "engine/features/registry.h"
#include "engine/scaling/formulas.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "sdk/runtime/gameplay.h"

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
    return core::math::Clamp(value, kMinCheatMultiplier, kMaxCheatMultiplier);
}

std::uint16_t TurboConfirm::Apply(std::uint16_t port1, bool enabled, std::int64_t frame,
                                  std::uint16_t confirm_mask) noexcept
{
    if (!enabled || (port1 & confirm_mask) == 0U)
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
        return static_cast<std::uint16_t>(port1 & static_cast<std::uint16_t>(~confirm_mask));
    }
    return port1;
}

std::uint16_t VictoryInputGuard::Apply(std::uint16_t raw_port1, bool in_victory, int ui_step,
                                       int ui_mode, std::uint16_t confirm_mask) noexcept
{
    if (!in_victory || confirm_mask == 0U)
    {
        Reset();
        return raw_port1;
    }
    constexpr int kStageShift = 8;
    constexpr int kExpStep = 0;
    constexpr int kExpWaitMode = 2;
    constexpr int kRewardsStep = 2;
    constexpr int kRewardsPreMode = 0;
    constexpr int kRewardsWaitMode = 1;
    const int stage = (ui_step << kStageShift) | (ui_mode & kMaxLevelLockMask);
    if (!active || stage != last_stage)
    {
        active = true;
        last_stage = stage;
        require_release = true;
    }
    // Retail battle_victory.c checks g_PadStates[0].held != 0 (any button), which under
    // fast-cd-load causes a single tap or held direction/shoulder to blow past EXP and loot.
    // On static wait panels, restrict input to the mapped Confirm action and require a fresh press.
    const bool is_static_wait =
        (ui_step == kExpStep && ui_mode == kExpWaitMode) ||
        (ui_step == kRewardsStep && (ui_mode == kRewardsPreMode || ui_mode == kRewardsWaitMode));
    const std::uint16_t filtered =
        is_static_wait ? static_cast<std::uint16_t>(raw_port1 & confirm_mask) : raw_port1;
    if (require_release)
    {
        if ((raw_port1 & confirm_mask) == 0U && (!is_static_wait ? raw_port1 == 0U : true))
        {
            require_release = false;
        }
        return 0U;
    }
    return filtered;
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
    out.enemy_action_tickets = s.enemy_action_tickets;
    out.enemy_ticket_attackers = s.enemy_ticket_attackers;
    out.enemy_ticket_aoe = s.enemy_ticket_aoe;
    out.enemy_ticket_support = s.enemy_ticket_support;
    out.enemy_ticket_defend = s.enemy_ticket_defend;
    out.enemy_ticket_anti_dogpile = s.enemy_ticket_anti_dogpile;
    out.enemy_ticket_allow_examine = s.enemy_ticket_allow_examine;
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

runtime::CheatFrame CheatSystem::Frame() const noexcept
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
    neutral.world_tier = scaling::kWorldTierNeutral;
    neutral.dragon_trial_director = runtime::kDirectorOff;
    neutral.enemy_action_tickets = runtime::kEnemyTicketModeOff;
    neutral.enemy_ticket_anti_dogpile = false;
    neutral.enemy_ticket_allow_examine = false;
    return neutral;
}

void ClampCombatScalingSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.battle_regen_percent =
        core::math::Clamp(settings.battle_regen_percent, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.magic_int_scaling =
        core::math::Clamp(settings.magic_int_scaling, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.healing_int_scaling =
        core::math::Clamp(settings.healing_int_scaling, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.skill_pwr_scaling =
        core::math::Clamp(settings.skill_pwr_scaling, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.crit_agi_scaling =
        core::math::Clamp(settings.crit_agi_scaling, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.turn_speed_scaling =
        core::math::Clamp(settings.turn_speed_scaling, runtime::kCombatScalingMinPercent,
                          runtime::kCombatScalingMaxPercent);
    out.spell_crit_percent = core::math::Clamp(
        settings.spell_crit_percent, scaling::kSpellCritPercentMin, scaling::kSpellCritPercentMax);
    const scaling::DifficultyScalingState diff = scaling::NormalizeDifficultyScalingState({
        .mode = settings.difficulty_scaling_mode,
        .world_tier = settings.world_tier,
        .director = settings.dragon_trial_director,
        .monster_level_scaling = settings.monster_level_scaling,
        .monster_level_offset = settings.monster_level_offset,
        .monster_level_target = settings.monster_level_target,
    });
    out.difficulty_scaling_mode = diff.mode;
    out.world_tier = diff.world_tier;
    out.dragon_trial_director = diff.director;
    out.monster_level_scaling = diff.monster_level_scaling;
    out.monster_level_offset = diff.monster_level_offset;
    out.monster_level_target = diff.monster_level_target;
}

void ClampEconomyAndModeSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.learn_rate_mode = core::math::Clamp(settings.learn_rate_mode, 0, kMaxLearnRateMode);
    out.steal_rate_mode = core::math::Clamp(settings.steal_rate_mode, 0, kMaxStealRateMode);
    out.escape_rate_mode = core::math::Clamp(settings.escape_rate_mode, 0, kMaxEscapeRateMode);
    out.learn_rate_percent = core::math::Clamp(
        settings.learn_rate_percent, scaling::kRatePercentMin, scaling::kLearnRatePercentMax);
    out.steal_rate_percent = core::math::Clamp(
        settings.steal_rate_percent, scaling::kRatePercentMin, scaling::kStealRatePercentMax);
    out.escape_rate_percent = core::math::Clamp(
        settings.escape_rate_percent, scaling::kRatePercentMin, scaling::kEscapeRatePercentMax);
    out.scaling_curve = core::math::Clamp(settings.scaling_curve, 0, scaling::kMaxScaleCurve);
    out.enemy_pack_scaling = core::math::Clamp(settings.enemy_pack_scaling, scaling::kEnemyPackOff,
                                               scaling::kMaxEnemyPackScaling);
    out.boss_scaling_mode = core::math::Clamp(
        settings.boss_scaling_mode, scaling::kBossScalingNative, scaling::kMaxBossScalingMode);
    out.max_level =
        core::math::Clamp(settings.max_level, scaling::kMaxLevelRetail, scaling::kMaxLevelUnlocked);
    out.master_penalty_mode =
        core::math::Clamp(settings.master_penalty_mode, 0, kMaxMasterPenaltyMode);
    out.master_level_mode = core::math::Clamp(settings.master_level_mode, 0, kMaxMasterLevelMode);
    out.post_battle_recovery =
        core::math::Clamp(settings.post_battle_recovery, 0, kMaxPostBattleRecovery);
    out.field_step_regen = core::math::Clamp(settings.field_step_regen, runtime::kFieldStepRegenOff,
                                             runtime::kFieldStepRegenCustom);
    out.field_step_regen_percent =
        core::math::Clamp(settings.field_step_regen_percent, runtime::kFieldStepRegenPercentMin,
                          runtime::kFieldStepRegenPercentMax);
    out.ap_cost_percent =
        core::math::Clamp(settings.ap_cost_percent, kApCostPercentMin, kApCostPercentMax);
    out.dragon_ap_percent =
        core::math::Clamp(settings.dragon_ap_percent, kApCostPercentMin, kApCostPercentMax);
    out.shop_buy_percent = core::math::Clamp(
        settings.shop_buy_percent, scaling::kShopPricePercentMin, scaling::kShopPricePercentMax);
    out.party_change_anywhere = core::math::Clamp(
        settings.party_change_anywhere, runtime::kPartyChangeOff, runtime::kMaxPartyChangeMode);
    out.shop_sell_percent = core::math::Clamp(
        settings.shop_sell_percent, scaling::kShopPricePercentMin, scaling::kShopPricePercentMax);
    out.fairy_speed =
        core::math::Clamp(settings.fairy_speed, scaling::kFairySpeedMin, scaling::kFairySpeedMax);
    out.fishing_tension_mode =
        core::math::Clamp(settings.fishing_tension_mode, 0, kMaxFishingTensionMode);
    out.desert_water_mode = core::math::Clamp(settings.desert_water_mode, 0, kMaxDesertWaterMode);
    out.level_lock = core::math::Clamp(settings.level_lock, 0, kMaxLevelLockMask);
}

CheatSettings ClampCheatSettings(const CheatSettings& settings) noexcept
{
    CheatSettings out = settings;
    out.fast_run_speed =
        core::math::Clamp(settings.fast_run_speed, runtime::kFastRunSpeedMinPercent,
                          runtime::kFastRunSpeedMaxPercent);
    out.leveling_speed = core::math::Clamp(settings.leveling_speed, kLevelingSpeedMinPercent,
                                           kLevelingSpeedMaxPercent);
    out.zenny_multiplier = ClampCheatMultiplier(settings.zenny_multiplier);
    out.drop_rate_multiplier = ClampCheatMultiplier(settings.drop_rate_multiplier);
    out.item_multiplier = ClampCheatMultiplier(settings.item_multiplier);
    out.fish_multiplier =
        core::math::Clamp(settings.fish_multiplier, kMinCheatMultiplier, kMaxFishMultiplier);
    out.encounter_rate =
        core::math::Clamp(settings.encounter_rate, scaling::kEncounterRateMinPercent,
                          scaling::kEncounterRateMaxPercent);
    out.bench_exp_percent = core::math::Clamp(
        settings.bench_exp_percent, scaling::kBenchExpMinPercent, scaling::kBenchExpMaxPercent);
    ClampCombatScalingSettings(out, settings);
    ClampEconomyAndModeSettings(out, settings);
    return out;
}
} // namespace

void CheatSystem::SetSettings(const CheatSettings& settings) noexcept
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
                m_restore_party_pending || m_max_currency_pending;
}

void CheatSystem::BindSortPersistence(LoadSortOrdersFn load_fn, PollSortOrdersFn poll_fn,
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
void PollAndPersistSortOrders(CheatSystem::PollSortOrdersFn poll_fn,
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

void CheatSystem::BeforeFrame()
{
    if (m_hardcore_locked)
    {
        Disable();
        return;
    }
    runtime::CheatFrame frame = Frame();
    frame.restore_party = std::exchange(m_restore_party_pending, false);
    frame.max_currency = std::exchange(m_max_currency_pending, false);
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

void CheatSystem::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (ctx.before_step)
    {
        BeforeFrame();
    }
}

void CheatSystem::OnSettings(const runtime::Settings& settings)
{
    m_rng_mode = m_hardcore_locked ? 0
                                   : core::math::Clamp(static_cast<int>(settings.rng_mode), 0,
                                                       scaling::kMaxRngMode);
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
