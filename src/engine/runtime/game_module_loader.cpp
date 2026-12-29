#include "engine/runtime/game_module_loader.h"

#include "engine/core/fs/fs.h"
#include "engine/core/text/semver.h"
#include "engine/platform/os/os.h"
#include "engine/runtime/dynamic_module.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace runtime
{
namespace
{

std::expected<void, GameModuleError> ValidateDescriptor(const std::filesystem::path& module_path,
                                                        const GameModuleHost& host,
                                                        const GameModuleDescriptor& descriptor)
{
    const std::string display_path = core::fs::PathUTF8(module_path);
    if (descriptor.magic != kGameModuleMagic)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::MagicMismatch,
            .message = std::format(R"(game module "{}" magic mismatch (expected {:#x}, got {:#x}))",
                                   display_path, kGameModuleMagic, descriptor.magic),
        });
    }
    if (!IsGameModuleABICompatible(host, descriptor))
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::ABIVersionMismatch,
            .message = std::format(
                R"(game module "{}" ABI version mismatch (host {}..{}, module {} supports {}..{}))",
                display_path, host.min_abi_version != 0U ? host.min_abi_version : host.abi_version,
                host.abi_version, descriptor.abi_version, descriptor.min_engine_abi,
                descriptor.max_engine_abi),
        });
    }
    if (descriptor.edition == GameModuleEdition::kUnknown || descriptor.edition != host.edition)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::EditionMismatch,
            .message = std::format(R"(game module "{}" edition mismatch (expected {}, got {}))",
                                   display_path, GameModuleEditionName(host.edition),
                                   GameModuleEditionName(descriptor.edition)),
        });
    }
    const bool exact_abi = descriptor.abi_version == host.abi_version;
    const bool desc_size_ok = exact_abi ? (descriptor.struct_size == sizeof(GameModuleDescriptor))
                                        : (descriptor.struct_size >= kMinGameModuleDescriptorSize &&
                                           descriptor.struct_size <= sizeof(GameModuleDescriptor));
    const bool game_size_ok = exact_abi ? (descriptor.game_struct_size == sizeof(Game))
                                        : (descriptor.game_struct_size >= kMinGameStructSize &&
                                           descriptor.game_struct_size <= sizeof(Game));
    if (!desc_size_ok || !game_size_ok)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::StructSizeMismatch,
            .message =
                std::format(R"(game module "{}" layout size mismatch (descriptor={} game={}))",
                            display_path, descriptor.struct_size, descriptor.game_struct_size),
        });
    }
    if (descriptor.module_id == nullptr || descriptor.module_id[0] == '\0' ||
        descriptor.game.main == nullptr || descriptor.game.on_boot == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidDescriptor,
            .message = std::format(R"(game module "{}" returned incomplete game descriptor)",
                                   display_path),
        });
    }
    return {};
}

std::string FormatGameModuleErrorMessage(std::string msg)
{
    constexpr std::string_view kLoadPrefix = "failed to load module ";
    constexpr std::string_view kEmptyMsg = "module path is empty";
    if (msg.starts_with(kLoadPrefix))
    {
        return "failed to load game module " + msg.substr(kLoadPrefix.size());
    }
    if (msg == kEmptyMsg)
    {
        return "game module path is empty";
    }
    return msg;
}

GameModuleError MapModuleError(const ModuleError& err)
{
    const GameModuleErrorCode code =
        err.code == ModuleErrorCode::InitFailed ? GameModuleErrorCode::OpenFailed : err.code;
    return {.code = code, .message = FormatGameModuleErrorMessage(err.message)};
}

