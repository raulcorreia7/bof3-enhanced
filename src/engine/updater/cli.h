#pragma once

#include "engine/updater/update.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace runtime
{

struct UpdateCliFlags
{
    bool check_update = false;
    bool download_update = false;
    bool update_on_next_launch = false;
    bool force_update = false;
    std::string channel_override;
    std::filesystem::path update_dir_override;
    std::string error;
};

[[nodiscard]] bool IsUpdateOnlyCliFlag(std::string_view arg) noexcept;
void ParseUpdateFlags(std::span<const std::string> args, UpdateCliFlags& out);

struct StageNextLaunchRequest
{
    std::filesystem::path install_dir;
    std::filesystem::path data_root;
    std::filesystem::path temp_root;
    std::string channel;
    bool force_update = false;
    std::string_view command;
};

struct StageNextLaunchResult
{
    int exit_code = 0;
    bool staged = false;
    std::string message;
};

[[nodiscard]] bool ShouldStageUpdate(const UpdateCheck& check, bool force) noexcept;
[[nodiscard]] StageNextLaunchResult StageUpdateForNextLaunch(const StageNextLaunchRequest& request,
                                                             const UpdateCheck& check,
                                                             const UpdateFetchFn& fetch);

} // namespace runtime
