#include "engine/updater/cli.h"

#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"

#include <cstddef>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace runtime
{
namespace
{

constexpr std::string_view kUpdateChannelArgPrefix = "--update-channel=";
constexpr std::string_view kUpdateDirArgPrefix = "--update-dir=";

void ApplyChannelOverride(std::string_view raw, UpdateCliFlags& out)
{
    const std::string lowered = core::string::LowerAscii(core::string::TrimAscii(raw));
    if (!IsValidUpdateChannel(lowered))
    {
        out.error = "--update-channel must be one of: stable, beta, dev";
        return;
    }
    out.channel_override = lowered;
}

StageNextLaunchResult PersistPendingStageManifest(const StageNextLaunchRequest& request,
                                                  const UpdateCheck& check,
                                                  const UpdateDirectories& layout,
                                                  const std::string& archive_sha256)
{
    const PendingUpdateManifest manifest{
        .version = check.latest_version,
        .tag = check.tag,
        .staging_dir = layout.staging_dir,
        .backup_dir = layout.backup_dir,
        .archive_sha256 = archive_sha256,
        .apply_on_next_launch = true,
        .forced = request.force_update,
        .channel = request.channel,
    };
    std::string write_error;
    if (!WritePendingUpdate(request.data_root, manifest, write_error))
    {
        core::os::RemoveDirectoryQuietly(layout.staging_dir);
        return {.exit_code = 1, .staged = false, .message = write_error};
    }
    return {.exit_code = 0,
            .staged = true,
            .message = std::format("staged {} for next launch", check.latest_version)};
}

} // namespace

bool IsUpdateOnlyCliFlag(std::string_view arg) noexcept
{
    return arg == "--check-update" || arg == "--download-update" ||
           arg == "--update-on-next-launch" || arg == "--force-update" ||
           arg.starts_with(kUpdateChannelArgPrefix);
}

void ParseUpdateFlags(std::span<const std::string> args, UpdateCliFlags& out)
{
    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--check-update")
        {
            out.check_update = true;
        }
        else if (arg == "--download-update")
        {
            out.download_update = true;
        }
        else if (arg == "--update-on-next-launch")
        {
            out.update_on_next_launch = true;
        }
        else if (arg == "--force-update")
        {
            out.force_update = true;
        }
        else if (arg.starts_with(kUpdateChannelArgPrefix))
        {
            ApplyChannelOverride(arg.substr(kUpdateChannelArgPrefix.size()), out);
        }
        else if (arg == "--update-channel" && i + 1U < args.size())
        {
            ApplyChannelOverride(args[++i], out);
        }
        else if (arg.starts_with(kUpdateDirArgPrefix))
        {
            const std::string_view dir =
                core::string::TrimAscii(arg.substr(kUpdateDirArgPrefix.size()));
            if (dir.empty())
            {
                out.error = "--update-dir requires a directory path";
            }
            else
            {
                out.update_dir_override = std::filesystem::path(dir);
            }
        }
        else if (arg == "--update-dir")
        {
            if (i + 1U < args.size() && !core::string::TrimAscii(args[i + 1U]).empty())
            {
                out.update_dir_override = std::filesystem::path(core::string::TrimAscii(args[++i]));
            }
            else
            {
                out.error = "--update-dir requires a directory path";
            }
        }
    }
}

bool ShouldStageUpdate(const UpdateCheck& check, bool force) noexcept
{
    if (check.update_available)
    {
        return true;
    }
    return force && CompareVersions(check.latest_version, check.current_version) == 0;
}

StageNextLaunchResult StageUpdateForNextLaunch(const StageNextLaunchRequest& request,
                                               const UpdateCheck& check, const UpdateFetchFn& fetch)
{
    if (!ShouldStageUpdate(check, request.force_update))
    {
        return {.exit_code = 0,
                .staged = false,
                .message = std::format("already up to date ({})", check.current_version)};
    }
    if (request.temp_root.empty())
    {
        return {.exit_code = 1,
                .staged = false,
                .message = "no writable temporary folder is available for the update"};
    }
    const UpdateStaged staged =
        StageUpdate(check, request.temp_root, fetch, {}, request.force_update);
    if (!staged.ok)
    {
        return {.exit_code = 1, .staged = false, .message = staged.message};
    }
    const UpdateDirectories layout = ResolveUpdateDirectories(request.install_dir);
    const UpdateApplyResult prepared = PrepareStagedUpdate(layout.install_dir, staged.payload_dir,
                                                           layout.staging_dir, layout.backup_dir);
    if (!staged.work_dir.empty())
    {
        core::os::RemoveDirectoryQuietly(staged.work_dir);
    }
    if (!prepared.ok)
    {
        return {.exit_code = 1, .staged = false, .message = prepared.message};
    }
    return PersistPendingStageManifest(request, check, layout, staged.archive_sha256);
}

} // namespace runtime
