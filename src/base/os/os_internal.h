#pragma once

#include "base/os/os.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace core
{
namespace detail
{
inline constexpr std::size_t kMaxStack = 32;
inline constexpr int kHelperWaitAttempts = 600;
inline constexpr int kHelperDelayMs = 100;
inline constexpr int kExecFailureExitCode = 127;

void StoreCrashHandler(CrashHandlerFn handler) noexcept;
[[nodiscard]] CrashHandlerFn LoadCrashHandler() noexcept;
void SetProcessError(std::string* error_out, std::string_view message);

[[nodiscard]] unsigned long ProcessIDForNames() noexcept;
void MarkExecutable(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool WaitForParentExit(unsigned long pid) noexcept;
[[nodiscard]] bool LaunchDetached(const std::filesystem::path& executable,
                                  const std::vector<std::string>& args, bool helper,
                                  std::string* error_out);
[[nodiscard]] bool LaunchHelperProcess(const std::filesystem::path& helper_exe,
                                       const std::vector<std::string>& helper_args,
                                       std::string& error_out);
void CleanupUpdateHelperDir(char** argv) noexcept;
} // namespace detail
} // namespace core
