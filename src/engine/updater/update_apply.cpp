#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"
#include "engine/updater/update.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace runtime
{
namespace
{
constexpr std::string_view kApplyProtectedDirs[] = {"saves",  "mods",    "mod-storage", "guides",
                                                    "states", "crashes", "cache"};
constexpr std::string_view kApplyProtectedFiles[] = {
    "bof3.toml",         "portable.txt",          "bof3.log",
    "bof3.previous.log", "content-registry.toml", "content-state.toml",
    "update-check.txt",  "pending_update.toml"};

UpdateApplyResult ApplyFailure(std::string message, std::filesystem::path new_dir = {},
                               std::filesystem::path backup_dir = {})
{
    return UpdateApplyResult{.ok = false,
                             .prepared = false,
                             .applied = false,
                             .needs_restart = false,
                             .new_dir = std::move(new_dir),
                             .backup_dir = std::move(backup_dir),
                             .message = std::move(message)};
}

std::filesystem::path SiblingPath(const std::filesystem::path& path, std::string_view suffix)
{
    const std::filesystem::path clean = core::os::NormalizeDirectoryPath(path);
    if (clean.empty())
    {
        return {};
    }
    const std::string name = clean.filename().string();
    if (name.empty())
    {
        return {};
    }
    const std::filesystem::path parent = clean.parent_path();
    return parent.empty() ? std::filesystem::path(name + std::string(suffix))
                          : parent / (name + std::string(suffix));
}

bool HasExecutable(const std::filesystem::path& dir)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / ReleaseExecutableName(), ec);
}

bool IsProtectedUserPath(std::string_view relative)
{
    const std::size_t slash = relative.find('/');
    const std::string_view first = relative.substr(0U, slash);
    if (std::ranges::find(kApplyProtectedDirs, first) != std::end(kApplyProtectedDirs))
    {
        return true;
    }
    return slash == std::string_view::npos &&
           std::ranges::find(kApplyProtectedFiles, relative) != std::end(kApplyProtectedFiles);
}

bool DisjointDirectories(const std::filesystem::path& install_dir,
                         const std::filesystem::path& new_dir,
                         const std::filesystem::path& backup_dir)
{
    if (install_dir.empty() || new_dir.empty() || backup_dir.empty())
    {
        return false;
    }
    const auto overlaps = [](const std::filesystem::path& lhs, const std::filesystem::path& rhs)
    {
        return lhs == rhs || core::os::PathIsSameOrInside(lhs, rhs) ||
               core::os::PathIsSameOrInside(rhs, lhs);
    };
    return !overlaps(install_dir, new_dir) && !overlaps(install_dir, backup_dir) &&
           !overlaps(new_dir, backup_dir);
}

void RemoveQuietly(const std::filesystem::path& path) noexcept;

bool RemovePathChecked(const std::filesystem::path& path, std::string& error)
{
    if (path.empty())
    {
        return true;
    }
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    if (ec)
    {
        error = std::format("cannot remove \"{}\": {}", path.string(), ec.message());
        return false;
    }
    return true;
}

void CleanupLegacyUpdateDirs(const std::filesystem::path& install_dir)
{
    const std::filesystem::path clean = core::os::NormalizeDirectoryPath(install_dir);
    if (clean.empty())
    {
        return;
    }
    RemoveQuietly(SiblingPath(clean, ".update-new"));
    RemoveQuietly(clean / ".update-new");
    RemoveQuietly(SiblingPath(clean, ".rollback-tmp"));
    RemoveQuietly(SiblingPath(clean, ".update-swap"));
}

bool CopyRegularEntry(const std::filesystem::path& from, const std::filesystem::path& to,
                      std::string& error)
{
    std::error_code ec;
    if (std::filesystem::is_symlink(from, ec))
    {
        const std::filesystem::path target = std::filesystem::read_symlink(from, ec);
        if (ec)
        {
            error = std::format("could not read symlink {}", from.string());
            return false;
        }
        std::filesystem::create_directories(to.parent_path(), ec);
        if (!ec)
        {
            std::filesystem::create_symlink(target, to, ec);
        }
        if (ec)
        {
            error = std::format("could not copy symlink {}", from.string());
            return false;
        }
        return true;
    }
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error = std::format("could not copy {} to {}", from.string(), to.string());
        return false;
    }
    return true;
}