std::expected<void, GameModuleError> ResolveDescriptor(const std::filesystem::path& module_path,
                                                       const DynamicLibrary& lib,
                                                       const GameModuleHost& host,
                                                       GameModuleDescriptor& descriptor_out)
{
    std::string loader_error;
    const auto init_fn = lib.FindSymbol<GameModuleInitFn>(kGameModuleEntrySymbol, loader_error);
    const std::string display_path = core::fs::PathUTF8(module_path);
    if (init_fn == nullptr)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::MissingEntrySymbol,
            .message = std::format(R"(game module "{}" is missing entry symbol "{}": {})",
                                   display_path, kGameModuleEntrySymbol, loader_error),
        });
    }
    if (!init_fn(&host, &descriptor_out))
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::HostABIRejected,
            .message = std::format(
                R"(game module "{}" rejected host ABI (edition={} magic={:#x} version={} host_size={} game_size={}))",
                display_path, GameModuleEditionName(host.edition), kGameModuleMagic,
                kGameModuleABIVersion, sizeof(GameModuleHost), sizeof(Game)),
        });
    }
    return ValidateDescriptor(module_path, host, descriptor_out);
}

} // namespace

LoadedGameModule::LoadedGameModule(LoadedDynamicModule<GameModuleDescriptor> inner) noexcept
    : m_inner(std::move(inner))
{
}

LoadedGameModule::LoadedGameModule(const LoadedDynamicModule<GameModuleDescriptor>* view) noexcept
    : m_view(view)
{
}

LoadedGameModule::~LoadedGameModule() = default;

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept = default;

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept = default;

std::string DefaultGameModuleFilename(bool android_soname)
{
    const std::string filename = core::os::SharedLibraryFilename(kDefaultGameModuleStem);
    return android_soname ? ("lib" + filename) : filename;
}

std::filesystem::path LoadedGameModule::ResolvePath(const std::filesystem::path& executable_path)
{
    return ResolvePath(executable_path, {});
}

std::filesystem::path LoadedGameModule::ResolvePath(const std::filesystem::path& executable_path,
                                                    const std::filesystem::path& cli_override)
{
    if (!cli_override.empty())
    {
        return cli_override;
    }
    const char* override_path = core::os::GetEnv("GAME_MODULE_PATH");
    if (override_path != nullptr && override_path[0] != '\0')
    {
        return {override_path};
    }

    return core::os::ResolveBundledSharedLibraryPath(executable_path, kDefaultGameModuleStem);
}

std::expected<LoadedGameModule, GameModuleError>
LoadedGameModule::Load(const std::filesystem::path& module_path, const GameModuleHost& host,
                       const SharedLibraryOps& ops)
{
    auto lib = DynamicLibrary::Open(module_path, ops);
    if (!lib)
    {
        return std::unexpected(MapModuleError(lib.error()));
    }
    GameModuleDescriptor descriptor{};
    auto resolved = ResolveDescriptor(module_path, *lib, host, descriptor);
    if (!resolved)
    {
        return std::unexpected(std::move(resolved.error()));
    }
    LoadedDynamicModule<GameModuleDescriptor> inner;
    inner.library = std::move(*lib);
    inner.descriptor = descriptor;
    return LoadedGameModule(std::move(inner));
}

std::optional<LoadedGameModule> LoadedGameModule::Load(const std::filesystem::path& module_path,
                                                       const GameModuleHost& host,
                                                       const SharedLibraryOps& ops,
                                                       std::string& error_out)
{
    auto loaded = Load(module_path, host, ops);
    if (!loaded)
    {
        error_out = std::move(loaded.error().message);
        return std::nullopt;
    }
    error_out.clear();
    return std::move(*loaded);
}

std::optional<LoadedGameModule>
LoadedGameModule::LoadShadowCopy(const std::filesystem::path& source_path,
                                 const GameModuleHost& host, const SharedLibraryOps& ops,
                                 std::string& error_out, std::uint64_t generation)
{
    auto lib = DynamicLibrary::OpenShadowCopy(source_path, "game-reload", ops, generation);
    if (!lib)
    {
        error_out = FormatGameModuleErrorMessage(std::move(lib.error().message));
        return std::nullopt;
    }
    GameModuleDescriptor descriptor{};
    auto resolved = ResolveDescriptor(lib->Path(), *lib, host, descriptor);
    if (!resolved)
    {
        error_out = std::move(resolved.error().message);
        return std::nullopt;
    }
    LoadedDynamicModule<GameModuleDescriptor> inner;
    inner.library = std::move(*lib);
    inner.descriptor = descriptor;
    return LoadedGameModule(std::move(inner));
}

