#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace frontend
{

/// Launch a replacement process for the current executable (used after an in-place update).
[[nodiscard]] bool RelaunchDetached(const std::filesystem::path& executable,
                                    const std::vector<std::string>& args,
                                    std::string* error_out = nullptr);

/// On Windows, schedule a hidden post-exit helper that waits for this process to exit, swaps the
/// prepared install tree into place with the previous install as a backup, and relaunches.
/// On POSIX updates are already committed by ApplyStagedUpdate and this returns false.
[[nodiscard]] bool ScheduleWindowsSelfUpdate(const std::filesystem::path& install_dir,
                                             const std::filesystem::path& new_dir,
                                             const std::filesystem::path& backup_dir,
                                             const std::filesystem::path& executable,
                                             const std::vector<std::string>& args,
                                             std::string* error_out = nullptr);

} // namespace frontend
