#pragma once

#include "game/qol/auto_battle.h"
#include "game/qol/hud.h"

namespace bof3
{

using DesertDirectionsFn = void (*)(bool enabled) noexcept;

struct QolSystemConfig
{
    bool desert_compass = false;
    bool desert_directions = false;
};

// Coordinates AutoBattle, DesertDirections, and QolHud lifecycle and resets.
class QolSystem
{
public:
    static QolSystem& Instance() noexcept;

    static void Reset() noexcept;
    void SetDesertDirectionsHandler(DesertDirectionsFn handler) noexcept;
    void ApplyFieldConfig(const QolSystemConfig& config) const noexcept;
    static void SetDesertCompass(bool enabled) noexcept;
    [[nodiscard]] static bool DesertCompassEnabled() noexcept;
    void ReconcileDesertDirections(bool enabled) const noexcept;

    static void PrepareWhelpBattle() noexcept;
    [[nodiscard]] static bool AtBattleEntrance() noexcept;
    [[nodiscard]] static unsigned CommandRound() noexcept;
    [[nodiscard]] static bool CanAutoBattle() noexcept;
    [[nodiscard]] static bool StartAutoBattle() noexcept;
    [[nodiscard]] static bool FortifyEncounter(unsigned percent) noexcept;

    [[nodiscard]] static bool ReadBattleInspect(QolBattleInspect& out) noexcept;
    [[nodiscard]] static bool ReadFieldTelemetry(QolFieldTelemetry& out) noexcept;
    [[nodiscard]] static bool ReadCompletion(QolCompletion& out) noexcept;
    [[nodiscard]] static bool PollMasterAlert(QolMasterAlert& out) noexcept;
    [[nodiscard]] static int FormatPanel(char lines[kQolPanelLines][kQolPanelLineBytes]) noexcept;

private:
    DesertDirectionsFn m_desert_directions_fn = nullptr;
};

} // namespace bof3
