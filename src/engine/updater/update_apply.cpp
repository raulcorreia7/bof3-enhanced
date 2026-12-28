#include "engine/core/fs/fs.h"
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

} // namespace runtime
