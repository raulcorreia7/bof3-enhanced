#pragma once

#include "runtime/dynamic_module.h"
#include "runtime/game_module.h"
#include "runtime/module_abi.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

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
    GameModuleEdition edition = GameModuleEdition::kUnknown;
    std::filesystem::path path;
};

[[nodiscard]] std::string DefaultGameModuleFilename(bool android_soname);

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

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return m_descriptor.game; }

    [[nodiscard]] GameTextExporter TextExporter() const noexcept
    {
        return m_descriptor.export_text;
    }

    [[nodiscard]] std::uint32_t ABIVersion() const noexcept { return m_descriptor.abi_version; }

    [[nodiscard]] GameModuleEdition Edition() const noexcept { return m_descriptor.edition; }

    [[nodiscard]] const char* ModuleID() const noexcept { return m_descriptor.module_id; }

    [[nodiscard]] const char* ModuleVersion() const noexcept { return m_descriptor.module_version; }

    [[nodiscard]] const char* ModuleGitCommit() const noexcept
    {
        return m_descriptor.module_git_commit;
    }

    [[nodiscard]] const char* ModuleGitCommitFull() const noexcept
    {
        return m_descriptor.module_git_commit_full;
    }

    [[nodiscard]] const char* DecompGitCommit() const noexcept
    {
        return m_descriptor.decomp_git_commit;
    }

    [[nodiscard]] const char* DecompGitCommitFull() const noexcept
    {
        return m_descriptor.decomp_git_commit_full;
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_library.Path(); }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept
    {
        return m_library.SourcePath();
    }

private:
    void Release() noexcept;

    DynamicLibrary m_library;
    GameModuleDescriptor m_descriptor{};
};

class GameModuleSlot
{
public:
    [[nodiscard]] static std::unique_ptr<GameModuleSlot>
    Create(std::filesystem::path source_path, GameModuleHost host, SharedLibraryOps ops,
           std::string& error_out, bool shadow_copy = false);

    [[nodiscard]] const LoadedGameModule* Active() const noexcept { return m_active.get(); }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept { return m_source_path; }

    [[nodiscard]] std::uint64_t Generation() const noexcept { return m_generation; }

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return m_active->GameDescriptor(); }

    [[nodiscard]] GameTextExporter TextExporter() const noexcept
    {
        return m_active->TextExporter();
    }

    [[nodiscard]] std::unique_ptr<LoadedGameModule>
    LoadReloadCandidate(std::string& error_out) const;

    [[nodiscard]] std::unique_ptr<LoadedGameModule>
    SwapActive(std::unique_ptr<LoadedGameModule> next) noexcept;

    void Rollback(std::unique_ptr<LoadedGameModule> previous) noexcept;

    [[nodiscard]] bool TryReload(std::string& error_out);

private:
    GameModuleSlot(std::filesystem::path source_path, GameModuleHost host, SharedLibraryOps ops,
                   std::unique_ptr<LoadedGameModule> initial, std::uint64_t generation) noexcept;

    std::filesystem::path m_source_path;
    GameModuleHost m_host{};
    SharedLibraryOps m_ops{};
    std::unique_ptr<LoadedGameModule> m_active;
    std::uint64_t m_generation = 0U;
};

}
