#pragma once

#include "features/registry.h"
#include "runtime/gameplay.h"

#include <cstdint>
#include <filesystem>
#include <span>

namespace engine
{

inline constexpr int kMinCheatMultiplier = machine::scaling::kMinCheatMultiplier;
inline constexpr int kMaxCheatMultiplier = machine::scaling::kMaxCheatMultiplier;
inline constexpr int kMaxFishMultiplier = machine::scaling::kMaxFishMultiplier;
inline constexpr int kApCostPercentMin = machine::scaling::kApCostPercentMin;
inline constexpr int kApCostPercentMax = machine::scaling::kApCostPercentMax;
inline constexpr int kApCostPercentDefault = machine::scaling::kApCostPercentDefault;
inline constexpr int kApCostPercentStep = machine::scaling::kApCostPercentStep;
inline constexpr int kLevelingSpeedMinPercent = machine::scaling::kLevelingSpeedMinPercent;
inline constexpr int kLevelingSpeedMaxPercent = machine::scaling::kLevelingSpeedMaxPercent;
inline constexpr int kLevelingSpeedStepPercent = machine::scaling::kLevelingSpeedStepPercent;
inline constexpr int kLevelingSpeedNeutralPercent = machine::scaling::kLevelingSpeedNeutralPercent;
inline constexpr int kLevelingSpeedDefaultPercent = machine::scaling::kLevelingSpeedDefaultPercent;
inline constexpr std::uint32_t kTurboConfirmDelayFrames = 12U;

struct TurboConfirm
{
    std::int64_t last_frame = -1;
    std::uint32_t held_frames = 0U;

    void Reset() noexcept
    {
        last_frame = -1;
        held_frames = 0U;
    }

    [[nodiscard]] std::uint16_t Apply(std::uint16_t port1, bool enabled, std::int64_t frame,
                                      std::uint16_t confirm_bit) noexcept;
};

struct CheatSettings
{
    bool no_random_encounters = false;
    bool fast_run = false;
    int fast_run_speed = machine::kFastRunSpeedDefaultPercent;
    int leveling_speed = kLevelingSpeedDefaultPercent;
    int zenny_multiplier = 1;
    int drop_rate_multiplier = 1;
    int item_multiplier = 1;
    int fish_multiplier = 1;
    int encounter_rate = 100;
    int bench_exp_percent = 0;
    int learn_rate_mode = 0;
    int steal_rate_mode = 0;
    int escape_rate_mode = 0;
    int master_penalty_mode = 0;
    int master_level_mode = 0;
    int post_battle_recovery = 0;
    int battle_regen_percent = 0;
    int magic_int_scaling = 0;
    int healing_int_scaling = 0;
    int skill_pwr_scaling = 0;
    int crit_agi_scaling = 0;
    int turn_speed_scaling = 0;
    int monster_level_scaling = machine::kAreaScalingDefault;
    int monster_level_offset = machine::kAreaScalingOffsetDefault;
    int monster_level_target = 0;
    int field_step_regen = 0;
    int field_step_regen_percent = 0;
    int ap_cost_percent = 100;
    int dragon_ap_percent = 100;
    int shop_buy_percent = 100;
    int shop_sell_percent = 100;
    int fairy_speed = 1;
    int fishing_tension_mode = 0;
    int desert_water_mode = 0;
    bool always_run = false;
    bool always_sort = false;
    bool second_wind = false;
    bool shared_training = false;
    bool keep_fishing_lure = false;
    bool master_learn_all = false;
    bool free_skill_notes = false;
    bool uncapped_damage = false;
    bool magic_int_boost = false;
    bool desert_compass = false;
    int level_lock = 0;

    [[nodiscard]] constexpr bool operator==(const CheatSettings&) const noexcept = default;
};

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

class CCheats final : public IFeature
{
public:
    using ApplyFn = void (*)(const machine::CheatFrame& frame);
    using LoadSortOrdersFn = void (*)(std::span<const int> orders);
    using PollSortOrdersFn = bool (*)(std::span<int> out);

    [[nodiscard]] std::string_view Name() const noexcept override { return "cheats"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override
    {
        if (!m_hardcore_locked)
        {
            m_enabled = true;
        }
    }

    void Disable() override
    {
        if (m_apply != nullptr)
        {
            m_apply({});
        }
        m_enabled = false;
        m_restore_party_pending = false;
        m_max_zenny_pending = false;
    }

    void SetHardcoreLocked(bool locked) noexcept
    {
        m_hardcore_locked = locked;
        if (m_hardcore_locked)
        {
            Disable();
        }
    }

    [[nodiscard]] bool IsHardcoreLocked() const noexcept { return m_hardcore_locked; }

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    void BindSortPersistence(LoadSortOrdersFn load_fn, PollSortOrdersFn poll_fn,
                             std::filesystem::path settings_file,
                             engine::Settings* target_settings);

    void SetSettings(const CheatSettings& settings) noexcept;

    [[nodiscard]] const CheatSettings& Settings() const noexcept { return m_settings; }

    void RequestRestoreParty() noexcept
    {
        if (m_hardcore_locked)
        {
            return;
        }
        m_restore_party_pending = true;
        m_enabled = true;
    }

    void RequestMaxZenny() noexcept
    {
        if (m_hardcore_locked)
        {
            return;
        }
        m_max_zenny_pending = true;
        m_enabled = true;
    }

    void BeforeFrame();

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const engine::Settings& settings) override;

private:
    [[nodiscard]] machine::CheatFrame Frame() const noexcept;

    ApplyFn m_apply = nullptr;
    LoadSortOrdersFn m_load_sort_orders = nullptr;
    PollSortOrdersFn m_poll_sort_orders = nullptr;
    std::filesystem::path m_settings_file;
    engine::Settings* m_target_settings = nullptr;
    CheatSettings m_settings{};
    bool m_enabled = false;
    bool m_hardcore_locked = false;
    bool m_restore_party_pending = false;
    bool m_max_zenny_pending = false;
};

[[nodiscard]] int NextCheatMultiplier(int current) noexcept;
[[nodiscard]] int NextLevelingSpeed(int current) noexcept;

} // namespace engine
