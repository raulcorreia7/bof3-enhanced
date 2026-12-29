#pragma once

#include "engine/features/feature_registry.h"
#include "engine/settings/cheat_settings.h" // IWYU pragma: export
#include "sdk/runtime/gameplay.h"

#include <cstdint>
#include <filesystem>
#include <span>

namespace runtime
{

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
                                      std::uint16_t confirm_mask) noexcept;
};

struct VictoryInputGuard
{
    bool active = false;
    bool require_release = false;
    int last_stage = -1;

    void Reset() noexcept
    {
        active = false;
        require_release = false;
        last_stage = -1;
    }

    [[nodiscard]] std::uint16_t Apply(std::uint16_t raw_port1, bool in_victory, int ui_step,
                                      int ui_mode, std::uint16_t confirm_mask) noexcept;
};

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

class CheatSystem final : public IFeature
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
        m_max_currency_pending = false;
    }

    void SetRngMode(int mode) noexcept
    {
        m_rng_mode = (mode >= 0 && mode <= scaling::kMaxRngMode) ? mode : 0;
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

    void RequestMaxCurrency() noexcept
    {
        if (m_hardcore_locked)
        {
            return;
        }
        m_max_currency_pending = true;
        m_enabled = true;
    }

    void RequestMaxZenny() noexcept { RequestMaxCurrency(); }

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
    bool m_max_currency_pending = false;
};

[[nodiscard]] int NextCheatMultiplier(int current) noexcept;
[[nodiscard]] int NextLevelingSpeed(int current) noexcept;

} // namespace runtime
