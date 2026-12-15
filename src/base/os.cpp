#if defined(BOF3_MOD_STORE_HTTP) && !defined(_WIN32)
// Include the POSIX wait macros before the C library's optional aliases.
#include <sys/wait.h>
#endif

#include "base/os.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if CORE_PLATFORM_LINUX
#include <chrono>
#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <linux/prctl.h>
#include <pthread.h>
#include <stdio.h> // NOLINT(modernize-deprecated-headers)
#include <sys/mman.h>
#include <sys/prctl.h>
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

#ifdef BOF3_MOD_STORE_HTTP
#include "platform/net/http_client.h"

#include <format>
#ifdef _WIN32
#include <winhttp.h>
#else
#include <cerrno>
#endif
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

void SetHighResolutionTimerSlack() noexcept
{
#if CORE_PLATFORM_LINUX
    (void)prctl(PR_SET_TIMERSLACK, 1);
#endif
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

std::string SharedLibraryFilename(std::string_view stem)
{
#if CORE_PLATFORM_WINDOWS
    constexpr std::string_view kSuffix = ".dll";
#elif CORE_PLATFORM_MACOS
    constexpr std::string_view kSuffix = ".dylib";
#else
    constexpr std::string_view kSuffix = ".so";
#endif
    std::string name;
    name.reserve(stem.size() + kSuffix.size());
    name.append(stem);
    name.append(kSuffix);
    return name;
}

const char* GetEnv(const char* name) noexcept
{
    return name != nullptr ? std::getenv(name) : nullptr;
}

}

#ifdef BOF3_MOD_STORE_HTTP
namespace platform::net
{
namespace
{
constexpr int kMaxHttpRedirects = 5;
constexpr int kHttpStatusOk = 200;
constexpr int kHttpRedirectMoved = 301;
constexpr int kHttpRedirectFound = 302;
constexpr int kHttpRedirectSeeOther = 303;
constexpr int kHttpRedirectTemp = 307;
constexpr int kHttpRedirectPerm = 308;

[[nodiscard]] bool IsRedirectStatus(int status) noexcept
{
    return status == kHttpRedirectMoved || status == kHttpRedirectFound ||
           status == kHttpRedirectSeeOther || status == kHttpRedirectTemp ||
           status == kHttpRedirectPerm;
}

#ifdef _WIN32
struct WinHttpHandle
{
    HINTERNET handle = nullptr;

    ~WinHttpHandle()
    {
        if (handle != nullptr)
        {
            WinHttpCloseHandle(handle);
        }
    }
};

[[nodiscard]] std::wstring ToWideAscii(std::string_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] HttpResult ReadWinHttpBody(HINTERNET request, std::size_t max_bytes)
{
    HttpResult result{};
    for (;;)
    {
        DWORD available = 0U;
        if (WinHttpQueryDataAvailable(request, &available) == FALSE)
        {
            result.error = "WinHTTP failed while checking response size";
            return result;
        }
        if (available == 0U)
        {
            break;
        }
        if (static_cast<std::size_t>(available) > max_bytes - result.body.size())
        {
            result.error = "Download exceeded maximum allowed size";
            result.body.clear();
            return result;
        }
        const std::size_t offset = result.body.size();
        result.body.resize(offset + static_cast<std::size_t>(available));
        DWORD read_bytes = 0U;
        if (WinHttpReadData(request, result.body.data() + offset, available, &read_bytes) == FALSE)
        {
            result.error = "WinHTTP failed while reading response body";
            result.body.clear();
            return result;
        }
        result.body.resize(offset + static_cast<std::size_t>(read_bytes));
    }
    result.ok = true;
    return result;
}

[[nodiscard]] std::string ReadWinHttpLocation(HINTERNET request)
{
    DWORD size_bytes = 0U;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                        WINHTTP_NO_OUTPUT_BUFFER, &size_bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size_bytes < sizeof(wchar_t))
    {
        return {};
    }
    std::wstring wide(size_bytes / sizeof(wchar_t), L'\0');
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                            wide.data(), &size_bytes, WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return {};
    }
    while (!wide.empty() && wide.back() == L'\0')
    {
        wide.pop_back();
    }
    constexpr wchar_t kAsciiMax = 0x7F;
    std::string ascii;
    ascii.reserve(wide.size());
    for (const wchar_t ch : wide)
    {
        if (ch <= 0 || ch > kAsciiMax)
        {
            return {};
        }
        ascii.push_back(static_cast<char>(ch));
    }
    return ascii;
}

