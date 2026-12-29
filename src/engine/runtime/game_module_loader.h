#pragma once

#include "engine/runtime/dynamic_module.h"
#include "sdk/runtime/game_module.h"
#include "sdk/runtime/module_abi.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace runtime
{

struct GameModuleProbeInfo
{
    std::string module_id;
    std::string module_version;
    std::string module_git_commit;
    std::string module_git_commit_full;
    std::string decomp_git_commit;
    std::string decomp_git_commit_full;
    std::uint32_t abi_version = 0U;
    std::uint32_t min_engine_abi = 0U;
    std::uint32_t max_engine_abi = 0U;
    GameModuleEdition edition = GameModuleEdition::kUnknown;
    std::filesystem::path path;
};

struct GameModuleHotfixValidationOptions
{
    std::string current_module_version{};
    std::string expected_module_id{};
    bool allow_same_version = false;
};

struct GameModuleInstallResult
{
    bool ok = false;
    bool had_previous = false;
    GameModuleProbeInfo probed{};
    std::filesystem::path installed_path;
    std::filesystem::path backup_path;
    std::string message;
};

[[nodiscard]] std::string DefaultGameModuleFilename(bool android_soname);

[[nodiscard]] std::filesystem::path GameModuleBackupPath(const std::filesystem::path& module_path);

[[nodiscard]] std::expected<GameModuleProbeInfo, GameModuleError>
ValidateGameModuleHotfixCandidate(const std::filesystem::path& candidate_path,
                                  const GameModuleHost& host, const SharedLibraryOps& ops,
                                  const GameModuleHotfixValidationOptions& options = {});

[[nodiscard]] GameModuleInstallResult
InstallValidatedGameModule(const std::filesystem::path& candidate_path,
                           const std::filesystem::path& target_module_path,
                           const GameModuleHost& host, const SharedLibraryOps& ops,
                           const GameModuleHotfixValidationOptions& options = {});

[[nodiscard]] bool RollbackGameModule(const std::filesystem::path& module_path,
                                      std::string& error_out);

class GameModuleSlot;

struct GameModuleStartupLoadResult
{
    std::unique_ptr<GameModuleSlot> slot;
    bool rolled_back = false;
    std::string primary_error;
    std::string error;
};

[[nodiscard]] GameModuleStartupLoadResult
CreateGameModuleSlotWithRollback(std::filesystem::path source_path, GameModuleHost host,
                                 SharedLibraryOps ops, bool shadow_copy = false);

class LoadedGameModule
{
public:
    LoadedGameModule() = default;
    ~LoadedGameModule();

    LoadedGameModule(const LoadedGameModule&) = delete;
    LoadedGameModule& operator=(const LoadedGameModule&) = delete;

    LoadedGameModule(LoadedGameModule&& other) noexcept;
    LoadedGameModule& operator=(LoadedGameModule&& other) noexcept;

    [[nodiscard]] static std::filesystem::path
    ResolvePath(const std::filesystem::path& executable_path);

    [[nodiscard]] static std::filesystem::path
    ResolvePath(const std::filesystem::path& executable_path,
                const std::filesystem::path& cli_override);

    [[nodiscard]] static std::expected<LoadedGameModule, GameModuleError>
    Load(const std::filesystem::path& module_path, const GameModuleHost& host,
         const SharedLibraryOps& ops);

    [[nodiscard]] static std::optional<LoadedGameModule>
    Load(const std::filesystem::path& module_path, const GameModuleHost& host,
         const SharedLibraryOps& ops, std::string& error_out);

    [[nodiscard]] static std::optional<LoadedGameModule>
    LoadShadowCopy(const std::filesystem::path& source_path, const GameModuleHost& host,
                   const SharedLibraryOps& ops, std::string& error_out,
                   std::uint64_t generation = 0U);

    [[nodiscard]] static std::expected<GameModuleProbeInfo, GameModuleError>
    Probe(const std::filesystem::path& module_path, const GameModuleHost& host,
          const SharedLibraryOps& ops);

    [[nodiscard]] static std::optional<GameModuleProbeInfo>
    Probe(const std::filesystem::path& module_path, const GameModuleHost& host,
          const SharedLibraryOps& ops, std::string& error_out);

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return Inner().descriptor.game; }

    [[nodiscard]] GameTextExporter TextExporter() const noexcept
    {
        return Inner().descriptor.export_text;
    }

    [[nodiscard]] std::uint32_t ABIVersion() const noexcept
    {
        return Inner().descriptor.abi_version;
    }

    [[nodiscard]] std::uint32_t MinEngineABI() const noexcept
    {
        return Inner().descriptor.min_engine_abi;
    }

    [[nodiscard]] std::uint32_t MaxEngineABI() const noexcept
    {
        return Inner().descriptor.max_engine_abi;
    }

    [[nodiscard]] GameModuleEdition Edition() const noexcept { return Inner().descriptor.edition; }

    [[nodiscard]] const char* ModuleID() const noexcept { return Inner().descriptor.module_id; }

    [[nodiscard]] const char* ModuleVersion() const noexcept
    {
        return Inner().descriptor.module_version;
    }

    [[nodiscard]] const char* ModuleGitCommit() const noexcept
    {
        return Inner().descriptor.module_git_commit;
    }

    [[nodiscard]] const char* ModuleGitCommitFull() const noexcept
    {
        return Inner().descriptor.module_git_commit_full;
    }

    [[nodiscard]] const char* DecompGitCommit() const noexcept
    {
        return Inner().descriptor.decomp_git_commit;
    }

    [[nodiscard]] const char* DecompGitCommitFull() const noexcept
    {
        return Inner().descriptor.decomp_git_commit_full;
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept
    {
        return Inner().library.Path();
    }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept
    {
        return Inner().library.SourcePath();
    }

private:
    friend class GameModuleSlot;
    explicit LoadedGameModule(LoadedDynamicModule<GameModuleDescriptor> inner) noexcept;
    explicit LoadedGameModule(const LoadedDynamicModule<GameModuleDescriptor>* view) noexcept;

    [[nodiscard]] const LoadedDynamicModule<GameModuleDescriptor>& Inner() const noexcept
    {
        return m_view != nullptr ? *m_view : m_inner;
    }

    LoadedDynamicModule<GameModuleDescriptor> m_inner;
    const LoadedDynamicModule<GameModuleDescriptor>* m_view = nullptr;
};

class GameModuleSlot
{
public:
    using InnerSlot = DynamicModuleSlot<GameModuleHost, GameModuleDescriptor>;

    [[nodiscard]] static std::unique_ptr<GameModuleSlot>
    Create(std::filesystem::path source_path, GameModuleHost host, SharedLibraryOps ops,
           std::string& error_out, bool shadow_copy = false);

    [[nodiscard]] const LoadedGameModule* Active() const noexcept { return m_active.get(); }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept
    {
        return m_slot->SourcePath();
    }

    [[nodiscard]] std::uint64_t Generation() const noexcept { return m_slot->Generation(); }

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return m_game; }

    [[nodiscard]] GameTextExporter TextExporter() const noexcept
    {
        return m_slot->Active().export_text;
    }

    [[nodiscard]] std::unique_ptr<LoadedGameModule>
    LoadReloadCandidate(std::string& error_out) const;

    [[nodiscard]] std::unique_ptr<LoadedGameModule>
    SwapActive(std::unique_ptr<LoadedGameModule> next) noexcept;

    void Rollback(std::unique_ptr<LoadedGameModule> previous) noexcept;

    [[nodiscard]] bool TryReload(std::string& error_out);

private:
    explicit GameModuleSlot(std::unique_ptr<InnerSlot> slot);

    void RefreshActive();

    // Observers keep image names for the entire session, across module unloads.
    std::set<std::string> m_image_names;
    std::vector<ProgramImage> m_overlays;
    Game m_game{};
    std::unique_ptr<InnerSlot> m_slot;
    std::unique_ptr<LoadedGameModule> m_active;
};

}
