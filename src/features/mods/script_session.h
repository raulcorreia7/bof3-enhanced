#pragma once

#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"

#include <cstddef>
#include <cstdint>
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

class ScriptSession final : public modding::v1::IModActions
{
public:
    explicit ScriptSession(const modding::v1::ScriptBridge& bridge,
                           std::shared_ptr<ui::LocalizationLayers> localization = nullptr);
    ~ScriptSession() override;
    ScriptSession(const ScriptSession&) = delete;
    ScriptSession& operator=(const ScriptSession&) = delete;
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
    void PublishText(const ModManager& manager) const;
    void Changes(ModManager& manager);
    bool Add(modding::v1::CModRuntime& next, ModManager& manager, std::size_t index,
             std::uint32_t seed);
    const modding::v1::ScriptBridge& m_bridge;
    std::shared_ptr<ui::LocalizationLayers> m_localization;
    std::vector<modding::v1::HookSpec> m_specs;
    modding::v1::CModRuntime m_runtime;
    std::vector<modding::v1::DrawCommand> m_draw;
    std::string m_toast;
    std::int64_t m_toast_until = 0;
    std::int64_t m_tick = 0;
    std::uint16_t m_buttons = 0;
    int m_mode = -1;
};
}