[[nodiscard]] HttpResult HttpGetWindowsHop(std::string_view url, std::size_t max_bytes,
                                           std::string& redirect_out)
{
    HttpResult result{};
    const std::wstring wurl = ToWideAscii(url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    std::array<wchar_t, 256> host_buf{};
    std::array<wchar_t, 2048> path_buf{};
    comps.lpszHostName = host_buf.data();
    comps.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    comps.lpszUrlPath = path_buf.data();
    comps.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0U, &comps) == FALSE)
    {
        result.error = "Failed to parse HTTPS URL";
        return result;
    }

    const WinHttpHandle session{WinHttpOpen(L"bof3-enhanced/0.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0U)};
    if (session.handle == nullptr)
    {
        result.error = "Failed to open WinHTTP session";
        return result;
    }
    constexpr int kConnectTimeoutMs = 10000;
    constexpr int kTransferTimeoutMs = 30000;
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kTransferTimeoutMs,
                       kTransferTimeoutMs);

    const WinHttpHandle conn{WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
    if (conn.handle == nullptr)
    {
        result.error = "Failed to connect to GitHub";
        return result;
    }

    const WinHttpHandle req{WinHttpOpenRequest(conn.handle, L"GET", path_buf.data(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE)};
    if (req.handle == nullptr)
    {
        result.error = "Failed to create HTTPS request";
        return result;
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, WINHTTP_NO_REQUEST_DATA,
                           0U, 0U, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        result.error = "HTTPS request to GitHub failed";
        return result;
    }

    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        result.error = "Failed to read HTTP status from GitHub";
        return result;
    }
    if (IsRedirectStatus(static_cast<int>(status)))
    {
        redirect_out = ReadWinHttpLocation(req.handle);
        if (redirect_out.empty())
        {
            result.error = "GitHub redirect missing Location header";
        }
        return result;
    }
    if (status != static_cast<DWORD>(kHttpStatusOk))
    {
        result.error = std::format("GitHub returned HTTP {}", status);
        return result;
    }
    return ReadWinHttpBody(req.handle, max_bytes);
}

[[nodiscard]] HttpResult HttpGetWindows(std::string_view url, std::size_t max_bytes)
{
    std::string current(url);
    for (int hop = 0; hop <= kMaxHttpRedirects; ++hop)
    {
        if (!IsAllowedModStoreUrl(current))
        {
            return HttpResult{.ok = false, .body = {}, .error = "Redirect URL is not allowed"};
        }
        std::string next_url;
        HttpResult res = HttpGetWindowsHop(current, max_bytes, next_url);
        if (res.ok || next_url.empty())
        {
            return res;
        }
        current = std::move(next_url);
    }
    return HttpResult{.ok = false, .body = {}, .error = "Too many HTTP redirects"};
}
#else
constexpr std::size_t kMaxHttpHeaderBytes = 64UZ * 1024UZ;

[[nodiscard]] HttpResult ReadCurlPipe(int fd, std::size_t max_bytes)
{
    HttpResult result{};
    constexpr std::size_t kChunkSize = 16384UZ;
    std::array<std::byte, kChunkSize> buf{};
    for (;;)
    {
        const ssize_t n = read(fd, buf.data(), buf.size());
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            result.error = "Failed while reading curl output";
            result.body.clear();
            return result;
        }
        if (n == 0)
        {
            break;
        }
        const auto count = static_cast<std::size_t>(n);
        if (count > max_bytes - result.body.size())
        {
            result.error = "Download exceeded maximum allowed size";
            result.body.clear();
            return result;
        }
        result.body.insert(result.body.end(), buf.begin(), buf.begin() + n);
    }
    result.ok = true;
    return result;
}

