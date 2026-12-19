#include "base/os.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if CORE_PLATFORM_LINUX
  #include <chrono>
  #include <csignal>
  #include <execinfo.h>
  #include <fcntl.h>
  #include <pthread.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <sys/uio.h>
  #include <thread>
  #include <time.h> // NOLINT(modernize-deprecated-headers)
  #include <ucontext.h> // IWYU pragma: keep
  #include <unistd.h>
#elif CORE_PLATFORM_MACOS
  #include <csignal>
  #include <execinfo.h>
  #include <fcntl.h>
  #include <mach/mach.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <unistd.h>
#elif CORE_PLATFORM_WINDOWS
  #include <format>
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
#else
  #include <fcntl.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

#if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __sanitizer_set_death_callback(void (*callback)()) __attribute__((weak));
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
#endif

namespace core
{

#if CORE_PLATFORM_LINUX
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" const char __executable_start;
extern "C" const char etext;

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
#endif

namespace
{

constexpr std::size_t kMaxStack = 32;
constexpr int kHexDigitsPerByte = 2;
constexpr std::size_t kHexAddrChars = sizeof(std::uintptr_t) * kHexDigitsPerByte;
constexpr std::size_t kHexFramingChars = 3U;
constexpr std::size_t kHexLineSize = kHexAddrChars + kHexFramingChars;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uintptr_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789ABCDEF";

std::atomic<CrashHandlerFn> s_crash_handler{nullptr};

void FormatHexAddress(std::uintptr_t addr, std::span<char> out) noexcept
{
    if (out.size() < kHexLineSize)
    {
        return;
    }
    out[0] = '0';
    out[1] = 'x';
    for (std::size_t i = 0; i < kHexAddrChars; ++i)
    {
        const unsigned shift = static_cast<unsigned>(kHexAddrChars - 1U - i) * kHexShiftBits;
        out[2U + i] = kHexDigits[(addr >> shift) & kHexNibbleMask];
    }
    out[2U + kHexAddrChars] = '\n';
}

#if CORE_PLATFORM_LINUX
constexpr std::size_t kScanWords = 2048;
constexpr int kSampleAttempts = 100;
constexpr int kSampleWaitMs = 10;

std::array<std::uintptr_t, kMaxStack> s_hang_stack{};
std::atomic<int> s_hang_depth{-1};
pthread_t s_game_thread{};
std::atomic<std::uintptr_t> s_hang_esp{0};

void SampleStack([[maybe_unused]] int signal, [[maybe_unused]] siginfo_t* info, void* context)
{
  #if CORE_ARCH_X64
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    s_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_RIP]);
    s_hang_esp = static_cast<std::uintptr_t>(regs[REG_RSP]);
    s_hang_depth = 1;
  #elif CORE_ARCH_X86
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    s_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_EIP]);
    s_hang_esp = static_cast<std::uintptr_t>(regs[REG_ESP]);
    s_hang_depth = 1;
  #elif CORE_ARCH_ARM64
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext;
    s_hang_stack[0] = regs.pc;
    s_hang_esp = regs.sp;
    s_hang_depth = 1;
  #else
    (void)context;
    s_hang_depth = 0;
  #endif
}

std::size_t ScanStackFromSp(std::uintptr_t pc, std::uintptr_t sp,
                            std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
    std::size_t depth = 0U;
    if (pc != 0U)
    {
        out[depth++] = pc;
    }
    if (sp == 0U || depth >= out.size())
    {
        return depth;
    }
    std::array<std::uintptr_t, kScanWords> words{};
    iovec local{.iov_base = words.data(), .iov_len = sizeof(words)};
    iovec remote{.iov_base = reinterpret_cast<void*>(sp), .iov_len = sizeof(words)};
    const auto read = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    const auto text_begin = reinterpret_cast<std::uintptr_t>(&__executable_start);
    const auto text_end = reinterpret_cast<std::uintptr_t>(&etext);
    const auto count = read > 0 ? static_cast<std::size_t>(read) / sizeof(std::uintptr_t) : 0U;
    for (std::size_t i = 0; i < count && depth < out.size(); ++i)
    {
        if (words[i] >= text_begin && words[i] < text_end)
        {
            out[depth++] = words[i];
        }
    }
    return depth;
}