bool SafeRelativePath(const std::filesystem::path& relative)
{
    if (relative.empty() || relative.is_absolute())
    {
        return false;
    }
    return core::fs::IsSafeRelativePath(relative.generic_string());
}

bool CopyTreeEntry(const std::filesystem::directory_entry& entry,
                   const std::filesystem::path& source, const std::filesystem::path& target,
                   std::string& error)
{
    const auto relative = entry.path().lexically_relative(source);
    if (!SafeRelativePath(relative))
    {
        error = "source install contains an unsafe relative path";
        return false;
    }
    if (IsProtectedUserPath(relative.generic_string()))
    {
        return true;
    }
    const std::filesystem::path destination = target / relative;
    std::error_code ec;
    const auto status = entry.symlink_status(ec);
    if (ec)
    {
        error = "could not inspect source install entry";
        return false;
    }
    if (std::filesystem::is_directory(status))
    {
        std::filesystem::create_directories(destination, ec);
        if (ec)
        {
            error = std::format("could not create directory {}", destination.string());
            return false;
        }
        return true;
    }
    if (!std::filesystem::is_symlink(status) && !std::filesystem::is_regular_file(status))
    {
        return true;
    }
    return CopyRegularEntry(entry.path(), destination, error);
}

bool CopyTree(const std::filesystem::path& source, const std::filesystem::path& target,
              std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(target, ec);
    if (ec)
    {
        error = "could not create update install directory";
        return false;
    }
    for (std::filesystem::recursive_directory_iterator it(source, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto relative = it->path().lexically_relative(source);
        if (!SafeRelativePath(relative))
        {
            error = "source install contains an unsafe relative path";
            return false;
        }
        if (IsProtectedUserPath(relative.generic_string()))
        {
            if (it->is_directory(ec) && !ec)
            {
                it.disable_recursion_pending();
            }
            ec.clear();
            continue;
        }
        if (!CopyTreeEntry(*it, source, target, error))
        {
            return false;
        }
    }
    if (ec)
    {
        error = "could not enumerate the current install";
        return false;
    }
    return true;
}

bool CopyPayloadEntry(const std::filesystem::path& source, const std::filesystem::path& relative,
                      const std::filesystem::path& target, std::string& error)
{
    const std::string relative_text = relative.generic_string();
    if (IsProtectedUserPath(relative_text))
    {
        return true;
    }
    const std::filesystem::path destination = target / relative;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(source, ec);
    if (ec || std::filesystem::is_symlink(status))
    {
        error = "staged update payload contains an unsupported link";
        return false;
    }
    if (std::filesystem::is_directory(status))
    {
        std::filesystem::create_directories(destination, ec);
        if (ec)
        {
            error = std::format("could not create directory {}", destination.string());
            return false;
        }
        return true;
    }
    if (!std::filesystem::is_regular_file(status))
    {
        error = "staged update payload contains an unsupported entry";
        return false;
    }
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec)
    {
        error = std::format("could not create directory for {}", destination.string());
        return false;
    }
    std::filesystem::copy_file(source, destination,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error = std::format("could not install update file {}", relative_text);
        return false;
    }
    if (relative_text == ReleaseExecutableName())
    {
        MarkExecutable(destination);
    }
    return true;
}

bool OverlayPayload(const std::filesystem::path& payload_dir, const std::filesystem::path& new_dir,
                    std::string& error)
{
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(payload_dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto relative = it->path().lexically_relative(payload_dir);
        if (!SafeRelativePath(relative))
        {
            error = "staged update payload contains an unsafe path";
            return false;
        }
        if (!CopyPayloadEntry(it->path(), relative, new_dir, error))
        {
            return false;
        }
    }
    if (ec)
    {
        error = "could not enumerate the staged update payload";
        return false;
    }
    return true;
}

