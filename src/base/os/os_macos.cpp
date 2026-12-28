#include "base/os/os.h"

#include "base/os/file_watcher_os_internal.h"
#include "base/os/os_internal.h"
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <execinfo.h>
#include <filesystem>
#include <limits>
#include <mach/mach.h>
#include <pthread/qos.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <time.h> // NOLINT(modernize-deprecated-headers)
#include <vector>

namespace core
{
namespace
{

std::string ReadMacMainExecutablePath()
{
    std::uint32_t size = 0U;
    (void)_NSGetExecutablePath(nullptr, &size);
    if (size == 0U)
    {
        return {};
    }
    std::vector<char> path(size);
    if (_NSGetExecutablePath(path.data(), &size) != 0)
    {
        return {};
    }
    return {path.data()};
}

std::string ReadMachOUuid(const mach_header* header)
{
    if (header == nullptr)
    {
        return {};
    }
    std::size_t header_size = 0U;
    if (header->magic == MH_MAGIC_64)
    {
        header_size = sizeof(mach_header_64);
    }
    else if (header->magic == MH_MAGIC)
    {
        header_size = sizeof(mach_header);
    }
    else
    {
        return {};
    }
    const auto* base = reinterpret_cast<const std::uint8_t*>(header);
    const std::size_t cmds_size = header->sizeofcmds;
    std::size_t offset = 0U;
    for (std::uint32_t i = 0U; i < header->ncmds; ++i)
    {
        if (sizeof(load_command) > cmds_size - offset)
        {
            break;
        }
        load_command lc{};
        std::memcpy(&lc, base + header_size + offset, sizeof(lc));
        if (lc.cmdsize < sizeof(load_command) || lc.cmdsize > cmds_size - offset)
        {
            break;
        }
        if (lc.cmd == LC_UUID && lc.cmdsize >= sizeof(uuid_command))
        {
            uuid_command uuid_cmd{};
            std::memcpy(&uuid_cmd, base + header_size + offset, sizeof(uuid_cmd));
            return detail::FormatHexLowerBytes(
                std::span<const std::uint8_t>(uuid_cmd.uuid, sizeof(uuid_cmd.uuid)));
        }
        offset += lc.cmdsize;
    }
    return {};
}

ProcessImageRange ComputeMacImageRangeForIndex(std::uint32_t idx) noexcept
{
    const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(idx));
    if (header == nullptr || header->magic != MH_MAGIC_64)
    {
        return {};
    }
    const auto slide = static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(idx));
    const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
    std::uintptr_t min_addr = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t max_addr = 0U;
    for (std::uint32_t i = 0U; i < header->ncmds; ++i)
    {
        if (cmd->cmd == LC_SEGMENT_64)
        {
            const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
            if (seg->vmsize > 0U && std::string_view(seg->segname) != "__PAGEZERO")
            {
                const auto seg_begin = slide + static_cast<std::uintptr_t>(seg->vmaddr);
                const auto seg_end = seg_begin + static_cast<std::uintptr_t>(seg->vmsize);
                min_addr = std::min(min_addr, seg_begin);
                max_addr = std::max(max_addr, seg_end);
            }
        }
        cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(cmd) +
                                                    cmd->cmdsize);
    }
    if (min_addr < max_addr)
    {
        return {.begin = min_addr, .end = max_addr};
    }
    return {};
}

ProcessImageRange ComputeMacImageRange(std::uintptr_t target) noexcept
{
    const std::uint32_t image_count = _dyld_image_count();
    for (std::uint32_t idx = 0U; idx < image_count; ++idx)
    {
        const ProcessImageRange range = ComputeMacImageRangeForIndex(idx);
        if (range.begin < range.end && target >= range.begin && target < range.end)
        {
            return range;
        }
    }
    return {};
}

} // namespace