void ScanHangStack()
{
    const std::size_t depth = ScanStackFromSp(s_hang_stack[0], s_hang_esp.load(), s_hang_stack);
    s_hang_depth = static_cast<int>(depth);
}
#endif

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
constexpr std::size_t kAltStackBytes = std::size_t{64U} * 1024U;
constexpr std::array<int, 5> kCrashSignals = {SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS};

std::array<char, kAltStackBytes> s_alt_stack{};
bool s_alt_stack_installed = false;

const char* SignalName(int sig) noexcept
{
    switch (sig)
    {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGFPE:
        return "SIGFPE";
    case SIGILL:
        return "SIGILL";
    case SIGBUS:
        return "SIGBUS";
    default:
        return "SIGNAL";
    }
}

std::uintptr_t ContextPc(void* context) noexcept
{
  #if CORE_PLATFORM_LINUX && CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RIP]);
    }
  #elif CORE_PLATFORM_LINUX && CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_EIP]);
    }
  #elif CORE_PLATFORM_LINUX && CORE_ARCH_ARM64
    if (context != nullptr)
    {
        return static_cast<ucontext_t*>(context)->uc_mcontext.pc;
    }
  #else
    (void)context;
  #endif
    return 0U;
}

  #if CORE_PLATFORM_LINUX
std::uintptr_t ContextSp([[maybe_unused]] void* context) noexcept
{
    #if CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RSP]);
    }
    #elif CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_ESP]);
    }
    #elif CORE_PLATFORM_LINUX && CORE_ARCH_ARM64
    if (context != nullptr)
    {
        return static_cast<ucontext_t*>(context)->uc_mcontext.sp;
    }
    #endif
    return 0U;
}
  #endif

void CrashSignalEntry(int sig, [[maybe_unused]] siginfo_t* info, void* context)
{
    std::array<std::uintptr_t, kMaxStack> frames{};
  #if CORE_PLATFORM_LINUX
    const std::size_t count = ScanStackFromSp(ContextPc(context), ContextSp(context), frames);
  #else
    std::size_t count = 0U;
    if (const std::uintptr_t pc = ContextPc(context); pc != 0U)
    {
        frames[count++] = pc;
    }
    count += CaptureCurrentStack(std::span<std::uintptr_t>(frames).subspan(count));
  #endif
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn(SignalName(sig), std::span<const std::uintptr_t>(frames.data(), count));
    }
    std::raise(sig);
}
#endif

#if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
void OnSanitizerDeath()
{
    std::array<std::uintptr_t, kMaxStack> frames{};
    const auto sp = reinterpret_cast<std::uintptr_t>(frames.data());
    const std::size_t count = ScanStackFromSp(0U, sp, frames);
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn("sanitizer", std::span<const std::uintptr_t>(frames.data(), count));
    }
}
#endif

#if CORE_PLATFORM_WINDOWS
LONG WINAPI WindowsCrashFilter([[maybe_unused]] EXCEPTION_POINTERS* info)
{
    std::array<std::uintptr_t, kMaxStack> frames{};
    const std::size_t count = CaptureCurrentStack(frames);
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn("exception", std::span<const std::uintptr_t>(frames.data(), count));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

}

bool IsStderrTty()
{
#if CORE_PLATFORM_WINDOWS
    return false;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

void RecordObservedThread()
{
#if CORE_PLATFORM_LINUX
    s_game_thread = pthread_self();
    s_hang_depth = -1;
#endif
}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
#if CORE_PLATFORM_LINUX
    struct sigaction action{};
    action.sa_sigaction = SampleStack;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGPROF, &action, nullptr);
    pthread_kill(s_game_thread, SIGPROF);
    for (int i = 0; i < kSampleAttempts && s_hang_depth.load() < 0; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(kSampleWaitMs));
    }
    if (s_hang_depth.load() > 0)
    {
        ScanHangStack();
    }
    const int depth = s_hang_depth.load();
    return depth > 0 ? std::span<const std::uintptr_t>(s_hang_stack.data(),
                                                       static_cast<std::size_t>(depth))
                     : std::span<const std::uintptr_t>{};