void RemoveQuietly(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}

} // namespace

UpdateDirectories ResolveUpdateDirectories(const std::filesystem::path& install_dir)
{
    const std::filesystem::path clean = core::os::NormalizeDirectoryPath(install_dir);
    if (clean.empty())
    {
        return {};
    }
    return UpdateDirectories{
        .install_dir = clean,
        .staging_dir = SiblingPath(clean, ".update-staging"),
        .backup_dir = SiblingPath(clean, ".previous"),
    };
}

namespace
{
[[nodiscard]] bool CreateStagingDirectory(const std::filesystem::path& staged, std::string& error)
{
    if (!RemovePathChecked(staged, error))
    {
        error = std::format("cannot replace stale update staging folder: {}", error);
        return false;
    }
    std::error_code create_ec;
    std::filesystem::create_directories(staged, create_ec);
    if (create_ec)
    {
        error = std::format("cannot create update staging folder \"{}\": {}. Move the game to a "
                            "writable folder or update it with the installer.",
                            staged.string(), create_ec.message());
        return false;
    }
    return true;
}

[[nodiscard]] bool PrepareCommitDirectories(const std::filesystem::path& install,
                                            const std::filesystem::path& staged,
                                            const std::filesystem::path& backup, std::string& error)
{
    if (!DisjointDirectories(install, staged, backup))
    {
        error = "invalid update install, staging or backup directory";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(install, ec) || !HasExecutable(staged))
    {
        error = "prepared update install is incomplete";
        return false;
    }
    CleanupLegacyUpdateDirs(install);
    std::string remove_error;
    if (!RemovePathChecked(backup, remove_error))
    {
        error = std::format("cannot remove stale backup: {}", remove_error);
        return false;
    }
    return true;
}

struct CrossDeviceApply
{
    bool applied = false;
    std::string message;
};

[[nodiscard]] CrossDeviceApply ApplyUpdateAcrossDevices(const std::filesystem::path& install,
                                                        const std::filesystem::path& staged,
                                                        std::string failure)
{
    const std::filesystem::path swap_tmp = SiblingPath(install, ".update-swap");
    RemoveQuietly(swap_tmp);
    std::string copy_error;
    bool moved = false;
    if (CopyTree(staged, swap_tmp, copy_error) && HasExecutable(swap_tmp))
    {
        std::error_code swap_ec;
        std::filesystem::rename(swap_tmp, install, swap_ec);
        if (!swap_ec)
        {
            moved = true;
            RemoveQuietly(staged);
        }
        else
        {
            failure = std::format("could not apply update after cross-device copy: {}",
                                  swap_ec.message());
        }
    }
    else if (!copy_error.empty())
    {
        failure = std::format("could not stage update on the install filesystem: {}", copy_error);
    }
    RemoveQuietly(swap_tmp);
    if (moved)
    {
        return {.applied = true, .message = {}};
    }
    return {.applied = false, .message = std::move(failure)};
}

void MoveProtectedEntry(const std::filesystem::path& from, const std::filesystem::path& to,
                        bool is_dir)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(from, ec);
    if (ec || status.type() == std::filesystem::file_type::not_found)
    {
        return;
    }
    if (std::filesystem::exists(std::filesystem::symlink_status(to, ec)))
    {
        return;
    }
    ec.clear();
    std::filesystem::rename(from, to, ec);
    if (!ec)
    {
        return;
    }
    std::string copy_error;
    if (is_dir && std::filesystem::is_directory(status))
    {
        (void)CopyTree(from, to, copy_error);
    }
    else
    {
        (void)CopyRegularEntry(from, to, copy_error);
    }
}

void RestoreProtectedUserData(const std::filesystem::path& from_dir,
                              const std::filesystem::path& to_dir)
{
    for (const std::string_view name : kApplyProtectedDirs)
    {
        MoveProtectedEntry(from_dir / name, to_dir / name, true);
    }
    for (const std::string_view name : kApplyProtectedFiles)
    {
        MoveProtectedEntry(from_dir / name, to_dir / name, false);
    }
}

