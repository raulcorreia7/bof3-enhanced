#include "game/qol/qol_system.h"

#include "game/qol/auto_battle.h"
#include "game/qol/hud.h"

namespace bof3
{

QolSystem& QolSystem::Instance() noexcept
{
    static QolSystem s_instance;
    return s_instance;
}

void QolSystem::Reset() noexcept
{
    QolResetTelemetry();
}

void QolSystem::SetDesertDirectionsHandler(DesertDirectionsFn handler) noexcept
{
    m_desert_directions_fn = handler;
}

void QolSystem::ApplyFieldConfig(const QolSystemConfig& config) const noexcept
{
    SetDesertCompass(config.desert_compass);
    ReconcileDesertDirections(config.desert_directions);
}

void QolSystem::SetDesertCompass(bool enabled) noexcept
{
    QolSetDesertCompass(enabled ? 1 : 0);
}

bool QolSystem::DesertCompassEnabled() noexcept
{
    return QolDesertCompassEnabled() != 0;
}

void QolSystem::ReconcileDesertDirections(bool enabled) const noexcept
{
    if (m_desert_directions_fn != nullptr)
    {
        m_desert_directions_fn(enabled);
    }
}

void QolSystem::PrepareWhelpBattle() noexcept
{
    ::PrepareWhelpBattle();
}

bool QolSystem::AtBattleEntrance() noexcept
{
    return ::AtBattleEntrance();
}

unsigned QolSystem::CommandRound() noexcept
{
    return ::CommandRound();
}

bool QolSystem::CanAutoBattle() noexcept
{
    return ::CanAutoBattle();
}

bool QolSystem::StartAutoBattle() noexcept
{
    return ::StartAutoBattle();
}

bool QolSystem::FortifyEncounter(unsigned percent) noexcept
{
    return ::FortifyEncounter(percent);
}

bool QolSystem::ReadBattleInspect(QolBattleInspect& out) noexcept
{
    return QolReadBattleInspect(&out) != 0;
}

bool QolSystem::ReadFieldTelemetry(QolFieldTelemetry& out) noexcept
{
    return QolReadFieldTelemetry(&out) != 0;
}

bool QolSystem::ReadCompletion(QolCompletion& out) noexcept
{
    return QolReadCompletion(&out) != 0;
}

bool QolSystem::PollMasterAlert(QolMasterAlert& out) noexcept
{
    return QolPollMasterAlert(&out) != 0;
}

int QolSystem::FormatPanel(char lines[kQolPanelLines][kQolPanelLineBytes]) noexcept
{
    return QolFormatPanel(lines);
}

} // namespace bof3
