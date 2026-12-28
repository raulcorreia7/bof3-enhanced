#pragma once

#include "engine/platform/os/os.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace core::os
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
[[nodiscard]] std::string FindLoadedElfBuildID(const std::filesystem::path& binary_path);
[[nodiscard]] std::string ParseInMemoryElfBuildID(std::span<const std::uint8_t> bytes,
                                                  std::size_t align);
[[nodiscard]] ProcessImageRange ComputeMainExecutableImageRange() noexcept;

[[nodiscard]] bool SupportsSignalCrashHandlers() noexcept;
[[nodiscard]] std::size_t CaptureSignalCrashStack(void* context,
                                                  std::span<std::uintptr_t> out) noexcept;
void InstallSanitizerDeathHandler() noexcept;
[[nodiscard]] std::int64_t InitialSleepMarginNs() noexcept;
void CoarseSleepNs(std::int64_t coarse_ns) noexcept;

[[nodiscard]] inline std::filesystem::path XdgUserDataDirectory(std::string_view app_name)
{
    if (app_name.empty())
    {
        return {};
    }
    if (const char* xdg = GetEnv("XDG_DATA_HOME"); xdg != nullptr && xdg[0] != '\0')
    {
        return std::filesystem::path(xdg) / app_name;
    }
    if (const char* home = GetEnv("HOME"); home != nullptr && home[0] != '\0')
    {
        return std::filesystem::path(home) / ".local" / "share" / app_name;
    }
    return {};
}

[[nodiscard]] inline std::string FormatHexLowerBytes(std::span<const std::uint8_t> bytes)
{
    constexpr unsigned kHexShiftBits = 4U;
    constexpr unsigned kHexNibbleMask = 0xFU;
    constexpr std::string_view kLowerHexDigits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const std::uint8_t byte : bytes)
    {
        out.push_back(
            kLowerHexDigits[(static_cast<unsigned>(byte) >> kHexShiftBits) & kHexNibbleMask]);
        out.push_back(kLowerHexDigits[static_cast<unsigned>(byte) & kHexNibbleMask]);
    }
    return out;
}
} // namespace detail
} // namespace core::os