#else
    return {};
#endif
}

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
#if defined(__ANDROID__) && __ANDROID_API__ < 33
    // Bionic first provides backtrace at API 33.
    return 0U;
#elif CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    std::array<void*, kMaxStack> raw{};
    const int want = static_cast<int>(std::min(out.size(), raw.size()));
    const int got = backtrace(raw.data(), want);
    const std::size_t count = got > 0 ? static_cast<std::size_t>(got) : 0U;
    for (std::size_t i = 0; i < count; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return count;
#elif CORE_PLATFORM_WINDOWS
    std::array<void*, kMaxStack> raw{};
    const auto want = static_cast<USHORT>(std::min(out.size(), raw.size()));
    const USHORT got = CaptureStackBackTrace(0U, want, raw.data(), nullptr);
    for (USHORT i = 0; i < got; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return static_cast<std::size_t>(got);
#else
    return 0U;
#endif
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    s_crash_handler.store(handler, std::memory_order_release);
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    std::array<std::uintptr_t, 2> warmup{};
    (void)CaptureCurrentStack(warmup);

    if (!s_alt_stack_installed)
    {
        stack_t ss{};
        ss.ss_sp = s_alt_stack.data();
        ss.ss_size = s_alt_stack.size();
        ss.ss_flags = 0;
        s_alt_stack_installed = (sigaltstack(&ss, nullptr) == 0);
    }
    struct sigaction action{};
    action.sa_sigaction = CrashSignalEntry;
    sigemptyset(&action.sa_mask);
    const unsigned flags = static_cast<unsigned>(SA_SIGINFO) | SA_RESETHAND |
                           (s_alt_stack_installed ? static_cast<unsigned>(SA_ONSTACK) : 0U);
    action.sa_flags = static_cast<int>(flags);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
  #if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
    if (&__sanitizer_set_death_callback != nullptr)
    {
        __sanitizer_set_death_callback(OnSanitizerDeath);
    }
  #endif
#elif CORE_PLATFORM_WINDOWS
    SetUnhandledExceptionFilter(WindowsCrashFilter);
#endif
}

void UninstallCrashHandlers()
{
    s_crash_handler.store(nullptr, std::memory_order_release);
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
#elif CORE_PLATFORM_WINDOWS
    SetUnhandledExceptionFilter(nullptr);
#endif
}

bool MakeDirectoryRaw(const char* path) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return _mkdir(path) == 0;
#else
    constexpr mode_t kDirMode = 0755;
    return mkdir(path, kDirMode) == 0;
#endif
}

int OpenWriteFileRaw(const char* path) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return _open(path, _O_CREAT | _O_WRONLY | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    constexpr mode_t kFileMode = 0644;
    return open(path, O_CREAT | O_WRONLY | O_TRUNC, kFileMode);
#endif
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
#if CORE_PLATFORM_WINDOWS
        const auto chunk = static_cast<unsigned>(
            std::min<std::size_t>(data.size() - offset, static_cast<std::size_t>(INT_MAX)));
        const int wrote = _write(fd, data.data() + offset, chunk);
#else
        const auto wrote = write(fd, data.data() + offset, data.size() - offset);
#endif
        if (wrote <= 0)
        {
            break;
        }
        offset += static_cast<std::size_t>(wrote);
    }
}

void WriteTextRaw(int fd, std::string_view text) noexcept
{
    WriteBytesRaw(fd, std::span<const char>(text.data(), text.size()));
}

void WriteStderrRaw(std::string_view text) noexcept
{
#if CORE_PLATFORM_WINDOWS
    constexpr int kStderrFd = 2;
    WriteTextRaw(kStderrFd, text);
#else
    WriteTextRaw(STDERR_FILENO, text);
#endif
}

void CloseFileRaw(int fd) noexcept
{
    if (fd < 0)
    {
        return;
    }
#if CORE_PLATFORM_WINDOWS
    (void)_close(fd);
#else
    (void)close(fd);
#endif
}