[[nodiscard]] bool StartsWithCaseInsensitive(std::string_view text,
                                             std::string_view prefix) noexcept
{
    if (text.size() < prefix.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < prefix.size(); ++i)
    {
        const auto lower = [](char c) noexcept -> char
        { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
        if (lower(text[i]) != lower(prefix[i]))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] int ParseHttpStatusLine(std::string_view line) noexcept
{
    if (!line.starts_with("HTTP/"))
    {
        return 0;
    }
    const std::size_t sp = line.find(' ');
    if (sp == std::string_view::npos || sp + 1U >= line.size())
    {
        return 0;
    }
    const std::string_view tail = line.substr(sp + 1U);
    int code = 0;
    const auto [ptr, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), code);
    return ec == std::errc{} ? code : 0;
}

[[nodiscard]] std::string_view TrimHttpWhitespace(std::string_view value) noexcept
{
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
    {
        value.remove_prefix(1U);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
    {
        value.remove_suffix(1U);
    }
    return value;
}

[[nodiscard]] std::string ExtractLocationHeader(std::string_view headers)
{
    constexpr std::string_view kLocationPrefix = "location:";
    std::size_t pos = 0U;
    while (pos < headers.size())
    {
        const std::size_t end = headers.find('\n', pos);
        const std::size_t line_end = end == std::string_view::npos ? headers.size() : end;
        std::string_view line = headers.substr(pos, line_end - pos);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1U);
        }
        if (StartsWithCaseInsensitive(line, kLocationPrefix))
        {
            line.remove_prefix(kLocationPrefix.size());
            return std::string(TrimHttpWhitespace(line));
        }
        pos = end == std::string_view::npos ? headers.size() : end + 1U;
    }
    return {};
}

[[nodiscard]] bool IsInterimHttpHeader(int code, std::string_view first_line) noexcept
{
    constexpr int kHttpInterimMin = 100;
    constexpr int kHttpInterimMax = 199;
    const bool proxy_connect = code == kHttpStatusOk &&
                               first_line.find("Connection established") != std::string_view::npos;
    return (code >= kHttpInterimMin && code <= kHttpInterimMax) || proxy_connect;
}

[[nodiscard]] bool ParseCurlHttpResponse(std::vector<std::byte>& raw, std::size_t max_bytes,
                                         int& status_out, std::string& location_out)
{
    constexpr std::string_view kHeaderSep = "\r\n\r\n";
    const std::string_view view(reinterpret_cast<const char*>(raw.data()), raw.size());
    std::size_t offset = 0U;
    for (;;)
    {
        const std::size_t sep = view.find(kHeaderSep, offset);
        if (sep == std::string_view::npos || sep - offset > kMaxHttpHeaderBytes)
        {
            return false;
        }
        const std::string_view block = view.substr(offset, sep - offset);
        const std::string_view first_line = block.substr(0U, block.find('\n'));
        const int code = ParseHttpStatusLine(first_line);
        if (code == 0)
        {
            return false;
        }
        offset = sep + kHeaderSep.size();
        if (IsInterimHttpHeader(code, first_line))
        {
            continue;
        }
        status_out = code;
        location_out = ExtractLocationHeader(block);
        if (raw.size() - offset > max_bytes)
        {
            return false;
        }
        raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(offset));
        return true;
    }
}

