#include "engine/platform/os/os.h"

#include "engine/platform/os/os_internal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
  #define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

namespace core::os
{
namespace
{
LONG WINAPI WindowsCrashFilter([[maybe_unused]] EXCEPTION_POINTERS* info)
{
    std::array<std::uintptr_t, detail::kMaxStack> frames{};
    const std::size_t count = CaptureCurrentStack(frames);
    if (CrashHandlerFn fn = detail::LoadCrashHandler())
    {
        fn("exception", std::span<const std::uintptr_t>(frames.data(), count));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

std::wstring WideFromUTF8(std::string_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int needed =
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0)
    {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(),
                            needed) <= 0)
    {
        return {};
    }
    return out;
}

std::wstring QuoteWindowsArg(std::wstring_view arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos)
    {
        return std::wstring(arg);
    }
    std::wstring out;
    out.push_back(L'"');
    for (auto it = arg.begin();; ++it)
    {
        std::size_t backslashes = 0U;
        while (it != arg.end() && *it == L'\\')
        {
            ++it;
            ++backslashes;
        }
        if (it == arg.end())
        {
            out.append(backslashes * 2U, L'\\');
            break;
        }
        if (*it == L'"')
        {
            out.append((backslashes * 2U) + 1U, L'\\');
            out.push_back(L'"');
        }
        else
        {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}
} // namespace

bool IsStderrTty()
{
    return false;
}

bool TryReadStdinChunk(std::string& /*out*/)
{
    return false;
}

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
    const auto want = static_cast<USHORT>(std::min(out.size(), raw.size()));
    const USHORT got = CaptureStackBackTrace(0U, want, raw.data(), nullptr);
    for (USHORT i = 0; i < got; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return static_cast<std::size_t>(got);
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    detail::StoreCrashHandler(handler);
    SetUnhandledExceptionFilter(WindowsCrashFilter);
}

void UninstallCrashHandlers()
{
    detail::StoreCrashHandler(nullptr);
    SetUnhandledExceptionFilter(nullptr);
}

bool MakeDirectoryRaw(const char* path) noexcept
{
    return _mkdir(path) == 0;
}

int OpenWriteFileRaw(const char* path) noexcept
{
    return _open(path, _O_CREAT | _O_WRONLY | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
}

int OpenReadFileRaw(const std::filesystem::path& path) noexcept
{
    return ::_wopen(path.c_str(), _O_RDONLY | _O_BINARY);
}

std::ptrdiff_t ReadBytesRaw(int fd, std::span<std::uint8_t> out) noexcept
{
    if (fd < 0)
    {
        return -1;
    }
    constexpr std::size_t kMaxWinRead = static_cast<std::size_t>(INT_MAX);
    const auto clamped = static_cast<unsigned int>(std::min<std::size_t>(out.size(), kMaxWinRead));
    return static_cast<std::ptrdiff_t>(::_read(fd, out.data(), clamped));
}

void RewindFdRaw(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)::_lseek(fd, 0, SEEK_SET);
    }
}

int DupFdRaw(int fd) noexcept
{
    return fd >= 0 ? ::_dup(fd) : -1;
}

void WriteBytesRaw(int fd, std::span<const char> data) noexcept
{
    if (fd < 0)
    {
        return;
    }
    std::size_t offset = 0U;
    while (offset < data.size())
    {
        const auto chunk = static_cast<unsigned>(
            std::min<std::size_t>(data.size() - offset, static_cast<std::size_t>(INT_MAX)));
        const int wrote = _write(fd, data.data() + offset, chunk);
        if (wrote <= 0)
        {
            break;
        }
        offset += static_cast<std::size_t>(wrote);
    }
}

void WriteStderrRaw(std::string_view text) noexcept
{
    constexpr int kStderrFd = 2;
    WriteTextRaw(kStderrFd, text);
}

void CloseFileRaw(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)_close(fd);
    }
}

bool WaitFdReadable(int /*fd*/) noexcept
{
    return false;
}

std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& ec)
{
    // MinGW can report a directory link as its target. Reject junctions as well.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        ec.clear();
        return std::filesystem::file_status(std::filesystem::file_type::symlink);
    }
    return std::filesystem::symlink_status(path, ec);
}

bool IsExecutableFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

void MarkFileExecutable(const std::filesystem::path& /*path*/) noexcept {}