std::expected<GameModuleProbeInfo, GameModuleError>
LoadedGameModule::Probe(const std::filesystem::path& module_path, const GameModuleHost& host,
                        const SharedLibraryOps& ops)
{
    auto loaded = Load(module_path, host, ops);
    if (!loaded)
    {
        return std::unexpected(std::move(loaded.error()));
    }
    auto copy_or_empty = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    return GameModuleProbeInfo{
        .module_id = copy_or_empty(loaded->ModuleID()),
        .module_version = copy_or_empty(loaded->ModuleVersion()),
        .module_git_commit = copy_or_empty(loaded->ModuleGitCommit()),
        .module_git_commit_full = copy_or_empty(loaded->ModuleGitCommitFull()),
        .decomp_git_commit = copy_or_empty(loaded->DecompGitCommit()),
        .decomp_git_commit_full = copy_or_empty(loaded->DecompGitCommitFull()),
        .abi_version = loaded->ABIVersion(),
        .min_engine_abi = loaded->MinEngineABI(),
        .max_engine_abi = loaded->MaxEngineABI(),
        .edition = loaded->Edition(),
        .path = loaded->Path(),
    };
}

std::optional<GameModuleProbeInfo> LoadedGameModule::Probe(const std::filesystem::path& module_path,
                                                           const GameModuleHost& host,
                                                           const SharedLibraryOps& ops,
                                                           std::string& error_out)
{
    auto probed = Probe(module_path, host, ops);
    if (!probed)
    {
        error_out = std::move(probed.error().message);
        return std::nullopt;
    }
    error_out.clear();
    return std::move(*probed);
}

namespace
{
ModuleErrorCode ToModuleErrorCode(GameModuleErrorCode code) noexcept
{
    return code;
}

std::expected<void, ModuleError> ValidateGameDescriptor(const std::filesystem::path& module_path,
                                                        const GameModuleHost& host,
                                                        const GameModuleDescriptor& descriptor)
{
    auto valid = ValidateDescriptor(module_path, host, descriptor);
    if (!valid)
    {
        return std::unexpected(ModuleError{
            .code = ToModuleErrorCode(valid.error().code),
            .message = std::move(valid.error().message),
        });
    }
    return {};
}
} // namespace

GameModuleSlot::GameModuleSlot(std::unique_ptr<InnerSlot> slot) : m_slot(std::move(slot))
{
    if (m_slot != nullptr && m_slot->ActiveModule() != nullptr)
    {
        RefreshActive();
    }
}

void GameModuleSlot::RefreshActive()
{
    m_active = std::unique_ptr<LoadedGameModule>(new LoadedGameModule(m_slot->ActiveModule()));
    m_game = m_active->GameDescriptor();
    m_overlays.assign(m_game.overlays.begin(), m_game.overlays.end());
    for (auto& image : m_overlays)
    {
        if (image.name != nullptr)
        {
            image.name = m_image_names.emplace(image.name).first->c_str();
        }
    }
    m_game.overlays = m_overlays;
}

std::unique_ptr<GameModuleSlot> GameModuleSlot::Create(std::filesystem::path source_path,
                                                       GameModuleHost host, SharedLibraryOps ops,
                                                       std::string& error_out, bool shadow_copy)
{
    auto slot = InnerSlot::Create(std::move(source_path), "game-reload", kGameModuleEntrySymbol,
                                  host, ops, &ValidateGameDescriptor, error_out, shadow_copy);
    if (!slot)
    {
        error_out = FormatGameModuleErrorMessage(std::move(error_out));
        return nullptr;
    }
    return std::unique_ptr<GameModuleSlot>(new GameModuleSlot(std::move(slot)));
}