void WriteStackTraceRaw(int fd, std::span<const std::uintptr_t> stack) noexcept
{
    if (fd < 0 || stack.empty())
    {
        return;
    }
    std::array<char, kHexLineSize> line{};
    for (const std::uintptr_t addr : stack)
    {
        FormatHexAddress(addr, line);
        WriteBytesRaw(fd, line);
    }
}

std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& ec)
{
#if CORE_PLATFORM_WINDOWS
    // MinGW can report a directory link as its target. Reject junctions as well.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        ec.clear();
        return std::filesystem::file_status(std::filesystem::file_type::symlink);
    }
#endif
    return std::filesystem::symlink_status(path, ec);
}

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
#if CORE_PLATFORM_WINDOWS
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
#else
    return std::fopen(file_path.c_str(), mode);
#endif
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
#if CORE_PLATFORM_WINDOWS
    return _fseeki64(file, offset, SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
#if CORE_PLATFORM_WINDOWS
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
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() +
                         "\": " + ec.message();
        }
        return false;
    }
    return true;
#endif
}

namespace
{

#if CORE_PLATFORM_LINUX
std::uint64_t ReadLinuxRssBytes() noexcept
{
    std::ifstream statm("/proc/self/statm");
    std::uint64_t total_pages = 0U;
    std::uint64_t rss_pages = 0U;
    if (!(statm >> total_pages >> rss_pages))
    {
        return 0U;
    }
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
    {
        return 0U;
    }
    return rss_pages * static_cast<std::uint64_t>(page_size);
}

std::string_view NextSpaceToken(std::string_view& rest) noexcept
{
    while (!rest.empty() && rest.front() == ' ')
    {
        rest.remove_prefix(1U);
    }
    const std::size_t sp = rest.find(' ');
    if (sp == std::string_view::npos)
    {
        const std::string_view field = rest;
        rest = {};
        return field;
    }
    const std::string_view field = rest.substr(0U, sp);
    rest.remove_prefix(sp + 1U);
    return field;
}

bool ParseU64Token(std::string_view field, std::uint64_t& out) noexcept
{
    if (field.empty())
    {
        return false;
    }
    const auto [end, ec] = std::from_chars(field.data(), field.data() + field.size(), out);
    return ec == std::errc{} && end == field.data() + field.size();
}

double ReadLinuxCpuSeconds() noexcept
{
    std::ifstream stat_file("/proc/self/stat");
    std::string line;
    if (!std::getline(stat_file, line))
    {
        return 0.0;
    }
    const std::size_t rparen = line.rfind(')');
    if (rparen == std::string::npos || rparen + 2U >= line.size())
    {
        return 0.0;
    }
    std::string_view rest(line.data() + rparen + 2U, line.size() - (rparen + 2U));
    constexpr int kUtimeToken = 11;
    for (int token = 0; token < kUtimeToken; ++token)
    {
        if (NextSpaceToken(rest).empty())
        {
            return 0.0;
        }
    }
    std::uint64_t utime = 0U;
    std::uint64_t stime = 0U;
    if (!ParseU64Token(NextSpaceToken(rest), utime) || !ParseU64Token(NextSpaceToken(rest), stime))
    {
        return 0.0;
    }
    const long ticks_per_sec = sysconf(_SC_CLK_TCK);
    if (ticks_per_sec <= 0)
    {
        return 0.0;
    }
    return static_cast<double>(utime + stime) / static_cast<double>(ticks_per_sec);
}
#endif

#if CORE_PLATFORM_WINDOWS
RawProcessCounters ReadPlatformCountersImpl() noexcept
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
#elif CORE_PLATFORM_MACOS
RawProcessCounters ReadPlatformCountersImpl() noexcept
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
#elif CORE_PLATFORM_LINUX
RawProcessCounters ReadPlatformCountersImpl() noexcept
{
    return RawProcessCounters{
        .rss_bytes = ReadLinuxRssBytes(),
        .cpu_time_sec = ReadLinuxCpuSeconds(),
    };
}
#else
RawProcessCounters ReadPlatformCountersImpl() noexcept
{
    return RawProcessCounters{};
}
#endif

}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    return ReadPlatformCountersImpl();
}

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return localtime_s(&out, &seconds) == 0;
#else
    return localtime_r(&seconds, &out) != nullptr;