[[noreturn]] void ExecCurlChild(int write_fd, std::string_view url, std::size_t max_bytes)
{
    constexpr int kExecFailedExit = 127;
    if (dup2(write_fd, STDOUT_FILENO) < 0)
    {
        _exit(kExecFailedExit);
    }
    close(write_fd);
    const std::string max_size_str = std::to_string(max_bytes);
    const std::string url_str(url);
    auto argv = std::to_array<const char*>({
        "curl",
        "--silent",
        "--show-error",
        "--include",
        "--proto",
        "=https",
        "--connect-timeout",
        "10",
        "--max-time",
        "30",
        "--max-filesize",
        max_size_str.c_str(),
        "--",
        url_str.c_str(),
        nullptr,
    });
    execvp("curl", const_cast<char* const*>(argv.data()));
    _exit(kExecFailedExit);
}

[[nodiscard]] HttpResult FinalizeCurlHop(HttpResult result, int status, std::size_t max_bytes,
                                         std::string& redirect_out)
{
    if (!result.ok)
    {
        return result;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        return {.ok = false, .body = {}, .error = "curl failed to download from GitHub"};
    }
    int http_code = 0;
    std::string location;
    if (!ParseCurlHttpResponse(result.body, max_bytes, http_code, location))
    {
        return {
            .ok = false, .body = {}, .error = "Malformed or oversized HTTP response from GitHub"};
    }
    if (IsRedirectStatus(http_code))
    {
        redirect_out = std::move(location);
        return {.ok = false,
                .body = {},
                .error = redirect_out.empty() ? "GitHub redirect missing Location header" : ""};
    }
    if (http_code != kHttpStatusOk)
    {
        return {
            .ok = false, .body = {}, .error = std::format("GitHub returned HTTP {}", http_code)};
    }
    return result;
}

[[nodiscard]] HttpResult HttpGetPosixHop(std::string_view url, std::size_t max_bytes,
                                         std::string& redirect_out)
{
    std::array<int, 2> pipefd{-1, -1};
    if (pipe(pipefd.data()) != 0)
    {
        return {.ok = false, .body = {}, .error = "Failed to open pipe for curl"};
    }

    const pid_t pid = fork();
    if (pid < 0)
    {
        close(pipefd[0]);
        close(pipefd[1]);
        return {.ok = false, .body = {}, .error = "Failed to start curl process"};
    }

    if (pid == 0)
    {
        close(pipefd[0]);
        ExecCurlChild(pipefd[1], url, max_bytes);
    }

    close(pipefd[1]);
    const std::size_t pipe_cap =
        max_bytes > std::numeric_limits<std::size_t>::max() - kMaxHttpHeaderBytes
            ? std::numeric_limits<std::size_t>::max()
            : max_bytes + kMaxHttpHeaderBytes;
    HttpResult result = ReadCurlPipe(pipefd[0], pipe_cap);
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    return FinalizeCurlHop(std::move(result), status, max_bytes, redirect_out);
}

[[nodiscard]] HttpResult HttpGetPosix(std::string_view url, std::size_t max_bytes)
{
    std::string current(url);
    for (int hop = 0; hop <= kMaxHttpRedirects; ++hop)
    {
        if (!IsAllowedModStoreUrl(current))
        {
            return HttpResult{.ok = false, .body = {}, .error = "Redirect URL is not allowed"};
        }
        std::string next_url;
        HttpResult res = HttpGetPosixHop(current, max_bytes, next_url);
        if (res.ok || next_url.empty())
        {
            return res;
        }
        current = std::move(next_url);
    }
    return HttpResult{.ok = false, .body = {}, .error = "Too many HTTP redirects"};
}
#endif
}

HttpResult HttpGet(std::string_view url, std::size_t max_bytes)
{
    if (!IsAllowedModStoreUrl(url))
    {
        return HttpResult{.ok = false, .body = {}, .error = "URL is not in the GitHub allowlist"};
    }
    if (max_bytes == 0U)
    {
        return HttpResult{.ok = false, .body = {}, .error = "Invalid download size limit"};
    }
#ifdef _WIN32
    return HttpGetWindows(url, max_bytes);
#else
    return HttpGetPosix(url, max_bytes);
#endif
}

}
#endif
