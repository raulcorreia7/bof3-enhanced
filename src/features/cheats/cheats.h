#pragma once

#include "features/registry.h"
#include "runtime/gameplay.h"

#include <cstdint>
#include <filesystem>
#include <span>

namespace runtime
{

inline constexpr int kMinCheatMultiplier = runtime::detail::kMinCheatMultiplier;
inline constexpr int kMaxCheatMultiplier = runtime::detail::kMaxCheatMultiplier;
inline constexpr int kMaxFishMultiplier = runtime::detail::kMaxFishMultiplier;
inline constexpr int kApCostPercentMin = runtime::detail::kApCostPercentMin;
inline constexpr int kApCostPercentMax = runtime::detail::kApCostPercentMax;
inline constexpr int kApCostPercentDefault = runtime::detail::kApCostPercentDefault;
inline constexpr int kApCostPercentStep = runtime::detail::kApCostPercentStep;
inline constexpr int kLevelingSpeedMinPercent = runtime::detail::kLevelingSpeedMinPercent;
inline constexpr int kLevelingSpeedMaxPercent = runtime::detail::kLevelingSpeedMaxPercent;
inline constexpr int kLevelingSpeedStepPercent = runtime::detail::kLevelingSpeedStepPercent;
inline constexpr int kLevelingSpeedNeutralPercent = runtime::detail::kLevelingSpeedNeutralPercent;
inline constexpr int kLevelingSpeedDefaultPercent = runtime::detail::kLevelingSpeedDefaultPercent;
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
    int fast_run_speed = runtime::kFastRunSpeedDefaultPercent;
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
    int learn_rate_percent = runtime::detail::kRatePercentDefault;
    int steal_rate_percent = runtime::detail::kRatePercentDefault;
    int escape_rate_percent = runtime::detail::kRatePercentDefault;
    int scaling_curve = 0;
    bool overdrive_scaling = false;
    int enemy_pack_scaling = runtime::detail::kEnemyPackDefault;
    int boss_scaling_mode = runtime::detail::kBossScalingNative;
    int max_level = runtime::detail::kMaxLevelRetail;
    int master_penalty_mode = 0;
    int master_level_mode = 0;
    int post_battle_recovery = runtime::kPostBattleRecoveryOff;
    int battle_regen_percent = 0;
    int magic_int_scaling = 0;
    int healing_int_scaling = 0;
    int skill_pwr_scaling = 0;
    int crit_agi_scaling = 0;
    int turn_speed_scaling = 0;
    int spell_crit_percent = 0;
    int difficulty_scaling_mode = runtime::kDifficultyModeOff;
    int monster_level_scaling = runtime::kAreaScalingDefault;
    int monster_level_offset = runtime::kAreaScalingOffsetDefault;
    int monster_level_target = 0;
    int world_tier = runtime::detail::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int field_step_regen = runtime::kFieldStepRegenDefault;
    int field_step_regen_percent = runtime::kFieldStepRegenDefaultPercent;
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
    bool desert_compass = false;
    bool debug_noclip = false;
    int party_change_anywhere = runtime::kPartyChangeOff;
    int level_lock = 0;

    [[nodiscard]] constexpr bool operator==(const CheatSettings&) const noexcept = default;
};

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

class CCheats final : public IFeature
{
public:
    using ApplyFn = void (*)(const runtime::CheatFrame& frame);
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
        m_rng_mode = 0;
        if (m_apply != nullptr)
        {
            m_apply({});
        }
        m_enabled = false;
        m_restore_party_pending = false;
        m_max_zenny_pending = false;
    }

    void SetRngMode(int mode) noexcept
    {
        m_rng_mode = (mode >= 0 && mode <= runtime::detail::kMaxRngMode) ? mode : 0;
    }

    [[nodiscard]] int RngMode() const noexcept { return m_rng_mode; }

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
                             runtime::Settings* target_settings);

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

    void OnSettings(const runtime::Settings& settings) override;

private:
    [[nodiscard]] runtime::CheatFrame Frame() const noexcept;

    ApplyFn m_apply = nullptr;
    LoadSortOrdersFn m_load_sort_orders = nullptr;
    PollSortOrdersFn m_poll_sort_orders = nullptr;
    std::filesystem::path m_settings_file;
    runtime::Settings* m_target_settings = nullptr;
    CheatSettings m_settings{};
    int m_rng_mode = 0;
    bool m_enabled = false;
    bool m_hardcore_locked = false;
    bool m_restore_party_pending = false;
    bool m_max_zenny_pending = false;
};

[[nodiscard]] int NextCheatMultiplier(int current) noexcept;
[[nodiscard]] int NextLevelingSpeed(int current) noexcept;

} // namespace engine
