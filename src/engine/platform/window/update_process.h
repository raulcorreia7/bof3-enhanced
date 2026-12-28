#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace platform
{

inline constexpr std::chrono::hours kStaleUpdateTempAge{24};

/// Set a CLI-provided update directory override (wins over BOF3_UPDATE_DIR).
void SetUpdateDirOverride(std::filesystem::path dir);

/// Active CLI update directory override, or empty if unset.
[[nodiscard]] const std::filesystem::path& UpdateDirOverride() noexcept;

/// Writable candidate roots for update downloads, extracted payloads and the self-update helper.
/// Prefers the OS per-user writable data path (avoiding SDL env-cache allocations), then platform
/// temp folders, data_dir and the executable folder.
[[nodiscard]] std::vector<std::filesystem::path>
UpdateTempRootCandidates(const std::filesystem::path& data_dir);

/// First candidate root that exists (or can be created) and allows writing a probe file.
[[nodiscard]] std::filesystem::path
ResolveWritableUpdateTempRoot(const std::filesystem::path& data_dir,
                              std::string* error_out = nullptr);

/// Remove stale update staging/helper folders older than max_age under one root.
void CleanupStaleUpdateTempInRoot(
    const std::filesystem::path& root,
    std::chrono::seconds max_age =
        std::chrono::duration_cast<std::chrono::seconds>(kStaleUpdateTempAge));

/// Remove stale update staging/helper folders under all candidate roots for data_dir.
void CleanupStaleUpdateTemps(const std::filesystem::path& data_dir);

/// Copy the running executable to a writable temp folder, start it detached in update-helper
/// mode, and return immediately. `relaunch_args` excludes argv[0].
[[nodiscard]] bool ScheduleSelfUpdate(
    const std::filesystem::path& install_dir, const std::filesystem::path& staging_dir,
    const std::filesystem::path& backup_dir, const std::filesystem::path& relaunch_executable,
    const std::filesystem::path& source_executable, const std::filesystem::path& cleanup_dir,
    const std::filesystem::path& data_dir, const std::vector<std::string>& relaunch_args,
    std::string* error_out = nullptr);

} // namespace platform
