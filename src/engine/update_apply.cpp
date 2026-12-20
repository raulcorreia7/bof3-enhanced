#include "base/os.h"
#include "engine/update.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace engine
{
namespace
{
constexpr std::string_view kProtectedDirs[] = {"saves", "guides", "states", "crashes", "cache"};
constexpr std::string_view kProtectedFiles[] = {"bof3.toml", "portable.txt", "bof3.log",
                                                "bof3.previous.log"};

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

void MarkExecutable(const std::filesystem::path& path)
{
#if CORE_PLATFORM_WINDOWS
    (void)path;
#else
    std::error_code ec;
    const auto current = std::filesystem::status(path, ec).permissions();
    if (ec)
    {
        return;
    }
    std::filesystem::permissions(path,
                                 current | std::filesystem::perms::owner_exec |
                                     std::filesystem::perms::group_exec |
                                     std::filesystem::perms::others_exec,
                                 std::filesystem::perm_options::replace, ec);
#endif
}

std::filesystem::path SiblingPath(const std::filesystem::path& path, std::string_view suffix)
{
    std::string text = path.string();
    text += suffix;
    return {std::move(text)};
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
    if (std::ranges::find(kProtectedDirs, first) != std::end(kProtectedDirs))
    {
        return true;
    }
    return slash == std::string_view::npos &&
           std::ranges::find(kProtectedFiles, relative) != std::end(kProtectedFiles);
}

bool DisjointDirectories(const std::filesystem::path& install_dir,
                         const std::filesystem::path& new_dir,
                         const std::filesystem::path& backup_dir)
{
    return !install_dir.empty() && !new_dir.empty() && !backup_dir.empty() &&
           install_dir != new_dir && install_dir != backup_dir && new_dir != backup_dir;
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
    return std::ranges::all_of(relative,
                               [](const auto& part)
                               {
                                   const std::string text = part.string();
                                   return !text.empty() && text != "." && text != ".." &&
                                          !text.ends_with('.') && !text.ends_with(' ') &&
                                          text.find(':') == std::string::npos &&
                                          text.find('\\') == std::string::npos;
                               });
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

UpdateApplyResult PrepareStagedUpdate(const std::filesystem::path& install_dir,
                                      const std::filesystem::path& payload_dir,
                                      const std::filesystem::path& new_dir,
                                      const std::filesystem::path& backup_dir)
{
    if (!DisjointDirectories(install_dir, new_dir, backup_dir))
    {
        return ApplyFailure("invalid update install, staging or backup directory", new_dir,
                            backup_dir);
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(install_dir, ec))
    {
        return ApplyFailure("current install directory does not exist", new_dir, backup_dir);
    }
    if (!std::filesystem::is_directory(payload_dir, ec) || !HasExecutable(payload_dir))
    {
        return ApplyFailure("staged update payload is incomplete", new_dir, backup_dir);
    }
    RemoveQuietly(new_dir);
    std::string error;
    if (!CopyTree(install_dir, new_dir, error) || !OverlayPayload(payload_dir, new_dir, error) ||
        !HasExecutable(new_dir))
    {
        RemoveQuietly(new_dir);
        return ApplyFailure(error.empty() ? "staged update is incomplete" : std::move(error),
                            new_dir, backup_dir);
    }
    return UpdateApplyResult{.ok = true,
                             .prepared = true,
                             .applied = false,
                             .needs_restart = true,
                             .new_dir = new_dir,
                             .backup_dir = backup_dir,
                             .message = "Prepared update install"};
}

UpdateApplyResult CommitPreparedUpdate(const std::filesystem::path& install_dir,
                                       const std::filesystem::path& new_dir,
                                       const std::filesystem::path& backup_dir)
{
    if (!DisjointDirectories(install_dir, new_dir, backup_dir))
    {
        return ApplyFailure("invalid update install, staging or backup directory", new_dir,
                            backup_dir);
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(install_dir, ec) || !HasExecutable(new_dir))
    {
        return ApplyFailure("prepared update install is incomplete", new_dir, backup_dir);
    }
    RemoveQuietly(backup_dir);
    std::filesystem::rename(install_dir, backup_dir, ec);
    if (ec)
    {
        return ApplyFailure("could not back up the current install", new_dir, backup_dir);
    }
    std::filesystem::rename(new_dir, install_dir, ec);
    if (ec)
    {
        std::error_code restore_ec;
        std::filesystem::rename(backup_dir, install_dir, restore_ec);
        return ApplyFailure(restore_ec ? "could not apply update or restore previous install"
                                       : "could not apply update; restored previous install",
                            new_dir, backup_dir);
    }
    return UpdateApplyResult{.ok = true,
                             .prepared = true,
                             .applied = true,
                             .needs_restart = true,
                             .new_dir = install_dir,
                             .backup_dir = backup_dir,
                             .message = "Update applied; restart to use it"};
}

UpdateApplyResult RollbackUpdate(const std::filesystem::path& install_dir,
                                 const std::filesystem::path& backup_dir)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(backup_dir, ec))
    {
        return ApplyFailure("no previous install backup was found", {}, backup_dir);
    }
    const std::filesystem::path temp_dir = SiblingPath(install_dir, ".rollback-tmp");
    RemoveQuietly(temp_dir);
    if (std::filesystem::exists(install_dir, ec))
    {
        std::filesystem::rename(install_dir, temp_dir, ec);
        if (ec)
        {
            return ApplyFailure("could not move the current install aside", {}, backup_dir);
        }
    }
    std::filesystem::rename(backup_dir, install_dir, ec);
    if (ec)
    {
        std::error_code restore_ec;
        if (std::filesystem::exists(temp_dir, restore_ec))
        {
            std::filesystem::rename(temp_dir, install_dir, restore_ec);
        }
        return ApplyFailure("could not restore the previous install", {}, backup_dir);
    }
    RemoveQuietly(temp_dir);
    return UpdateApplyResult{.ok = true,
                             .prepared = false,
                             .applied = false,
                             .needs_restart = true,
                             .new_dir = install_dir,
                             .backup_dir = backup_dir,
                             .message = "Restored the previous install"};
}

UpdateApplyResult ApplyStagedUpdate(const std::filesystem::path& install_dir,
                                    const std::filesystem::path& payload_dir,
                                    const std::filesystem::path& backup_dir)
{
    const std::filesystem::path new_dir = SiblingPath(install_dir, ".update-new");
    const std::filesystem::path backup =
        backup_dir.empty() ? SiblingPath(install_dir, ".previous") : backup_dir;
    UpdateApplyResult prepared = PrepareStagedUpdate(install_dir, payload_dir, new_dir, backup);
    if (!prepared.ok)
    {
        return prepared;
    }
#if CORE_PLATFORM_WINDOWS
    prepared.message = "Update prepared; restart to apply it";
    return prepared;
#else
    UpdateApplyResult committed = CommitPreparedUpdate(install_dir, new_dir, backup);
    if (!committed.ok)
    {
        RemoveQuietly(new_dir);
    }
    return committed;
#endif
}

} // namespace engine
