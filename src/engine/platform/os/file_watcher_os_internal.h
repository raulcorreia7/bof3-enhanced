#pragma once

#include "engine/platform/os/file_watcher_os.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

struct stat;

namespace core::os::detail
{

using DirVisitFn = void (*)(const std::filesystem::path& abs_dir, bool is_root, void* user);

[[nodiscard]] std::string JoinRelativeKey(std::string_view prefix, std::string_view name);
[[nodiscard]] std::filesystem::path WatchParentDir(const std::filesystem::path& file_path);
[[nodiscard]] std::string WatchTargetName(const std::filesystem::path& file_path);

[[nodiscard]] bool DirectoryExistsOs(const std::filesystem::path& dir) noexcept;
[[nodiscard]] NativeScanResult ScanFileOs(const std::filesystem::path& path);
[[nodiscard]] NativeScanResult ScanDirectoryOs(const std::filesystem::path& dir,
                                               std::span<const std::string> extensions,
                                               bool recursive, DirVisitFn on_dir = nullptr,
                                               void* user = nullptr);

[[nodiscard]] std::uint64_t StatMtimeNs(const struct stat& st) noexcept;

} // namespace core::os::detail
