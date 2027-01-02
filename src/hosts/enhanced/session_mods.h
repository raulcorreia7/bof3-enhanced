#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace ui
{
struct OverlayConfig;
}

namespace runtime
{
struct SaveStateEnvelope;
struct Session;
struct SessionMods;

struct SessionModsDeleter
{
    void operator()(SessionMods* ptr) const noexcept;
};

using SessionModsPtr = std::unique_ptr<SessionMods, SessionModsDeleter>;

[[nodiscard]] bool OpenSessionMods(Session& app, const std::filesystem::path& exe_dir,
                                   const std::filesystem::path& settings_dir);
void AppendModSimulationRules(const Session& app, std::string& rules);
void AppendModSaveEnvelope(const Session& app, SaveStateEnvelope& envelope);
void RestoreModSaveEnvelope(Session& app, const SaveStateEnvelope& envelope);
[[nodiscard]] bool HasActiveMods(const Session& app);
void SyncModPolicy(Session& app, bool locked);
void SetModsHardcore(Session& app, bool hardcore);
void ConnectModOverlay(ui::OverlayConfig& config, Session& app);
[[nodiscard]] std::filesystem::path SessionModDirectory(const Session& app);
[[nodiscard]] std::filesystem::path ModSelectionPath(const Session& app);
[[nodiscard]] bool MountSessionModAssets(Session& app, std::unique_ptr<psx::IDiscSource>& disc);
[[nodiscard]] std::vector<std::filesystem::path> SessionMediaPacks(const Session& app);
[[nodiscard]] bool InstallSessionMedia(Session& app);
void StepSessionScripts(Session& app, std::uint16_t pad_port1);
[[nodiscard]] std::uint16_t ApplySessionScriptInputs(Session& app, std::uint16_t pad_port1);
[[nodiscard]] std::pair<bool, std::string> ReloadSessionScriptMods(Session& app);
[[nodiscard]] std::vector<std::filesystem::path> SessionTexturePackPaths(const Session& app);
void RebindSessionMods(Session& app);
void ResetSessionScripts(Session& app);
} // namespace runtime
