#include "base/os/file_watcher_os_internal.h"
#include "base/os/os.h"
#include "base/os/os_internal.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <time.h> // NOLINT(modernize-deprecated-headers)
#include <vector>

namespace core
{

void RecordObservedThread() {}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
    return {};
}

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> /*out*/) noexcept
{
    return 0U;
}

bool ReadRegularFileStamp(const std::filesystem::path& path, RegularFileStamp& out) noexcept
{
    if (path.empty())
    {
        return false;
    }
    struct stat sb{};
    if (::stat(path.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0)
    {
        return false;
    }
    out = RegularFileStamp{};
    out.size = static_cast<std::uint64_t>(sb.st_size);
    out.dev = static_cast<std::uint64_t>(sb.st_dev);
    out.ino = static_cast<std::uint64_t>(sb.st_ino);
    out.mtime_sec = static_cast<std::int64_t>(sb.st_mtim.tv_sec);
    out.mtime_nsec = static_cast<std::int64_t>(sb.st_mtim.tv_nsec);
    out.ctime_sec = static_cast<std::int64_t>(sb.st_ctim.tv_sec);
    out.ctime_nsec = static_cast<std::int64_t>(sb.st_ctim.tv_nsec);
    return true;
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    return RawProcessCounters{};
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
    ProcessBinaryInfo info;
    info.status = "not supported yet";
    return info;
}

ProcessImageRange ImageRangeForAddress(const void* /*address*/) noexcept
{
    return MainExecutableImageRange();
}

std::filesystem::path MainExecutablePath()
{
    return {};
}

std::string_view SharedLibraryExtension() noexcept
{
    return "so";
}

void ConfigureCurrentThreadForPacing() noexcept {}

void ConfigureCurrentThreadForBackground() noexcept {}

unsigned int AvailableHardwareThreads() noexcept
{
    return std::thread::hardware_concurrency();
}

std::filesystem::path ModuleDirectoryForAddress(const void* /*address*/)
{
    return {};
}

std::vector<std::string> ReadDrmFdinfoTexts()
{
    return {};
}

std::filesystem::path UserDataDirectory(std::string_view app_name)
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

std::filesystem::path LocalCacheDirectory(std::string_view app_name)
{
    if (app_name.empty())
    {
        return std::filesystem::path("/tmp");
    }
    return std::filesystem::path("/tmp") / app_name;
}

namespace detail
{

bool SupportsSignalCrashHandlers() noexcept
{
    return false;
}

std::size_t CaptureSignalCrashStack(void* /*context*/, std::span<std::uintptr_t> /*out*/) noexcept
{
    return 0U;
}

void InstallSanitizerDeathHandler() noexcept {}

std::int64_t InitialSleepMarginNs() noexcept
{
    return 500'000;
}

void CoarseSleepNs(std::int64_t coarse_ns) noexcept
{
    constexpr std::int64_t kNsPerSec = 1'000'000'000;
    timespec req{
        .tv_sec = static_cast<time_t>(coarse_ns / kNsPerSec),
        .tv_nsec = static_cast<long>(coarse_ns % kNsPerSec),
    };
    timespec rem{};
    while (nanosleep(&req, &rem) == -1 && errno == EINTR)
    {
        req = rem;
    }
}

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
    return {};
}

std::string FindLoadedElfBuildID(const std::filesystem::path& /*binary_path*/)
{
    return {};
}

std::uint64_t StatMtimeNs(const struct stat& st) noexcept
{
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    const auto sec = static_cast<std::uint64_t>(st.st_mtim.tv_sec);
    const auto nsec = static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
    return (sec * kNsPerSec) + nsec;
}

} // namespace detail
} // namespace core