bool ReadRegularFileStamp(const std::filesystem::path& path, RegularFileStamp& out) noexcept
{
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec)
    {
        return false;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec)
    {
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec)
    {
        return false;
    }
    const auto ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count();
    constexpr std::int64_t kNsPerSec = 1000000000LL;
    out = RegularFileStamp{};
    out.size = static_cast<std::uint64_t>(size);
    out.mtime_sec = static_cast<std::int64_t>(ns / kNsPerSec);
    out.mtime_nsec = static_cast<std::int64_t>(ns % kNsPerSec);
    return true;
}

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
    // The legacy MinGW CRT does not implement fopen's exclusive-create flag.
    if (std::string_view(mode) == "wbx")
    {
        const int fd = _wopen(file_path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                              _S_IREAD | _S_IWRITE);
        if (fd < 0)
        {
            return nullptr;
        }
        auto* file = _fdopen(fd, "wb");
        if (file == nullptr)
        {
            _close(fd);
        }
        return file;
    }
    std::wstring wmode;
    for (const char* p = mode; *p != '\0'; ++p)
    {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return _wfopen(file_path.c_str(), wmode.c_str());
}

std::FILE* OpenPrivateWriteFilePlatform(const std::filesystem::path& file_path)
{
    return OpenFilePlatform(file_path, "wb");
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
    return _fseeki64(file, offset, SEEK_SET) == 0;
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() + "\"";
        }
        return false;
    }
    return true;
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    RawProcessCounters out{};
    const HANDLE process = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS mem{};
    if (GetProcessMemoryInfo(process, &mem, sizeof(mem)) != 0)
    {
        out.rss_bytes = static_cast<std::uint64_t>(mem.WorkingSetSize);
    }
    FILETIME creation{};
    FILETIME exit_t{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(process, &creation, &exit_t, &kernel, &user) != 0)
    {
        constexpr double kTicksPerSec = 10000000.0;
        constexpr unsigned kHighShift = 32U;
        const auto to_u64 = [](FILETIME ft) -> std::uint64_t
        {
            return (static_cast<std::uint64_t>(ft.dwHighDateTime) << kHighShift) | ft.dwLowDateTime;
        };
        out.cpu_time_sec = static_cast<double>(to_u64(kernel) + to_u64(user)) / kTicksPerSec;
    }
    return out;
}

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
    return localtime_s(&out, &seconds) == 0;
}

namespace
{
std::wstring ReadWindowsModuleWidePath(HMODULE module)
{
    constexpr DWORD kPathCapacity = 32768U;
    std::wstring path(kPathCapacity, L'\0');
    const DWORD size = GetModuleFileNameW(module, path.data(), kPathCapacity);
    if (size == 0U || size >= kPathCapacity)
    {
        return {};
    }
    path.resize(size);
    return path;
}

std::string ReadWindowsModulePath(HMODULE module)
{
    const std::wstring path = ReadWindowsModuleWidePath(module);
    if (path.empty())
    {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
    {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), out.data(),
                            needed, nullptr, nullptr) <= 0)
    {
        return {};
    }
    return out;
}

bool RangeFits(std::size_t offset, std::size_t len, std::size_t limit) noexcept
{
    return offset <= limit && len <= (limit - offset);
}

std::string ReadCodeViewBuildID(const std::uint8_t* base, std::size_t image_size,
                                const IMAGE_DATA_DIRECTORY& debug_dir)
{
    constexpr DWORD kRsdsSignature = 0x53445352U;
    constexpr std::size_t kRsdsHeaderBytes = sizeof(DWORD) + 16U + sizeof(DWORD);
    if (debug_dir.VirtualAddress == 0U || debug_dir.Size < sizeof(IMAGE_DEBUG_DIRECTORY) ||
        !RangeFits(debug_dir.VirtualAddress, debug_dir.Size, image_size))
    {
        return {};
    }
    const std::size_t count = debug_dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (std::size_t i = 0U; i < count; ++i)
    {
        IMAGE_DEBUG_DIRECTORY entry{};
        std::memcpy(&entry, base + debug_dir.VirtualAddress + (i * sizeof(entry)), sizeof(entry));
        if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry.AddressOfRawData == 0U ||
            entry.SizeOfData < kRsdsHeaderBytes ||
            !RangeFits(entry.AddressOfRawData, kRsdsHeaderBytes, image_size))
        {
            continue;
        }
        DWORD sig = 0U;
        std::memcpy(&sig, base + entry.AddressOfRawData, sizeof(sig));
        if (sig != kRsdsSignature)
        {
            continue;
        }
        return detail::FormatHexLowerBytes(std::span<const std::uint8_t>(
            base + entry.AddressOfRawData + sizeof(DWORD), kRsdsHeaderBytes - sizeof(DWORD)));
    }
    return {};
}

