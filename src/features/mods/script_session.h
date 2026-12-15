#pragma once

#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
class ModManager;

namespace ui
{
class Canvas;
class LocalizationLayers;
}

struct RumbleOutput
{
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    std::uint32_t ms = 0U;
};

[[nodiscard]] RumbleOutput ScaleRumbleIntensity(float low, float high, std::uint32_t ms,
                                                int strength_percent, bool blocked) noexcept;

struct ScriptHostCallbacks
{
    std::function<void(std::uint16_t, std::uint16_t, std::uint32_t)> rumble;
    std::function<int()> rumble_strength;
    std::function<bool()> assists_locked;
    std::function<void(std::string_view, std::string_view)> toast;
};

class ScriptSession final : public modding::v1::IModActions
{
public:
    explicit ScriptSession(const modding::v1::ScriptBridge& bridge,
                           std::shared_ptr<ui::LocalizationLayers> localization = nullptr);
    ~ScriptSession() override;
    ScriptSession(const ScriptSession&) = delete;
    ScriptSession& operator=(const ScriptSession&) = delete;
    void SetHostCallbacks(ScriptHostCallbacks callbacks);
    void Load(ModManager& manager, std::uint32_t seed);
    void Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed);
    void Action(std::string_view id, std::size_t setting);
    void Render(const ui::Canvas& canvas) const;

    [[nodiscard]] bool Visible() const { return !m_draw.empty() || m_toast_until > m_tick; }

private:
    bool LevelLocked(int character) const override;
    void SetLevelLocked(int character, bool locked) override;
    void RestoreParty(int hp_percent, int ap_percent) override;
    void GrantItem(int category, int item, int count) override;
    void SetFlag(int flag, bool value) override;
    [[nodiscard]] modding::v1::VictoryFacts Victory() const override;
    void Message(std::string_view text) override;
    void Log(modding::v1::LogSeverity severity, std::string_view message) override;
    void Cue(std::string_view id) override;
    void Draw(const modding::v1::DrawCommand& command) override;
    void Rumble(float low, float high, std::uint32_t ms) override;
    void PlaySe(int id) override;
    void Toast(std::string_view text, std::string_view style) override;
    [[nodiscard]] bool AssistsLocked() const override;
    void PublishText(const ModManager& manager) const;
    void Changes(ModManager& manager);
    bool Add(modding::v1::CModRuntime& next, ModManager& manager, std::size_t index,
             std::uint32_t seed);
    const modding::v1::ScriptBridge& m_bridge;
    std::shared_ptr<ui::LocalizationLayers> m_localization;
    ScriptHostCallbacks m_callbacks;
    std::vector<modding::v1::HookSpec> m_specs;
    modding::v1::CModRuntime m_runtime;
    std::vector<modding::v1::DrawCommand> m_draw;
    static constexpr std::uint32_t kDefaultToastRgb = 0xFFFFFFU;
    std::string m_toast;
    std::uint32_t m_toast_color = kDefaultToastRgb;
    std::int64_t m_toast_until = 0;
    std::int64_t m_tick = 0;
    std::uint16_t m_buttons = 0;
    int m_mode = -1;
};
}