#endif
}

std::int64_t WallClockSecondsPlatform() noexcept
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

namespace
{
#if CORE_PLATFORM_WINDOWS
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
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
#else
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    const int fd = ::open(file_path.c_str(), O_RDONLY);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
    {
        ::close(fd);
        return false;
    }
    const auto size = static_cast<std::size_t>(st.st_size);
    void* base = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (base == MAP_FAILED)
    {
        return false;
    }
    (void)::madvise(base, size, sequential ? MADV_SEQUENTIAL : MADV_RANDOM);
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = size;
    return true;
}
#endif
}

bool MapReadOnlyFilePlatform(const std::filesystem::path& file_path, MappedFileView& out,
                             bool sequential) noexcept
{
    out = {};
    return MapReadOnlyImpl(file_path, out, sequential);
}

void UnmapReadOnlyFilePlatform(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
#if CORE_PLATFORM_WINDOWS
        UnmapViewOfFile(view.data);
        if (view.os_handle != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(view.os_handle));
        }
#else
        ::munmap(const_cast<std::uint8_t*>(view.data), view.size);
#endif
    }
    view = {};
}

std::string_view SharedLibraryExtension() noexcept
{
#if CORE_PLATFORM_WINDOWS
    return "dll";
#elif CORE_PLATFORM_MACOS
    return "dylib";
#else
    return "so";
#endif
}

std::string SharedLibraryFilename(std::string_view stem)
{
    const std::string_view ext = SharedLibraryExtension();
    std::string name;
    name.reserve(stem.size() + 1U + ext.size());
    name.append(stem);
    name.push_back('.');
    name.append(ext);
    return name;
}

const char* GetEnv(const char* name) noexcept
{
    return name != nullptr ? std::getenv(name) : nullptr;
}

namespace
{
constexpr int kExecFailureExitCode = 127;

void SetProcessError(std::string* error_out, std::string_view message)
{
    if (error_out != nullptr)
    {
        *error_out = std::string(message);
    }
}

#if !CORE_PLATFORM_WINDOWS
std::vector<std::string> BuildRelaunchArgv(const std::filesystem::path& executable,
                                           const std::vector<std::string>& args)
{
    std::vector<std::string> argv;
    argv.reserve(args.size());
    argv.push_back(executable.string());
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        argv.push_back(args[i]);
    }
    return argv;
}
#else
std::wstring WideFromUtf8(std::string_view text)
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