std::string ReadPEBuildID(HMODULE module)
{
    MODULEINFO mod{};
    if (module == nullptr ||
        GetModuleInformation(GetCurrentProcess(), module, &mod, sizeof(mod)) == 0)
    {
        return {};
    }
    const auto* base = static_cast<const std::uint8_t*>(mod.lpBaseOfDll);
    const auto image_size = static_cast<std::size_t>(mod.SizeOfImage);
    if (base == nullptr || !RangeFits(0U, sizeof(IMAGE_DOS_HEADER), image_size))
    {
        return {};
    }
    IMAGE_DOS_HEADER dos{};
    std::memcpy(&dos, base, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0)
    {
        return {};
    }
    const auto nt_off = static_cast<std::size_t>(dos.e_lfanew);
    if (!RangeFits(nt_off, sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) + sizeof(WORD), image_size))
    {
        return {};
    }
    DWORD signature = 0U;
    std::memcpy(&signature, base + nt_off, sizeof(signature));
    if (signature != IMAGE_NT_SIGNATURE)
    {
        return {};
    }
    IMAGE_FILE_HEADER file_hdr{};
    std::memcpy(&file_hdr, base + nt_off + sizeof(DWORD), sizeof(file_hdr));
    const std::size_t opt_off = nt_off + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
    WORD opt_magic = 0U;
    std::memcpy(&opt_magic, base + opt_off, sizeof(opt_magic));
    DWORD pe_size_of_image = 0U;
    DWORD checksum = 0U;
    IMAGE_DATA_DIRECTORY debug_dir{};
    if (opt_magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
        RangeFits(opt_off, sizeof(IMAGE_OPTIONAL_HEADER64), image_size))
    {
        IMAGE_OPTIONAL_HEADER64 opt{};
        std::memcpy(&opt, base + opt_off, sizeof(opt));
        pe_size_of_image = opt.SizeOfImage;
        checksum = opt.CheckSum;
        if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_DEBUG)
        {
            debug_dir = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
        }
    }
    else if (opt_magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
             RangeFits(opt_off, sizeof(IMAGE_OPTIONAL_HEADER32), image_size))
    {
        IMAGE_OPTIONAL_HEADER32 opt{};
        std::memcpy(&opt, base + opt_off, sizeof(opt));
        pe_size_of_image = opt.SizeOfImage;
        checksum = opt.CheckSum;
        if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_DEBUG)
        {
            debug_dir = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
        }
    }
    if (std::string cv = ReadCodeViewBuildID(base, image_size, debug_dir); !cv.empty())
    {
        return cv;
    }
    if (file_hdr.TimeDateStamp == 0U && pe_size_of_image == 0U && checksum == 0U)
    {
        return {};
    }
    const std::array<DWORD, 3> fields = {file_hdr.TimeDateStamp, pe_size_of_image, checksum};
    return detail::FormatHexLowerBytes(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(fields.data()), sizeof(fields)));
}
} // namespace

ProcessBinaryInfo ReadProcessBinaryInfo()
{
    const HMODULE module = GetModuleHandleW(nullptr);
    if (module == nullptr)
    {
        ProcessBinaryInfo info;
        info.status = "main module unavailable";
        return info;
    }
    return ProcessBinaryInfo{
        .supported = true,
        .module_base = reinterpret_cast<std::uintptr_t>(module),
        .build_id = ReadPEBuildID(module),
        .executable_path = ReadWindowsModulePath(module),
        .status = "ok",
    };
}

ProcessImageRange ImageRangeForAddress(const void* address) noexcept
{
    if (address == nullptr)
    {
        return MainExecutableImageRange();
    }
    HMODULE mod_handle = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &mod_handle) != 0 &&
        mod_handle != nullptr)
    {
        MODULEINFO mod{};
        if (GetModuleInformation(GetCurrentProcess(), mod_handle, &mod, sizeof(mod)) != 0)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(mod.lpBaseOfDll);
            return {.begin = base, .end = base + static_cast<std::uintptr_t>(mod.SizeOfImage)};
        }
    }
    return MainExecutableImageRange();
}

