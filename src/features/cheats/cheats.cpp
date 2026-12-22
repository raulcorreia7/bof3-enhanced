#include "features/cheats/cheats.h"

#include "base/math.h"
#include "engine/settings/options.h"
#include "features/registry.h"
#include "runtime/gameplay.h"
#include "runtime/scaling_math.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <utility>

namespace engine
{

namespace
{
constexpr int kMaxLearnRateMode = 3;
constexpr int kMaxStealRateMode = 4;
constexpr int kMaxEscapeRateMode = 2;
constexpr int kMaxMasterPenaltyMode = 2;
constexpr int kMaxMasterLevelMode = 2;
constexpr int kMaxPostBattleRecovery = 3;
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

machine::CheatFrame CCheats::Frame() const noexcept
{
    return {
        .no_random_encounters = m_settings.no_random_encounters,
        .fast_run = m_settings.fast_run,
        .fast_run_speed_percent = m_settings.fast_run_speed,
        .leveling_speed = m_settings.leveling_speed,
        .currency_multiplier = m_settings.zenny_multiplier,
        .drop_rate_multiplier = m_settings.drop_rate_multiplier,
        .item_multiplier = m_settings.item_multiplier,
        .fish_multiplier = m_settings.fish_multiplier,
        .encounter_rate_percent = m_settings.encounter_rate,
        .bench_exp_percent = m_settings.bench_exp_percent,
        .learn_rate_mode = m_settings.learn_rate_mode,
        .steal_rate_mode = m_settings.steal_rate_mode,
        .escape_rate_mode = m_settings.escape_rate_mode,
        .master_penalty_mode = m_settings.master_penalty_mode,
        .master_level_mode = m_settings.master_level_mode,
        .post_battle_recovery = m_settings.post_battle_recovery,
        .battle_regen_percent = m_settings.battle_regen_percent,
        .magic_int_scaling = m_settings.magic_int_scaling,
        .healing_int_scaling = m_settings.healing_int_scaling,
        .skill_pwr_scaling = m_settings.skill_pwr_scaling,
        .crit_agi_scaling = m_settings.crit_agi_scaling,
        .turn_speed_scaling = m_settings.turn_speed_scaling,
        .monster_level_scaling = m_settings.monster_level_scaling,
        .monster_level_offset = m_settings.monster_level_offset,
        .monster_level_target = m_settings.monster_level_target,
        .field_step_regen = m_settings.field_step_regen,
        .field_step_regen_percent = m_settings.field_step_regen_percent,
        .ap_cost_percent = m_settings.ap_cost_percent,
        .dragon_ap_percent = m_settings.dragon_ap_percent,
        .shop_buy_percent = m_settings.shop_buy_percent,
        .shop_sell_percent = m_settings.shop_sell_percent,
        .fairy_speed = m_settings.fairy_speed,
        .fishing_tension_mode = m_settings.fishing_tension_mode,
        .desert_water_mode = m_settings.desert_water_mode,
        .always_run = m_settings.always_run,
        .always_sort = m_settings.always_sort,
        .second_wind = m_settings.second_wind,
        .shared_training = m_settings.shared_training,
        .keep_fishing_lure = m_settings.keep_fishing_lure,
        .master_learn_all = m_settings.master_learn_all,
        .free_skill_notes = m_settings.free_skill_notes,
        .uncapped_damage = m_settings.uncapped_damage,
        .magic_int_boost = m_settings.magic_int_boost,
        .desert_compass = m_settings.desert_compass,
        .level_lock = static_cast<std::uint32_t>(m_settings.level_lock),
    };
}

namespace
{
CheatSettings NeutralCheatSettings() noexcept
{
    CheatSettings neutral{};
    neutral.leveling_speed = kLevelingSpeedNeutralPercent;
    neutral.monster_level_scaling = machine::kAreaScalingOff;
    neutral.monster_level_offset = machine::kAreaScalingOffsetDefault;
    neutral.monster_level_target = 0;
    return neutral;
}

void ClampCombatScalingSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.battle_regen_percent =
        core::Clamp(settings.battle_regen_percent, machine::kCombatScalingMinPercent,
                    machine::kCombatScalingMaxPercent);
    out.magic_int_scaling =
        core::Clamp(settings.magic_int_scaling, machine::kCombatScalingMinPercent,
                    machine::kCombatScalingMaxPercent);
    out.healing_int_scaling =
        core::Clamp(settings.healing_int_scaling, machine::kCombatScalingMinPercent,
                    machine::kCombatScalingMaxPercent);
    out.skill_pwr_scaling =
        core::Clamp(settings.skill_pwr_scaling, machine::kCombatScalingMinPercent,
                    machine::kCombatScalingMaxPercent);
    out.crit_agi_scaling = core::Clamp(settings.crit_agi_scaling, machine::kCombatScalingMinPercent,
                                       machine::kCombatScalingMaxPercent);
    out.turn_speed_scaling =
        core::Clamp(settings.turn_speed_scaling, machine::kCombatScalingMinPercent,
                    machine::kCombatScalingMaxPercent);
    out.monster_level_scaling = core::Clamp(settings.monster_level_scaling,
                                            machine::kAreaScalingOff, machine::kAreaScalingCustom);
    out.monster_level_offset =
        core::Clamp(settings.monster_level_offset, machine::kAreaScalingOffsetMin,
                    machine::kAreaScalingOffsetMax);
    out.monster_level_target =
        core::Clamp(settings.monster_level_target, machine::kAreaScalingTargetMin,
                    machine::kAreaScalingTargetMax);
}

void ClampEconomyAndModeSettings(CheatSettings& out, const CheatSettings& settings) noexcept
{
    out.learn_rate_mode = core::Clamp(settings.learn_rate_mode, 0, kMaxLearnRateMode);
    out.steal_rate_mode = core::Clamp(settings.steal_rate_mode, 0, kMaxStealRateMode);
    out.escape_rate_mode = core::Clamp(settings.escape_rate_mode, 0, kMaxEscapeRateMode);
    out.master_penalty_mode = core::Clamp(settings.master_penalty_mode, 0, kMaxMasterPenaltyMode);
    out.master_level_mode = core::Clamp(settings.master_level_mode, 0, kMaxMasterLevelMode);
    out.post_battle_recovery =
        core::Clamp(settings.post_battle_recovery, 0, kMaxPostBattleRecovery);
    out.field_step_regen = core::Clamp(settings.field_step_regen, machine::kFieldStepRegenOff,
                                       machine::kFieldStepRegenCustom);
    out.field_step_regen_percent =
        core::Clamp(settings.field_step_regen_percent, machine::kFieldStepRegenPercentMin,
                    machine::kFieldStepRegenPercentMax);
    out.ap_cost_percent =
        core::Clamp(settings.ap_cost_percent, kApCostPercentMin, kApCostPercentMax);
    out.dragon_ap_percent =
        core::Clamp(settings.dragon_ap_percent, kApCostPercentMin, kApCostPercentMax);
    out.shop_buy_percent =
        core::Clamp(settings.shop_buy_percent, machine::scaling::kShopPricePercentMin,
                    machine::scaling::kShopPricePercentMax);
    out.shop_sell_percent =
        core::Clamp(settings.shop_sell_percent, machine::scaling::kShopPricePercentMin,
                    machine::scaling::kShopPricePercentMax);
    out.fairy_speed = core::Clamp(settings.fairy_speed, machine::scaling::kFairySpeedMin,
                                  machine::scaling::kFairySpeedMax);
    out.fishing_tension_mode =
        core::Clamp(settings.fishing_tension_mode, 0, kMaxFishingTensionMode);
    out.desert_water_mode = core::Clamp(settings.desert_water_mode, 0, kMaxDesertWaterMode);
    out.level_lock = core::Clamp(settings.level_lock, 0, kMaxLevelLockMask);
}

CheatSettings ClampCheatSettings(const CheatSettings& settings) noexcept
{
    CheatSettings out = settings;
    out.fast_run_speed = core::Clamp(settings.fast_run_speed, machine::kFastRunSpeedMinPercent,
                                     machine::kFastRunSpeedMaxPercent);
    out.leveling_speed =
        core::Clamp(settings.leveling_speed, kLevelingSpeedMinPercent, kLevelingSpeedMaxPercent);
    out.zenny_multiplier = ClampCheatMultiplier(settings.zenny_multiplier);
    out.drop_rate_multiplier = ClampCheatMultiplier(settings.drop_rate_multiplier);
    out.item_multiplier = ClampCheatMultiplier(settings.item_multiplier);
    out.fish_multiplier =
        core::Clamp(settings.fish_multiplier, kMinCheatMultiplier, kMaxFishMultiplier);
    out.encounter_rate =
        core::Clamp(settings.encounter_rate, machine::scaling::kEncounterRateMinPercent,
                    machine::scaling::kEncounterRateMaxPercent);
    out.bench_exp_percent =
        core::Clamp(settings.bench_exp_percent, machine::scaling::kBenchExpMinPercent,
                    machine::scaling::kBenchExpMaxPercent);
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
    m_enabled =
        !(m_settings == NeutralCheatSettings()) || m_restore_party_pending || m_max_zenny_pending;
}

void CCheats::BindSortPersistence(LoadSortOrdersFn load_fn, PollSortOrdersFn poll_fn,
                                  std::filesystem::path settings_file,
                                  engine::Settings* target_settings)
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

void CCheats::BeforeFrame()
{
    if (m_hardcore_locked)
    {
        Disable();
        return;
    }
    machine::CheatFrame frame = Frame();
    frame.restore_party = std::exchange(m_restore_party_pending, false);
    frame.max_currency = std::exchange(m_max_zenny_pending, false);
    if (m_apply != nullptr)
    {
        m_apply(frame);
    }
    if (m_poll_sort_orders != nullptr)
    {
        std::array<int, machine::kMaxSortLists> orders = kDefaultSortOrders;
        if (m_poll_sort_orders(orders))
        {
            if (m_target_settings != nullptr)
            {
                m_target_settings->sort_orders = orders;
            }
            if (!m_settings_file.empty())
            {
                (void)SaveSortOrders(m_settings_file, orders);
            }
        }
    }
    if (m_settings == NeutralCheatSettings())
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

void CCheats::OnSettings(const engine::Settings& settings)
{
    SetSettings(settings.cheats);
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