UpdateApplyResult AppliedUpdateResult(const std::filesystem::path& install,
                                      const std::filesystem::path& backup)
{
    return UpdateApplyResult{.ok = true,
                             .prepared = true,
                             .applied = true,
                             .needs_restart = true,
                             .new_dir = install,
                             .backup_dir = backup,
                             .message = "Update applied; restart to use it"};
}

UpdateApplyResult RestorePreviousInstall(const std::filesystem::path& install,
                                         const std::filesystem::path& staged,
                                         const std::filesystem::path& backup, std::string failure)
{
    std::error_code restore_ec;
    std::filesystem::rename(backup, install, restore_ec);
    if (restore_ec)
    {
        return ApplyFailure(std::format("{}; could not restore previous install: {}", failure,
                                        restore_ec.message()),
                            staged, backup);
    }
    return ApplyFailure(std::format("{}; restored previous install", failure), staged, backup);
}
} // namespace

UpdateApplyResult PrepareStagedUpdate(const std::filesystem::path& install_dir,
                                      const std::filesystem::path& payload_dir,
                                      const std::filesystem::path& new_dir,
                                      const std::filesystem::path& backup_dir)
{
    const std::filesystem::path install = core::os::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path payload = core::os::NormalizeDirectoryPath(payload_dir);
    const std::filesystem::path staged = core::os::NormalizeDirectoryPath(new_dir);
    const std::filesystem::path backup = core::os::NormalizeDirectoryPath(backup_dir);
    if (!DisjointDirectories(install, staged, backup))
    {
        return ApplyFailure("invalid update install, staging or backup directory", staged, backup);
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(install, ec))
    {
        return ApplyFailure("current install directory does not exist", staged, backup);
    }
    if (!std::filesystem::is_directory(payload, ec) || !HasExecutable(payload))
    {
        return ApplyFailure("staged update payload is incomplete", staged, backup);
    }
    CleanupLegacyUpdateDirs(install);
    std::string stage_error;
    if (!CreateStagingDirectory(staged, stage_error))
    {
        return ApplyFailure(std::move(stage_error), staged, backup);
    }
    std::string error;
    if (!CopyTree(install, staged, error) || !OverlayPayload(payload, staged, error) ||
        !HasExecutable(staged))
    {
        RemoveQuietly(staged);
        return ApplyFailure(error.empty() ? "staged update is incomplete" : std::move(error),
                            staged, backup);
    }
    return UpdateApplyResult{.ok = true,
                             .prepared = true,
                             .applied = false,
                             .needs_restart = true,
                             .new_dir = staged,
                             .backup_dir = backup,
                             .message = "Update prepared; restart to install it"};
}

UpdateApplyResult CommitPreparedUpdate(const std::filesystem::path& install_dir,
                                       const std::filesystem::path& new_dir,
                                       const std::filesystem::path& backup_dir)
{
    const std::filesystem::path install = core::os::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path staged = core::os::NormalizeDirectoryPath(new_dir);
    const std::filesystem::path backup = core::os::NormalizeDirectoryPath(backup_dir);
    std::string prepare_error;
    if (!PrepareCommitDirectories(install, staged, backup, prepare_error))
    {
        return ApplyFailure(std::move(prepare_error), staged, backup);
    }
    std::error_code ec;
    std::filesystem::rename(install, backup, ec);
    if (ec)
    {
        return ApplyFailure(std::format("could not back up the current install: {}", ec.message()),
                            staged, backup);
    }
    ec.clear();
    std::filesystem::rename(staged, install, ec);
    if (ec)
    {
        std::string failure = std::format("could not apply update: {}", ec.message());
        if (ec == std::errc::cross_device_link)
        {
            CrossDeviceApply cross_device =
                ApplyUpdateAcrossDevices(install, staged, std::move(failure));
            if (cross_device.applied)
            {
                RestoreProtectedUserData(backup, install);
                return AppliedUpdateResult(install, backup);
            }
            failure = std::move(cross_device.message);
        }
        return RestorePreviousInstall(install, staged, backup, std::move(failure));
    }
    RestoreProtectedUserData(backup, install);
    return AppliedUpdateResult(install, backup);
}