std::filesystem::path MainExecutablePath()
{
    return ReadWindowsModuleWidePath(nullptr);
}

unsigned int AvailableHardwareThreads() noexcept
{
    return std::thread::hardware_concurrency();
}

std::filesystem::path ModuleDirectoryForAddress(const void* /*address*/)
{
    return {};
}

std::filesystem::path UserDataDirectory(std::string_view app_name)
{
    if (app_name.empty())
    {
        return {};
    }
    if (const char* appdata = GetEnv("APPDATA"); appdata != nullptr && appdata[0] != '\0')
    {
        return std::filesystem::path(appdata) / app_name;
    }
    return {};
}

std::filesystem::path LocalCacheDirectory(std::string_view app_name)
{
    if (app_name.empty())
    {
        return {};
    }
    if (const char* local = GetEnv("LOCALAPPDATA"); local != nullptr && local[0] != '\0')
    {
        return std::filesystem::path(local) / app_name;
    }
    return {};
}

} // namespace core::os

namespace platform::memory
{

bool MapReadOnlyFile(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    out = {};
    const DWORD flags =
        FILE_ATTRIBUTE_NORMAL | (sequential ? FILE_FLAG_SEQUENTIAL_SCAN : FILE_FLAG_RANDOM_ACCESS);
    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, flags, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER file_size{};
    if (GetFileSizeEx(file, &file_size) == 0 || file_size.QuadPart <= 0)
    {
        CloseHandle(file);
        return false;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr)
    {
        return false;
    }
    const void* base = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (base == nullptr)
    {
        CloseHandle(mapping);
        return false;
    }
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = static_cast<std::size_t>(file_size.QuadPart);
    out.os_handle = mapping;
    return true;
}

void UnmapReadOnlyFile(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
        UnmapViewOfFile(view.data);
        if (view.os_handle != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(view.os_handle));
        }
    }
    view = {};
}

std::size_t VirtualPageSize() noexcept
{
    constexpr std::size_t kFallbackPageSize = 4096U;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwPageSize > 0U ? static_cast<std::size_t>(info.dwPageSize) : kFallbackPageSize;
}

std::size_t VirtualAllocationGranularity() noexcept
{
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwAllocationGranularity > 0U
               ? static_cast<std::size_t>(info.dwAllocationGranularity)
               : VirtualPageSize();
}

void* VirtualReserve(std::size_t bytes) noexcept
{
    if (bytes == 0U)
    {
        return nullptr;
    }
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
}