std::unique_ptr<LoadedGameModule> GameModuleSlot::LoadReloadCandidate(std::string& error_out) const
{
    auto loaded = m_slot->LoadReloadCandidate(error_out);
    if (!loaded)
    {
        error_out = FormatGameModuleErrorMessage(std::move(error_out));
        return nullptr;
    }
    return std::unique_ptr<LoadedGameModule>(new LoadedGameModule(std::move(*loaded)));
}

std::unique_ptr<LoadedGameModule>
GameModuleSlot::SwapActive(std::unique_ptr<LoadedGameModule> next) noexcept
{
    if (!next)
    {
        return nullptr;
    }
    auto previous =
        m_slot->SwapActive(std::make_unique<InnerSlot::Loaded>(std::move(next->m_inner)));
    RefreshActive();
    return previous ? std::unique_ptr<LoadedGameModule>(new LoadedGameModule(std::move(*previous)))
                    : nullptr;
}

void GameModuleSlot::Rollback(std::unique_ptr<LoadedGameModule> previous) noexcept
{
    if (!previous)
    {
        return;
    }
    m_slot->Rollback(std::make_unique<InnerSlot::Loaded>(std::move(previous->m_inner)));
    RefreshActive();
}

bool GameModuleSlot::TryReload(std::string& error_out)
{
    std::unique_ptr<LoadedGameModule> next = LoadReloadCandidate(error_out);
    if (!next)
    {
        return false;
    }
    (void)SwapActive(std::move(next));
    return true;
}

namespace
{
constexpr core::SemVerParseOptions kModuleSemVerParse{
    .allow_v_prefix = true,
    .allow_uppercase_v = true,
    .allow_leading_zeros = true,
    .allow_empty_prerelease = true,
    .min_parts = 1U,
    .max_parts = 4U,
};
constexpr core::SemVerCompareOptions kModuleSemVerCompare{
    .case_insensitive_prerelease = true,
};

[[nodiscard]] bool IsRegularNonSymlinkFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    return !ec && size > 0U;
}

void RemoveFileQuietly(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

[[nodiscard]] bool ReplaceFileAtomic(const std::filesystem::path& staged_file,
                                     const std::filesystem::path& target_file,
                                     std::string& error_out)
{
    std::error_code ec;
    std::filesystem::rename(staged_file, target_file, ec);
    if (!ec)
    {
        return true;
    }
    // On platforms where rename cannot overwrite an existing destination (e.g. Windows),
    // move the existing file aside and restore it immediately if the swap fails.
    const std::filesystem::path displaced =
        target_file.parent_path() / (target_file.filename().string() + ".hotfix-old");
    RemoveFileQuietly(displaced);
    std::error_code move_ec;
    const bool had_target = std::filesystem::exists(target_file, move_ec) && !move_ec;
    if (had_target)
    {
        std::filesystem::rename(target_file, displaced, move_ec);
        if (move_ec)
        {
            error_out = std::format(R"(could not move active game module "{}" aside: {})",
                                    core::fs::PathUTF8(target_file), move_ec.message());
            return false;
        }
    }
    ec.clear();
    std::filesystem::rename(staged_file, target_file, ec);
    if (ec)
    {
        if (had_target)
        {
            std::error_code restore_ec;
            std::filesystem::rename(displaced, target_file, restore_ec);
        }
        error_out = std::format(R"(could not swap staged game module into "{}": {})",
                                core::fs::PathUTF8(target_file), ec.message());
        return false;
    }
    RemoveFileQuietly(displaced);
    return true;
}

} // namespace

std::filesystem::path GameModuleBackupPath(const std::filesystem::path& module_path)
{
    if (module_path.empty() || !module_path.has_filename())
    {
        return {};
    }
    return module_path.parent_path() / (module_path.filename().string() + ".previous");
}

