#pragma once

#include "platform/net/transport.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "updater/update.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

inline constexpr int kComponentSchemaVersion = 1;
inline constexpr std::string_view kComponentStateFileName = "components-state.toml";

enum class ComponentKind : std::uint8_t
{
    Engine = 0,
    GameModule,
    Assets,
    Mod,
};

[[nodiscard]] constexpr std::string_view ComponentKindName(ComponentKind kind) noexcept
{
    switch (kind)
    {
    case ComponentKind::Engine:
        return "engine";
    case ComponentKind::GameModule:
        return "game_module";
    case ComponentKind::Assets:
        return "assets";
    case ComponentKind::Mod:
        return "mod";
    }
    return "unknown";
}

struct ComponentEntry
{
    std::string id;
    ComponentKind kind = ComponentKind::Assets;
    std::string version;
    std::string target;
    std::optional<std::uint32_t> abi_version;
    std::string url;
    std::string sha256;
    std::uint64_t size = 0U;
    std::string destination;
    bool is_archive = false;
};

struct ComponentManifest
{
    int schema = kComponentSchemaVersion;
    std::string channel;
    std::vector<ComponentEntry> components;
};

struct ComponentInstalled
{
    std::string id;
    ComponentKind kind = ComponentKind::Assets;
    std::string version;
    std::string sha256;
    std::vector<std::string> files;
};

struct ComponentState
{
    int schema = kComponentSchemaVersion;
    std::vector<ComponentInstalled> components;
};

struct ComponentPlan
{
    bool ok = false;
    std::string error;
    std::vector<ComponentEntry> updates;
};

struct ComponentStagedFile
{
    ComponentKind kind = ComponentKind::Assets;
    std::string relative_dest;
    std::filesystem::path staged_path;
    bool executable = false;
};

struct ComponentStagedEntry
{
    ComponentInstalled installed;
    std::vector<ComponentStagedFile> files;
};

struct ComponentStaged
{
    bool ok = false;
    std::string error;
    std::filesystem::path work_dir;
    std::vector<ComponentStagedEntry> entries;
};

struct ComponentApplyRoots
{
    std::filesystem::path install_dir;
    std::filesystem::path data_dir;
    std::filesystem::path mods_dir;
    std::filesystem::path state_file;
    std::filesystem::path backup_dir;
};

struct ComponentBackupRecord
{
    std::filesystem::path dest_path;
    std::filesystem::path backup_path;
    bool existed = false;
};

struct ComponentApplyResult
{
    bool ok = false;
    std::string error;
    ComponentState previous_state;
    bool had_previous_state = false;
    std::vector<ComponentBackupRecord> backups;
    std::vector<std::string> updated_ids;
};

/// True when a relative path matches a 60fps opening movie asset forbidden from engine/asset
/// bundles (mirrors tools/check_release_assets.py).
[[nodiscard]] bool IsForbiddenBundledMoviePath(std::string_view relative_path) noexcept;

/// True when a relative path targets protected user data (saves, config, mod storage, etc.).
[[nodiscard]] bool IsProtectedComponentPath(std::string_view relative_path) noexcept;

/// Parse a schema=1 component manifest TOML and resolve relative URLs against manifest_uri.
[[nodiscard]] bool ParseComponentManifest(std::string_view toml, std::string_view manifest_uri,
                                          ComponentManifest& out, std::string& error);

[[nodiscard]] bool LoadComponentState(const std::filesystem::path& state_file, ComponentState& out,
                                      std::string& error);

[[nodiscard]] bool SaveComponentState(const std::filesystem::path& state_file,
                                      const ComponentState& state, std::string& error);

/// Compute updates needed for target_triple; optional filters narrow to specific IDs or kinds.
[[nodiscard]] ComponentPlan
PlanComponentUpdates(const ComponentManifest& manifest, const ComponentState& state,
                     std::string_view target_triple,
                     std::span<const std::string_view> selected_ids = {},
                     std::span<const ComponentKind> selected_kinds = {});

/// Download, verify SHA-256, validate bundle rules, extract archives, and probe game modules.
[[nodiscard]] ComponentStaged StageComponentUpdates(
    const ComponentPlan& plan, const std::filesystem::path& work_root,
    const platform::net::ITransport& transport, platform::net::TransferPolicy policy,
    const runtime::SharedLibraryOps* module_probe_ops = nullptr,
    runtime::GameModuleEdition module_edition = runtime::GameModuleEdition::kEnhanced,
    const UpdateProgressFn& progress = {});

/// Atomically apply staged components with backups, stale bof3-<id>.pk4 cleanup, and rollback on
/// any failure.
[[nodiscard]] ComponentApplyResult ApplyComponentUpdates(const ComponentStaged& staged,
                                                         const ComponentApplyRoots& roots);

/// Restore all files and state recorded in a ComponentApplyResult.
[[nodiscard]] bool RollbackComponentUpdate(const ComponentApplyResult& applied,
                                           const ComponentApplyRoots& roots, std::string& error);

} // namespace runtime