UpdateApplyResult RollbackUpdate(const std::filesystem::path& install_dir,
                                 const std::filesystem::path& backup_dir)
{
    const std::filesystem::path install = core::os::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path backup = core::os::NormalizeDirectoryPath(backup_dir);
    if (install.empty() || backup.empty() || install == backup ||
        core::os::PathIsSameOrInside(install, backup) ||
        core::os::PathIsSameOrInside(backup, install))
    {
        return ApplyFailure("invalid update install or backup directory", install, backup);
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(backup, ec))
    {
        return ApplyFailure("no previous install backup was found", install, backup);
    }
    const std::filesystem::path temp_dir = SiblingPath(install, ".rollback-tmp");
    RemoveQuietly(temp_dir);
    if (std::filesystem::exists(install, ec))
    {
        std::filesystem::rename(install, temp_dir, ec);
        if (ec)
        {
            return ApplyFailure(
                std::format("could not move the current install aside: {}", ec.message()), install,
                backup);
        }
    }
    std::filesystem::rename(backup, install, ec);
    if (ec)
    {
        std::error_code restore_ec;
        if (std::filesystem::exists(temp_dir, restore_ec))
        {
            std::filesystem::rename(temp_dir, install, restore_ec);
        }
        return ApplyFailure(std::format("could not restore the previous install: {}", ec.message()),
                            install, backup);
    }
    RestoreProtectedUserData(temp_dir, install);
    RemoveQuietly(temp_dir);
    return UpdateApplyResult{.ok = true,
                             .prepared = false,
                             .applied = false,
                             .needs_restart = true,
                             .new_dir = install,
                             .backup_dir = backup,
                             .message = "Restored the previous install"};
}

void MarkExecutable(const std::filesystem::path& path)
{
    core::os::MarkFileExecutable(path);
}