std::expected<GameModuleProbeInfo, GameModuleError>
ValidateGameModuleHotfixCandidate(const std::filesystem::path& candidate_path,
                                  const GameModuleHost& host, const SharedLibraryOps& ops,
                                  const GameModuleHotfixValidationOptions& options)
{
    auto probed = LoadedGameModule::Probe(candidate_path, host, ops);
    if (!probed)
    {
        return std::unexpected(std::move(probed.error()));
    }
    if (!options.expected_module_id.empty() && probed->module_id != options.expected_module_id)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidDescriptor,
            .message = std::format(R"(game module ID mismatch (expected "{}", got "{}"))",
                                   options.expected_module_id, probed->module_id),
        });
    }
    if (probed->module_version.empty())
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidDescriptor,
            .message = "game module hotfix has empty module_version",
        });
    }
    const auto candidate_ver = core::ParseSemVer(probed->module_version, kModuleSemVerParse);
    if (!candidate_ver)
    {
        return std::unexpected(GameModuleError{
            .code = GameModuleErrorCode::InvalidDescriptor,
            .message = std::format(R"(game module hotfix has invalid module_version "{}")",
                                   probed->module_version),
        });
    }
    if (!options.current_module_version.empty())
    {
        const auto current_ver =
            core::ParseSemVer(options.current_module_version, kModuleSemVerParse);
        if (!current_ver)
        {
            return std::unexpected(GameModuleError{
                .code = GameModuleErrorCode::InvalidArgument,
                .message = std::format(R"(current module version "{}" is not valid semver)",
                                       options.current_module_version),
            });
        }
        const int cmp = core::CompareSemVer(*candidate_ver, *current_ver, kModuleSemVerCompare);
        if (cmp < 0 || (cmp == 0 && !options.allow_same_version))
        {
            return std::unexpected(GameModuleError{
                .code = GameModuleErrorCode::InvalidDescriptor,
                .message = std::format(
                    R"(game module hotfix version "{}" is not newer than installed version "{}")",
                    probed->module_version, options.current_module_version),
            });
        }
    }
    return probed;
}

