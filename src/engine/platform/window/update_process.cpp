#include "engine/platform/window/update_process.h"

#include "engine/core/fs/fs.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform
{
namespace
{

void AddCandidate(std::vector<std::filesystem::path>& roots, std::filesystem::path candidate)
{
    candidate = core::os::NormalizeDirectoryPath(candidate);
    if (candidate.empty())
    {
        return;
    }
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(candidate, ec);
    if (!ec)
    {
        candidate = absolute;
    }
    candidate = core::os::NormalizeDirectoryPath(candidate);
    if (!candidate.empty() && std::ranges::find(roots, candidate) == roots.end())
    {
        roots.push_back(std::move(candidate));
    }
}

bool IsUpdateTempEntry(std::string_view name) noexcept
{
    return name.starts_with("bof3-update-");
}

std::filesystem::path s_update_dir_override;

} // namespace

void SetUpdateDirOverride(std::filesystem::path dir)
{
    s_update_dir_override = core::os::NormalizeDirectoryPath(std::move(dir));
}

const std::filesystem::path& UpdateDirOverride() noexcept
{
    return s_update_dir_override;
}

std::vector<std::filesystem::path> UpdateTempRootCandidates(const std::filesystem::path& data_dir)
{
    std::vector<std::filesystem::path> roots;
    if (!s_update_dir_override.empty())
    {
        AddCandidate(roots, s_update_dir_override);
    }
    else if (const char* override_dir = core::os::GetEnv("BOF3_UPDATE_DIR");
             override_dir != nullptr && override_dir[0] != '\0')
    {
        AddCandidate(roots, override_dir);
    }
    if (const std::filesystem::path pref = core::os::UserDataDirectory("bof3-enhanced");
        !pref.empty())
    {
        AddCandidate(roots, pref / "updates");
    }
    std::error_code temp_ec;
    const std::filesystem::path temp_root = std::filesystem::temp_directory_path(temp_ec);
    if (!temp_ec)
    {
        AddCandidate(roots, temp_root / "bof3-enhanced-updates");
    }
    if (const std::filesystem::path cache = core::os::LocalCacheDirectory("bof3-enhanced");
        !cache.empty())
    {
        AddCandidate(roots, cache / "updates");
    }
    if (!data_dir.empty())
    {
        AddCandidate(roots, data_dir / "updates");
    }
    if (const std::filesystem::path exe = core::os::MainExecutablePath(); !exe.empty())
    {
        AddCandidate(roots, exe.parent_path() / "updates");
    }
    return roots;
}

std::filesystem::path ResolveWritableUpdateTempRoot(const std::filesystem::path& data_dir,
                                                    std::string* error_out)
{
    std::string last_error;
    for (const std::filesystem::path& root : UpdateTempRootCandidates(data_dir))
    {
        std::string error;
        if (core::os::EnsureDirectoryWritable(root, &error))
        {
            return root;
        }
        if (last_error.empty())
        {
            last_error = std::move(error);
        }
    }
    if (error_out != nullptr)
    {
        *error_out = last_error.empty()
                         ? std::string("no writable update temporary folder is available")
                         : std::format("no writable update temporary folder: {}", last_error);
    }
    return {};
}

void CleanupStaleUpdateTempInRoot(const std::filesystem::path& root, std::chrono::seconds max_age)
{
    const std::filesystem::path clean_root = core::os::NormalizeDirectoryPath(root);
    if (clean_root.empty())
    {
        return;
    }
    std::error_code ec;
    if (!core::fs::IsDirectory(clean_root))
    {
        return;
    }
    const auto now = std::filesystem::file_time_type::clock::now();
    for (std::filesystem::directory_iterator it(clean_root, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const std::string name = it->path().filename().string();
        if (!IsUpdateTempEntry(name))
        {
            continue;
        }
        std::error_code entry_ec;
        if (!it->is_directory(entry_ec))
        {
            continue;
        }
        const auto modified = it->last_write_time(entry_ec);
        if (entry_ec)
        {
            continue;
        }
        if (now - modified < max_age)
        {
            continue;
        }
        std::error_code remove_ec;
        std::filesystem::remove_all(it->path(), remove_ec);
    }
}

void CleanupStaleUpdateTemps(const std::filesystem::path& data_dir)
{
    for (const std::filesystem::path& root : UpdateTempRootCandidates(data_dir))
    {
        CleanupStaleUpdateTempInRoot(root);
    }
}

bool ScheduleSelfUpdate(const std::filesystem::path& install_dir,
                        const std::filesystem::path& staging_dir,
                        const std::filesystem::path& backup_dir,
                        const std::filesystem::path& relaunch_executable,
                        const std::filesystem::path& source_executable,
                        const std::filesystem::path& cleanup_dir,
                        const std::filesystem::path& data_dir,
                        const std::vector<std::string>& relaunch_args, std::string* error_out)
{
    core::os::SelfUpdateRequest request{
        .install_dir = core::os::NormalizeDirectoryPath(install_dir),
        .staging_dir = core::os::NormalizeDirectoryPath(staging_dir),
        .backup_dir = core::os::NormalizeDirectoryPath(backup_dir),
        .source_executable = source_executable,
        .relaunch_executable = relaunch_executable,
        .cleanup_dir = cleanup_dir,
        .helper_temp_roots = UpdateTempRootCandidates(data_dir),
        .relaunch_args = relaunch_args,
    };
    if (request.install_dir.empty() || request.staging_dir.empty() || request.backup_dir.empty())
    {
        if (error_out != nullptr)
        {
            *error_out = "invalid update install, staging or backup directory";
        }
        return false;
    }
    if (request.install_dir == request.staging_dir || request.install_dir == request.backup_dir ||
        request.staging_dir == request.backup_dir ||
        core::os::PathIsSameOrInside(request.install_dir, request.staging_dir) ||
        core::os::PathIsSameOrInside(request.install_dir, request.backup_dir))
    {
        if (error_out != nullptr)
        {
            *error_out = "update staging and backup folders must be outside the install folder";
        }
        return false;
    }
    return core::os::ScheduleSelfUpdate(request, error_out);
}

} // namespace platform