void RecordObservedThread() {}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
    return {};
}

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
    std::array<void*, detail::kMaxStack> raw{};
    const int want = static_cast<int>(std::min(out.size(), raw.size()));
    const int got = backtrace(raw.data(), want);
    const std::size_t count = got > 0 ? static_cast<std::size_t>(got) : 0U;
    for (std::size_t i = 0; i < count; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return count;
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
    out.mtime_sec = static_cast<std::int64_t>(sb.st_mtimespec.tv_sec);
    out.mtime_nsec = static_cast<std::int64_t>(sb.st_mtimespec.tv_nsec);
    out.ctime_sec = static_cast<std::int64_t>(sb.st_ctimespec.tv_sec);
    out.ctime_nsec = static_cast<std::int64_t>(sb.st_ctimespec.tv_nsec);
    return true;
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    RawProcessCounters out{};
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) == KERN_SUCCESS)
    {
        out.rss_bytes = static_cast<std::uint64_t>(info.resident_size);
    }
    task_thread_times_info times{};
    mach_msg_type_number_t times_count = TASK_THREAD_TIMES_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_THREAD_TIMES_INFO, reinterpret_cast<task_info_t>(&times),
                  &times_count) == KERN_SUCCESS)
    {
        constexpr double kMicrosPerSec = 1000000.0;
        const double user_s = static_cast<double>(times.user_time.seconds) +
                              (static_cast<double>(times.user_time.microseconds) / kMicrosPerSec);
        const double sys_s = static_cast<double>(times.system_time.seconds) +
                             (static_cast<double>(times.system_time.microseconds) / kMicrosPerSec);
        out.cpu_time_sec = user_s + sys_s;
    }
    return out;
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
    const mach_header* header = _dyld_get_image_header(0U);
    return ProcessBinaryInfo{
        .supported = true,
        .module_base = reinterpret_cast<std::uintptr_t>(header),
        .build_id = ReadMachOUuid(header),
        .executable_path = ReadMacMainExecutablePath(),
        .status = "ok",
    };
}

ProcessImageRange ImageRangeForAddress(const void* address) noexcept
{
    if (address == nullptr)
    {
        return MainExecutableImageRange();
    }
    if (const ProcessImageRange range =
            ComputeMacImageRange(reinterpret_cast<std::uintptr_t>(address));
        range.begin < range.end)
    {
        return range;
    }
    return MainExecutableImageRange();
}

std::filesystem::path MainExecutablePath()
{
    return ReadMacMainExecutablePath();
}

std::string_view SharedLibraryExtension() noexcept
{
    return "dylib";
}

void ConfigureCurrentThreadForPacing() noexcept
{
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
}

void ConfigureCurrentThreadForBackground() noexcept
{
    (void)pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
}

unsigned int AvailableHardwareThreads() noexcept
{
    return std::thread::hardware_concurrency();
}

std::filesystem::path ModuleDirectoryForAddress(const void* address)
{
    if (address == nullptr)
    {
        return {};
    }
    Dl_info info{};
    if (::dladdr(address, &info) == 0 || info.dli_fname == nullptr || info.dli_fname[0] == '\0')
    {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path raw(info.dli_fname);
    const std::filesystem::path canonical = std::filesystem::canonical(raw, ec);
    return (ec ? raw : canonical).parent_path();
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
    if (const char* home = GetEnv("HOME"); home != nullptr && home[0] != '\0')
    {
        return std::filesystem::path(home) / "Library" / "Application Support" / app_name;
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
    return true;
}

std::size_t CaptureSignalCrashStack(void* /*context*/, std::span<std::uintptr_t> out) noexcept
{
    return CaptureCurrentStack(out);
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
    return ComputeMacImageRangeForIndex(0U);
}

std::string FindLoadedElfBuildID(const std::filesystem::path& /*binary_path*/)
{
    return {};
}

std::uint64_t StatMtimeNs(const struct stat& st) noexcept
{
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
    const auto sec = static_cast<std::uint64_t>(st.st_mtimespec.tv_sec);
    const auto nsec = static_cast<std::uint64_t>(st.st_mtimespec.tv_nsec);
    return (sec * kNsPerSec) + nsec;
}

} // namespace detail
} // namespace core