bool VirtualCommit(void* ptr, std::size_t bytes) noexcept
{
    if (bytes == 0U)
    {
        return true;
    }
    if (ptr == nullptr)
    {
        return false;
    }
    return VirtualAlloc(ptr, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

bool VirtualDecommit(void* ptr, std::size_t bytes) noexcept
{
    if (bytes == 0U)
    {
        return true;
    }
    if (ptr == nullptr)
    {
        return false;
    }
    return VirtualFree(ptr, bytes, MEM_DECOMMIT) != 0;
}

void VirtualRelease(void* ptr, std::size_t /*bytes*/) noexcept
{
    if (ptr != nullptr)
    {
        (void)VirtualFree(ptr, 0U, MEM_RELEASE);
    }
}

} // namespace platform::memory

namespace core::os
{

std::string_view SharedLibraryExtension() noexcept
{
    return "dll";
}

void RunMainLoopPlatform(MainLoopStepFn step, void* user_data)
{
    if (step == nullptr)
    {
        return;
    }
    while (step(user_data))
    {
    }
}

void MountPersistentSavesPlatform(std::string_view /*mount_path*/) {}

void FlushPersistentSavesPlatform() {}

void ConfigureCurrentThreadForPacing() noexcept
{
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#if defined(THREAD_POWER_THROTTLING_EXECUTION_SPEED) && defined(_WIN32_WINNT) &&                   \
    (_WIN32_WINNT >= 0x0602)
    THREAD_POWER_THROTTLING_STATE throttling{};
    throttling.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    throttling.StateMask = 0U;
    (void)SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &throttling,
                               sizeof(throttling));
#endif
}

void ConfigureCurrentThreadForBackground() noexcept
{
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

void SleepPreciseNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns <= 0)
    {
        return;
    }
    using Clock = std::chrono::steady_clock;
    constexpr std::int64_t kMinMarginNs = 250'000;
    constexpr std::int64_t kMaxMarginNs = 2'000'000;
    thread_local std::int64_t margin_ns = 600'000;

    struct ThreadTimer
    {
        HANDLE handle = nullptr;

        ThreadTimer() noexcept
        {
            constexpr DWORD kHighResFlag = 0x00000002U;
            handle = CreateWaitableTimerExW(nullptr, nullptr, kHighResFlag, TIMER_ALL_ACCESS);
            if (handle == nullptr)
            {
                handle = CreateWaitableTimerW(nullptr, TRUE, nullptr);
            }
        }

        ~ThreadTimer() noexcept
        {
            if (handle != nullptr)
            {
                CloseHandle(handle);
            }
        }
    };

    thread_local ThreadTimer timer{};
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::nanoseconds(sleep_ns);
    if (sleep_ns > margin_ns && timer.handle != nullptr)
    {
        const std::int64_t coarse_ns = sleep_ns - margin_ns;
        const auto target_wake = start + std::chrono::nanoseconds(coarse_ns);
        LARGE_INTEGER due{};
        due.QuadPart = -(coarse_ns / 100);
        if (due.QuadPart < 0 &&
            SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) != 0)
        {
            (void)WaitForSingleObject(timer.handle, INFINITE);
        }
        const std::int64_t overshoot =
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - target_wake)
                .count();
        const std::int64_t sample = std::clamp(overshoot + 100'000, kMinMarginNs, kMaxMarginNs);
        margin_ns = (margin_ns * 7 + sample) / 8;
    }
    while (Clock::now() < deadline)
    {
        YieldProcessor();
    }
}

namespace detail
{
unsigned long ProcessIDForNames() noexcept
{
    return static_cast<unsigned long>(GetCurrentProcessId());
}

void MarkExecutable(const std::filesystem::path& /*path*/) noexcept {}

bool WaitForParentExit(unsigned long pid) noexcept
{
    if (pid == 0U)
    {
        return true;
    }
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr)
    {
        return true;
    }
    constexpr DWORD kParentWaitMs = 60000U;
    const DWORD wait = WaitForSingleObject(process, kParentWaitMs);
    CloseHandle(process);
    if (wait != WAIT_OBJECT_0)
    {
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kHelperDelayMs));
    return true;
}

bool LaunchDetached(const std::filesystem::path& executable, const std::vector<std::string>& args,
                    bool helper, std::string* error_out)
{
    const auto path_utf8 = [](const std::filesystem::path& path)
    {
        const std::u8string u8 = path.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    };
    const std::wstring wide_exe = executable.wstring();
    if (wide_exe.empty())
    {
        SetProcessError(error_out, "empty executable path");
        return false;
    }
    std::wstring command = QuoteWindowsArg(wide_exe);
    for (const std::string& arg : args)
    {
        command.push_back(L' ');
        command += QuoteWindowsArg(WideFromUTF8(arg));
    }
    std::vector<wchar_t> cmdline(command.begin(), command.end());
    cmdline.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const DWORD flags = helper ? (CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP)
                               : CREATE_NEW_PROCESS_GROUP;
    if (CreateProcessW(wide_exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE, flags, nullptr,
                       nullptr, &startup, &process) == 0)
    {
        SetProcessError(error_out,
                        std::format("could not start \"{}\": error {}", path_utf8(executable),
                                    static_cast<unsigned long>(GetLastError())));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool LaunchHelperProcess(const std::filesystem::path& helper_exe,
                         const std::vector<std::string>& helper_args, std::string& error_out)
{
    return LaunchDetached(helper_exe, helper_args, true, &error_out);
}

void CleanupUpdateHelperDir(char** /*argv*/) noexcept {}

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
    MODULEINFO mod{};
    if (const HMODULE exe = GetModuleHandleW(nullptr);
        exe != nullptr && GetModuleInformation(GetCurrentProcess(), exe, &mod, sizeof(mod)) != 0)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(mod.lpBaseOfDll);
        return {.begin = base, .end = base + static_cast<std::uintptr_t>(mod.SizeOfImage)};
    }
    return {};
}
} // namespace detail
} // namespace core::os