std::string CmdQuoteText(std::string_view text)
{
    std::string out = "\"";
    for (const char ch : text)
    {
        if (ch == '%')
        {
            out += "%%";
        }
        else if (ch == '"')
        {
            out += "\"\"";
        }
        else
        {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

std::string BuildUpdateHelperScript(const std::filesystem::path& install_dir,
                                    const std::filesystem::path& new_dir,
                                    const std::filesystem::path& backup_dir,
                                    const std::filesystem::path& executable,
                                    const std::vector<std::string>& args)
{
    const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
    std::string script = "@echo off\r\nsetlocal\r\n";
    script += std::format("set \"UPD_PID={}\"\r\n", pid);
    script += ":wait\r\ntasklist /FI \"PID eq %UPD_PID%\" 2>NUL | find \"%UPD_PID%\" >NUL\r\n";
    script += "if not errorlevel 1 (\r\n  ping -n 2 127.0.0.1 >NUL\r\n  goto wait\r\n)\r\n";
    script += "ping -n 2 127.0.0.1 >NUL\r\n";
    script += std::format("if exist {} rmdir /S /Q {} >NUL 2>&1\r\n",
                          CmdQuoteText(backup_dir.string()), CmdQuoteText(backup_dir.string()));
    script += std::format("move /Y {} {} >NUL 2>&1\r\n", CmdQuoteText(install_dir.string()),
                          CmdQuoteText(backup_dir.string()));
    script += "if errorlevel 1 goto failed\r\n";
    script += std::format("move /Y {} {} >NUL 2>&1\r\n", CmdQuoteText(new_dir.string()),
                          CmdQuoteText(install_dir.string()));
    script += "if errorlevel 1 goto restore\r\n";
    script += std::format("cd /d {}\r\n", CmdQuoteText(install_dir.string()));
    script += std::format("start \"\" {}", CmdQuoteText(executable.string()));
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        script += ' ';
        script += CmdQuoteText(args[i]);
    }
    script += "\r\ngoto done\r\n:restore\r\n";
    script += std::format("move /Y {} {} >NUL 2>&1\r\n", CmdQuoteText(backup_dir.string()),
                          CmdQuoteText(install_dir.string()));
    script += ":failed\r\n:done\r\ndel \"%~f0\" >NUL 2>&1\r\n";
    return script;
}

bool LaunchUpdateHelper(const std::filesystem::path& script_path, std::string* error_out)
{
    const auto utf8 = script_path.u8string();
    const std::wstring script_wide =
        WideFromUtf8(std::string_view(reinterpret_cast<const char*>(utf8.data()), utf8.size()));
    if (script_wide.empty())
    {
        SetProcessError(error_out, "could not encode the update helper path");
        return false;
    }
    std::wstring cmdline = L"cmd.exe /d /s /c \"\"" + script_wide + L"\"\"";
    std::error_code cwd_ec;
    const std::filesystem::path helper_dir = std::filesystem::temp_directory_path(cwd_ec);
    const std::wstring helper_cwd = cwd_ec ? std::wstring{} : helper_dir.wstring();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    constexpr DWORD kHelperFlags = CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    if (CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, kHelperFlags, nullptr,
                       helper_cwd.empty() ? nullptr : helper_cwd.c_str(), &startup, &process) == 0)
    {
        SetProcessError(error_out, "could not launch the update helper");
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
#endif
} // namespace

bool RelaunchProcessDetached(const std::filesystem::path& executable,
                             const std::vector<std::string>& args, std::string* error_out)
{
#if CORE_PLATFORM_WINDOWS
    (void)executable;
    (void)args;
    SetProcessError(error_out, "Windows relaunch is handled by the update helper");
    return false;
#else
    const std::vector<std::string> strings = BuildRelaunchArgv(executable, args);
    std::vector<char*> argv;
    argv.reserve(strings.size() + 1U);
    for (const std::string& arg : strings)
    {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0)
    {
        SetProcessError(error_out, std::strerror(errno));
        return false;
    }
    if (pid == 0)
    {
        execv(executable.c_str(), argv.data());
        _exit(kExecFailureExitCode);
    }
    return true;
#endif
}

bool ScheduleReplacementDirectorySwap(const std::filesystem::path& install_dir,
                                      const std::filesystem::path& new_dir,
                                      const std::filesystem::path& backup_dir,
                                      const std::filesystem::path& executable,
                                      const std::vector<std::string>& args, std::string* error_out)
{
#if CORE_PLATFORM_WINDOWS
    if (install_dir.empty() || new_dir.empty() || backup_dir.empty() || executable.empty())
    {
        SetProcessError(error_out, "invalid update install paths");
        return false;
    }
    const std::string script =
        BuildUpdateHelperScript(install_dir, new_dir, backup_dir, executable, args);
    const std::filesystem::path script_path =
        backup_dir.parent_path() / std::format("bof3-enhanced-update-helper-{}.cmd",
                                               static_cast<unsigned long>(GetCurrentProcessId()));
    std::ofstream out(script_path, std::ios::binary | std::ios::trunc);
    if (!out || !(out << script) || !out.good())
    {
        SetProcessError(error_out, "could not write the update helper script");
        return false;
    }
    out.close();
    return LaunchUpdateHelper(script_path, error_out);
#else
    (void)install_dir;
    (void)new_dir;
    (void)backup_dir;
    (void)executable;
    (void)args;
    SetProcessError(error_out, "Windows update helper is not available on this platform");
    return false;
#endif
}

}
