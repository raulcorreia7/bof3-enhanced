#include "hosts/enhanced/session_mods.h"

namespace runtime
{
struct SessionMods
{
};

void SessionModsDeleter::operator()(SessionMods* ptr) const noexcept
{
    delete ptr;
}

bool OpenSessionMods(Session& /*app*/, const std::filesystem::path& /*exe_dir*/,
                     const std::filesystem::path& /*settings_dir*/)
{
    return true;
}

void AppendModSimulationRules(const Session& /*app*/, std::string& /*rules*/) {}

void AppendModSaveEnvelope(const Session& /*app*/, SaveStateEnvelope& /*envelope*/) {}

void RestoreModSaveEnvelope(Session& /*app*/, const SaveStateEnvelope& /*envelope*/) {}

bool HasActiveMods(const Session& /*app*/)
{
    return false;
}

void SyncModPolicy(Session& /*app*/, bool /*locked*/) {}

void SetModsHardcore(Session& /*app*/, bool /*hardcore*/) {}

void ConnectModOverlay(ui::OverlayConfig& /*config*/, Session& /*app*/) {}

std::filesystem::path SessionModDirectory(const Session& /*app*/)
{
    return {};
}

std::filesystem::path ModSelectionPath(const Session& /*app*/)
{
    return {};
}

bool MountSessionModAssets(Session& /*app*/, std::unique_ptr<psx::IDiscSource>& /*disc*/)
{
    return true;
}

std::vector<std::filesystem::path> SessionMediaPacks(const Session& /*app*/)
{
    return {};
}

bool InstallSessionMedia(Session& /*app*/)
{
    return true;
}

void StepSessionScripts(Session& /*app*/, std::uint16_t /*pad_port1*/) {}

std::uint16_t ApplySessionScriptInputs(Session& /*app*/, std::uint16_t pad_port1)
{
    return pad_port1;
}

std::pair<bool, std::string> ReloadSessionScriptMods(Session& /*app*/)
{
    return {false, "mod manager disabled"};
}

std::vector<std::filesystem::path> SessionTexturePackPaths(const Session& /*app*/)
{
    return {};
}

void RebindSessionMods(Session& /*app*/) {}

void ResetSessionScripts(Session& /*app*/) {}
} // namespace runtime