namespace
{
[[nodiscard]] bool IsRegularFileNonSymlink(const std::filesystem::path& path) noexcept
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

[[nodiscard]] bool AtomicSwapRegularFile(const std::filesystem::path& staged_file,
                                         const std::filesystem::path& target_file,
                                         std::string& error_out)
{
    std::error_code ec;
    std::filesystem::rename(staged_file, target_file, ec);
    if (!ec)
    {
        return true;
    }
    const std::filesystem::path displaced =
        target_file.parent_path() / (target_file.filename().string() + ".hotfix-old");
    RemoveQuietly(displaced);
    std::error_code move_ec;
    const bool had_target = std::filesystem::exists(target_file, move_ec) && !move_ec;
    if (had_target)
    {
        std::filesystem::rename(target_file, displaced, move_ec);
        if (move_ec)
        {
            error_out = std::format(R"(could not move active file "{}" aside: {})",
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
        error_out = std::format(R"(could not install staged file "{}": {})",
                                core::fs::PathUTF8(target_file), ec.message());
        return false;
    }
    RemoveQuietly(displaced);
    return true;
}

[[nodiscard]] GameModuleHotfixResult HotfixFailure(std::string message, std::string version = {},
                                                   std::string sha256 = {})
{
    return GameModuleHotfixResult{
        .ok = false,
        .installed = false,
        .version = std::move(version),
        .archive_sha256 = std::move(sha256),
        .installed_module_path = {},
        .backup_module_path = {},
        .message = std::move(message),
    };
}
} // namespace

bool InstallGameModuleFileAtomic(const std::filesystem::path& candidate_module_path,
                                 const std::filesystem::path& install_dir,
                                 std::string_view module_filename,
                                 const std::filesystem::path& notice_source_path,
                                 std::filesystem::path& backup_path_out, std::string& error_out)
{
    backup_path_out.clear();
    error_out.clear();
    const std::string target_name =
        module_filename.empty() ? DefaultGameModuleFileName() : std::string(module_filename);
    if (candidate_module_path.empty() || install_dir.empty() || target_name.empty() ||
        target_name.find('/') != std::string::npos || target_name.find('\\') != std::string::npos ||
        target_name.find("..") != std::string::npos)
    {
        error_out = "invalid game module hotfix install arguments";
        return false;
    }
    if (!IsRegularFileNonSymlink(candidate_module_path))
    {
        error_out = "staged game module candidate is missing or invalid";
        return false;
    }
    const std::filesystem::path clean_install = core::os::NormalizeDirectoryPath(install_dir);
    std::error_code ec;
    std::filesystem::create_directories(clean_install, ec);
    if (ec)
    {
        error_out = std::format(R"(could not prepare install directory "{}": {})",
                                core::fs::PathUTF8(clean_install), ec.message());
        return false;
    }
    const std::filesystem::path target_path = clean_install / target_name;
    const std::filesystem::path staging_path = clean_install / (target_name + ".hotfix-new");
    const std::filesystem::path backup_path = clean_install / (target_name + ".previous");
    RemoveQuietly(staging_path);
    std::filesystem::copy_file(candidate_module_path, staging_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error_out = std::format(R"(could not copy game module hotfix into install folder: {})",
                                ec.message());
        return false;
    }
    MarkExecutable(staging_path);

    const bool had_previous = IsRegularFileNonSymlink(target_path);
    if (had_previous)
    {
        const std::filesystem::path backup_tmp = clean_install / (target_name + ".previous.tmp");
        RemoveQuietly(backup_tmp);
        std::filesystem::copy_file(target_path, backup_tmp,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (ec)
        {
            RemoveQuietly(staging_path);
            error_out = std::format("could not back up active game module: {}", ec.message());
            return false;
        }
        MarkExecutable(backup_tmp);
        if (!AtomicSwapRegularFile(backup_tmp, backup_path, error_out))
        {
            RemoveQuietly(backup_tmp);
            RemoveQuietly(staging_path);
            return false;
        }
    }
    if (!AtomicSwapRegularFile(staging_path, target_path, error_out))
    {
        RemoveQuietly(staging_path);
        return false;
    }
    if (!notice_source_path.empty() && IsRegularFileNonSymlink(notice_source_path))
    {
        const std::filesystem::path notice_tmp = clean_install / "NOTICE-game.hotfix-new";
        RemoveQuietly(notice_tmp);
        std::error_code notice_ec;
        std::filesystem::copy_file(notice_source_path, notice_tmp,
                                   std::filesystem::copy_options::overwrite_existing, notice_ec);
        if (!notice_ec)
        {
            std::string notice_err;
            if (!AtomicSwapRegularFile(notice_tmp, clean_install / "NOTICE-game", notice_err))
            {
                RemoveQuietly(notice_tmp);
            }
        }
    }
    if (had_previous)
    {
        backup_path_out = backup_path;
    }
    return true;
}

GameModuleHotfixResult InstallGameModuleArchive(const std::filesystem::path& archive_path,
                                                std::string_view expected_sha256,
                                                const std::filesystem::path& install_dir,
                                                const std::filesystem::path& work_root,
                                                const GameModuleValidateFn& validate_fn,
                                                std::string_view module_filename)
{
    if (!validate_fn)
    {
        return HotfixFailure("game module hotfix install requires a probe validator");
    }
    if (archive_path.empty() || install_dir.empty() || work_root.empty())
    {
        return HotfixFailure("missing game module hotfix archive, install, or work path");
    }
    std::string read_error;
    const auto raw_bytes = core::fs::ReadFileBytes(archive_path, &read_error);
    if (!raw_bytes)
    {
        return HotfixFailure(read_error.empty() ? "could not read game module hotfix archive"
                                                : std::move(read_error));
    }
    const auto byte_span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(raw_bytes->data()), raw_bytes->size());
    if (!VerifySHA256(byte_span, expected_sha256))
    {
        return HotfixFailure("game module hotfix archive failed SHA-256 verification");
    }
    std::filesystem::path work_dir;
    std::string dir_error;
    if (!core::os::CreateUniqueDirectory(work_root, "bof3-game-hotfix-", work_dir, &dir_error))
    {
        return HotfixFailure(dir_error.empty() ? "could not create hotfix staging directory"
                                               : std::move(dir_error));
    }
    auto cleanup = core::memory::MakeScopeExit([&work_dir]() noexcept { RemoveQuietly(work_dir); });
    const std::string target_name =
        module_filename.empty() ? DefaultGameModuleFileName() : std::string(module_filename);
    const UpdateExtractResult extracted =
        ExtractGameModuleArchive(archive_path, work_dir / "extracted", target_name);
    if (!extracted.ok)
    {
        return HotfixFailure(extracted.message);
    }
    const std::filesystem::path candidate = extracted.payload_dir / target_name;
    std::string probe_error;
    if (!validate_fn(candidate, probe_error))
    {
        return HotfixFailure(probe_error.empty() ? "game module hotfix failed probe validation"
                                                 : std::move(probe_error));
    }
    std::filesystem::path backup_path;
    std::string install_error;
    if (!InstallGameModuleFileAtomic(candidate, install_dir, target_name,
                                     extracted.payload_dir / "NOTICE-game", backup_path,
                                     install_error))
    {
        return HotfixFailure(std::move(install_error));
    }
    const std::filesystem::path installed_path =
        core::os::NormalizeDirectoryPath(install_dir) / target_name;
    return GameModuleHotfixResult{
        .ok = true,
        .installed = true,
        .version = {},
        .archive_sha256 = core::string::LowerAscii(expected_sha256),
        .installed_module_path = installed_path,
        .backup_module_path = backup_path,
        .message = std::format("Installed game module hotfix {}", target_name),
    };
}

GameModuleHotfixResult InstallGameModuleHotfix(const UpdateCheck& check,
                                               const std::filesystem::path& install_dir,
                                               const std::filesystem::path& work_root,
                                               const GameModuleValidateFn& validate_fn,
                                               const UpdateFetchFn& fetch,
                                               const UpdateProgressFn& progress, bool force_update,
                                               std::string_view module_filename)
{
    if (!validate_fn)
    {
        return HotfixFailure("game module hotfix install requires a probe validator",
                             check.latest_version);
    }
    if (install_dir.empty())
    {
        return HotfixFailure("game module hotfix install directory is empty", check.latest_version);
    }
    const std::string target_name =
        module_filename.empty() ? DefaultGameModuleFileName() : std::string(module_filename);
    const UpdateStaged staged =
        StageGameModuleUpdate(check, work_root, fetch, progress, force_update, target_name);
    if (!staged.ok)
    {
        return HotfixFailure(staged.message, check.latest_version);
    }
    auto cleanup =
        core::memory::MakeScopeExit([&staged]() noexcept { RemoveQuietly(staged.work_dir); });
    const std::filesystem::path candidate = staged.payload_dir / target_name;
    if (progress)
    {
        progress(UpdatePhase::Applying);
    }
    std::string probe_error;
    if (!validate_fn(candidate, probe_error))
    {
        if (progress)
        {
            progress(UpdatePhase::Failed);
        }
        return HotfixFailure(probe_error.empty() ? "game module hotfix failed probe validation"
                                                 : std::move(probe_error),
                             staged.version, staged.archive_sha256);
    }
    std::filesystem::path backup_path;
    std::string install_error;
    if (!InstallGameModuleFileAtomic(candidate, install_dir, target_name,
                                     staged.payload_dir / "NOTICE-game", backup_path,
                                     install_error))
    {
        if (progress)
        {
            progress(UpdatePhase::Failed);
        }
        return HotfixFailure(std::move(install_error), staged.version, staged.archive_sha256);
    }
    if (progress)
    {
        progress(UpdatePhase::Ready);
    }
    const std::filesystem::path installed_path =
        core::os::NormalizeDirectoryPath(install_dir) / target_name;
    return GameModuleHotfixResult{
        .ok = true,
        .installed = true,
        .version = staged.version,
        .archive_sha256 = staged.archive_sha256,
        .installed_module_path = installed_path,
        .backup_module_path = backup_path,
        .message = std::format("Installed game module hotfix {}", staged.version),
    };
}

} // namespace runtime