GameModuleInstallResult InstallValidatedGameModule(const std::filesystem::path& candidate_path,
                                                   const std::filesystem::path& target_module_path,
                                                   const GameModuleHost& host,
                                                   const SharedLibraryOps& ops,
                                                   const GameModuleHotfixValidationOptions& options)
{
    GameModuleInstallResult result{};
    if (candidate_path.empty() || target_module_path.empty() || !target_module_path.has_filename())
    {
        result.message = "game module install path is empty";
        return result;
    }
    auto validated = ValidateGameModuleHotfixCandidate(candidate_path, host, ops, options);
    if (!validated)
    {
        result.message = std::move(validated.error().message);
        return result;
    }
    const std::filesystem::path parent_dir = target_module_path.parent_path();
    std::error_code ec;
    if (!parent_dir.empty())
    {
        std::filesystem::create_directories(parent_dir, ec);
        if (ec)
        {
            result.message = std::format(R"(could not create game module directory "{}": {})",
                                         core::fs::PathUTF8(parent_dir), ec.message());
            return result;
        }
    }
    const std::filesystem::path staging_path =
        parent_dir / (target_module_path.filename().string() + ".hotfix-new");
    RemoveFileQuietly(staging_path);
    std::filesystem::copy_file(candidate_path, staging_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        result.message = std::format(R"(could not stage game module hotfix "{}": {})",
                                     core::fs::PathUTF8(staging_path), ec.message());
        return result;
    }
    core::os::MarkFileExecutable(staging_path);

    const std::filesystem::path backup_path = GameModuleBackupPath(target_module_path);
    const bool had_previous = IsRegularNonSymlinkFile(target_module_path);
    if (had_previous)
    {
        const std::filesystem::path backup_tmp =
            parent_dir / (backup_path.filename().string() + ".tmp");
        RemoveFileQuietly(backup_tmp);
        std::filesystem::copy_file(target_module_path, backup_tmp,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (ec)
        {
            RemoveFileQuietly(staging_path);
            result.message = std::format(R"(could not back up active game module "{}": {})",
                                         core::fs::PathUTF8(target_module_path), ec.message());
            return result;
        }
        core::os::MarkFileExecutable(backup_tmp);
        std::string backup_err;
        if (!ReplaceFileAtomic(backup_tmp, backup_path, backup_err))
        {
            RemoveFileQuietly(backup_tmp);
            RemoveFileQuietly(staging_path);
            result.message = std::move(backup_err);
            return result;
        }
    }
    std::string swap_err;
    if (!ReplaceFileAtomic(staging_path, target_module_path, swap_err))
    {
        RemoveFileQuietly(staging_path);
        result.message = std::move(swap_err);
        return result;
    }
    result.ok = true;
    result.had_previous = had_previous;
    result.probed = std::move(*validated);
    result.installed_path = target_module_path;
    result.backup_path = had_previous ? backup_path : std::filesystem::path{};
    result.message = std::format("installed game module {} ({})", result.probed.module_id,
                                 result.probed.module_version);
    return result;
}

bool RollbackGameModule(const std::filesystem::path& module_path, std::string& error_out)
{
    error_out.clear();
    const std::filesystem::path backup_path = GameModuleBackupPath(module_path);
    if (backup_path.empty() || !IsRegularNonSymlinkFile(backup_path))
    {
        error_out = "no valid last-known-good game module backup was found";
        return false;
    }
    const std::filesystem::path failed_tmp =
        module_path.parent_path() / (module_path.filename().string() + ".failed");
    RemoveFileQuietly(failed_tmp);
    std::error_code ec;
    const bool had_active = std::filesystem::exists(module_path, ec) && !ec;
    if (had_active)
    {
        std::filesystem::rename(module_path, failed_tmp, ec);
        if (ec)
        {
            error_out = std::format(R"(could not quarantine broken game module "{}": {})",
                                    core::fs::PathUTF8(module_path), ec.message());
            return false;
        }
    }
    ec.clear();
    std::filesystem::rename(backup_path, module_path, ec);
    if (ec)
    {
        if (had_active)
        {
            std::error_code restore_ec;
            std::filesystem::rename(failed_tmp, module_path, restore_ec);
        }
        error_out = std::format(R"(could not restore game module backup "{}": {})",
                                core::fs::PathUTF8(backup_path), ec.message());
        return false;
    }
    RemoveFileQuietly(failed_tmp);
    return true;
}

GameModuleStartupLoadResult CreateGameModuleSlotWithRollback(std::filesystem::path source_path,
                                                             GameModuleHost host,
                                                             SharedLibraryOps ops, bool shadow_copy)
{
    GameModuleStartupLoadResult out{};
    std::string primary_error;
    out.slot = GameModuleSlot::Create(source_path, host, ops, primary_error, shadow_copy);
    if (out.slot != nullptr)
    {
        return out;
    }
    out.primary_error = primary_error;
    const std::filesystem::path backup_path = GameModuleBackupPath(source_path);
    if (backup_path.empty() || !IsRegularNonSymlinkFile(backup_path))
    {
        out.error = std::move(primary_error);
        return out;
    }
    auto probed_backup = LoadedGameModule::Probe(backup_path, host, ops);
    if (!probed_backup)
    {
        out.error = std::format("{}; backup module is also unusable ({})", primary_error,
                                probed_backup.error().message);
        return out;
    }
    std::string rollback_error;
    if (!RollbackGameModule(source_path, rollback_error))
    {
        out.error = std::format("{}; rollback failed ({})", primary_error, rollback_error);
        return out;
    }
    std::string retry_error;
    out.slot = GameModuleSlot::Create(source_path, host, ops, retry_error, shadow_copy);
    if (out.slot == nullptr)
    {
        out.error =
            std::format("{}; reload after rollback failed ({})", primary_error, retry_error);
        return out;
    }
    out.rolled_back = true;
    return out;
}

} // namespace runtime
