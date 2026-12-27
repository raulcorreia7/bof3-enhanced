#include "base/os/os.h"

#include "base/os/os_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <vector>

#if CORE_PLATFORM_LINUX
  #include <csignal>
  #include <elf.h>
  #include <execinfo.h>
  #include <fcntl.h>
  #include <link.h>
  #include <pthread.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/prctl.h>
  #include <sys/resource.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <sys/uio.h>
  #include <time.h> // NOLINT(modernize-deprecated-headers)
  #include <ucontext.h> // IWYU pragma: keep
  #include <unistd.h>
#elif CORE_PLATFORM_MACOS
  #include <mach-o/dyld.h>
  #include <mach-o/loader.h>

  #include <csignal>
  #include <execinfo.h>
  #include <fcntl.h>
  #include <mach/mach.h>
  #include <pthread/qos.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <time.h> // NOLINT(modernize-deprecated-headers)
  #include <unistd.h>
#else
  #include <fcntl.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <time.h> // NOLINT(modernize-deprecated-headers)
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
std::uintptr_t ContextSp(void* context) noexcept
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
    #elif CORE_ARCH_ARM64
    if (context != nullptr)
    {
        return static_cast<ucontext_t*>(context)->uc_mcontext.sp;
    }
    #else
    (void)context;
    #endif
    return 0U;
}

constexpr std::size_t kScanWords = 2048;
constexpr int kSampleAttempts = 100;
constexpr int kSampleWaitMs = 10;
    #if CORE_ARCH_ARM64
constexpr unsigned kArm64UserVaBits = 48U;
constexpr std::uintptr_t kArm64UserAddressMask = (std::uintptr_t{1} << kArm64UserVaBits) - 1U;
    #endif

std::array<std::uintptr_t, detail::kMaxStack> s_hang_stack{};
std::atomic<int> s_hang_depth{-1};
pthread_t s_game_thread{};
std::atomic<std::uintptr_t> s_hang_esp{0};

void SampleStack([[maybe_unused]] int signal, [[maybe_unused]] siginfo_t* info, void* context)
{
    const std::uintptr_t pc = ContextPc(context);
    const std::uintptr_t sp = ContextSp(context);
    if (pc == 0U && sp == 0U)
    {
        s_hang_depth = 0;
        return;
    }
    s_hang_stack[0] = pc;
    s_hang_esp = sp;
    s_hang_depth = 1;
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
        std::uintptr_t word = words[i];
    #if CORE_ARCH_ARM64
        // Ubuntu arm64 system libraries sign return addresses with pointer authentication;
        // strip the PAC bits above the 48-bit user virtual address.
        word &= kArm64UserAddressMask;
    #endif
        if (word >= text_begin && word < text_end)
        {
            out[depth++] = word;
        }
    }
    return depth;
}

void ScanHangStack()
{
    const std::size_t depth = ScanStackFromSp(s_hang_stack[0], s_hang_esp.load(), s_hang_stack);
    s_hang_depth = static_cast<int>(depth);
}

    #if CORE_COMPILER_GCC || CORE_COMPILER_CLANG
void OnSanitizerDeath()
{
    std::array<std::uintptr_t, detail::kMaxStack> frames{};
    const auto sp = reinterpret_cast<std::uintptr_t>(frames.data());
    const std::size_t count = ScanStackFromSp(0U, sp, frames);
    if (CrashHandlerFn fn = detail::LoadCrashHandler())
    {
        fn("sanitizer", std::span<const std::uintptr_t>(frames.data(), count));
    }
}
    #endif
  #endif

void CrashSignalEntry(int sig, [[maybe_unused]] siginfo_t* info, void* context)
{
    std::array<std::uintptr_t, detail::kMaxStack> frames{};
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
    if (CrashHandlerFn fn = detail::LoadCrashHandler())
    {
        fn(SignalName(sig), std::span<const std::uintptr_t>(frames.data(), count));
    }
    std::raise(sig);
}
#endif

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

double ReadLinuxCPUSeconds() noexcept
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

struct ExecArgv
{
    std::vector<std::string> strings;
    std::vector<char*> argv;
};

ExecArgv MakeExecArgv(const std::filesystem::path& executable, const std::vector<std::string>& args)
{
    ExecArgv out;
    out.strings.reserve(args.size() + 1U);
    out.strings.push_back(executable.string());
    out.strings.insert(out.strings.end(), args.begin(), args.end());
    out.argv.reserve(out.strings.size() + 1U);
    for (std::string& arg : out.strings)
    {
        out.argv.push_back(arg.data());
    }
    out.argv.push_back(nullptr);
    return out;
}

void RedirectChildToDevNull() noexcept
{
    const int devnull = open("/dev/null", O_RDWR);
    if (devnull < 0)
    {
        return;
    }
    (void)dup2(devnull, STDOUT_FILENO);
    (void)dup2(devnull, STDERR_FILENO);
    (void)dup2(devnull, STDIN_FILENO);
    if (devnull > STDERR_FILENO)
    {
        (void)close(devnull);
    }
}

void RunHelperChild(const ExecArgv& command, const std::filesystem::path& helper_exe, int read_fd,
                    int error_fd)
{
    (void)close(read_fd);
    (void)setsid();
    RedirectChildToDevNull();
    execv(helper_exe.c_str(), command.argv.data());
    const int exec_errno = errno;
    const ssize_t written = write(error_fd, &exec_errno, sizeof(exec_errno));
    (void)written;
    _exit(detail::kExecFailureExitCode);
}

bool ReadHelperExecError(pid_t pid, int read_fd, int& exec_errno_out) noexcept
{
    ssize_t read_bytes = 0;
    do
    {
        read_bytes = read(read_fd, &exec_errno_out, sizeof(exec_errno_out));
    } while (read_bytes < 0 && errno == EINTR);
    (void)close(read_fd);
    if (read_bytes <= 0)
    {
        return false;
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    return true;
}
} // namespace

bool IsStderrTty()
{
    return isatty(STDERR_FILENO) != 0;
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
    std::array<void*, detail::kMaxStack> raw{};
    const int want = static_cast<int>(std::min(out.size(), raw.size()));
    const int got = backtrace(raw.data(), want);
    const std::size_t count = got > 0 ? static_cast<std::size_t>(got) : 0U;
    for (std::size_t i = 0; i < count; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return count;
#else
    return 0U;
#endif
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    detail::StoreCrashHandler(handler);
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
#endif
}

void UninstallCrashHandlers()
{
    detail::StoreCrashHandler(nullptr);
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
#endif
}

bool MakeDirectoryRaw(const char* path) noexcept
{
    constexpr mode_t kDirMode = 0755;
    return mkdir(path, kDirMode) == 0;
}

int OpenWriteFileRaw(const char* path) noexcept
{
    constexpr mode_t kFileMode = 0644;
    return open(path, O_CREAT | O_WRONLY | O_TRUNC, kFileMode);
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
        const auto wrote = write(fd, data.data() + offset, data.size() - offset);
        if (wrote <= 0)
        {
            break;
        }
        offset += static_cast<std::size_t>(wrote);
    }
}

void WriteStderrRaw(std::string_view text) noexcept
{
    WriteTextRaw(STDERR_FILENO, text);
}

void CloseFileRaw(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)close(fd);
    }
}

std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& ec)
{
    return std::filesystem::symlink_status(path, ec);
}

bool IsExecutableFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec) &&
           ::access(path.c_str(), X_OK) == 0;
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
#if defined(__APPLE__)
    out.mtime_sec = static_cast<std::int64_t>(sb.st_mtimespec.tv_sec);
    out.mtime_nsec = static_cast<std::int64_t>(sb.st_mtimespec.tv_nsec);
    out.ctime_sec = static_cast<std::int64_t>(sb.st_ctimespec.tv_sec);
    out.ctime_nsec = static_cast<std::int64_t>(sb.st_ctimespec.tv_nsec);
#else
    out.mtime_sec = static_cast<std::int64_t>(sb.st_mtim.tv_sec);
    out.mtime_nsec = static_cast<std::int64_t>(sb.st_mtim.tv_nsec);
    out.ctime_sec = static_cast<std::int64_t>(sb.st_ctim.tv_sec);
    out.ctime_nsec = static_cast<std::int64_t>(sb.st_ctim.tv_nsec);
#endif
    return true;
}

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    return mode != nullptr ? std::fopen(file_path.c_str(), mode) : nullptr;
}

std::FILE* OpenPrivateWriteFilePlatform(const std::filesystem::path& file_path)
{
    constexpr mode_t kOwnerReadWrite = S_IRUSR | S_IWUSR;
    const int flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW;
    const int fd = open(file_path.c_str(), flags, kOwnerReadWrite);
    if (fd < 0)
    {
        return nullptr;
    }
    if (fchmod(fd, kOwnerReadWrite) != 0)
    {
        (void)close(fd);
        return nullptr;
    }
    std::FILE* file = fdopen(fd, "wb");
    if (file == nullptr)
    {
        (void)close(fd);
    }
    return file;
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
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
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
#if CORE_PLATFORM_MACOS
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
#elif CORE_PLATFORM_LINUX
    return RawProcessCounters{
        .rss_bytes = ReadLinuxRssBytes(),
        .cpu_time_sec = ReadLinuxCPUSeconds(),
    };
#else
    return RawProcessCounters{};
#endif
}

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
    return localtime_r(&seconds, &out) != nullptr;
}

#if CORE_PLATFORM_LINUX
namespace
{
constexpr std::size_t kSelfExePathBufSize = 4096U;
constexpr std::size_t kMaxInMemoryNoteBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kGnuNoteNameBytes = 4U;

constexpr std::size_t AlignUpNote(std::size_t n, std::size_t align) noexcept
{
    return (n + (align - 1U)) & ~(align - 1U);
}

std::string ParseInMemoryElfBuildID(std::span<const std::uint8_t> bytes, std::size_t align)
{
    std::size_t pos = 0U;
    while (pos + sizeof(ElfW(Nhdr)) <= bytes.size())
    {
        ElfW(Nhdr) nhdr{};
        std::memcpy(&nhdr, bytes.data() + pos, sizeof(nhdr));
        pos += sizeof(nhdr);
        const std::size_t name_padded = AlignUpNote(static_cast<std::size_t>(nhdr.n_namesz), align);
        const std::size_t desc_padded = AlignUpNote(static_cast<std::size_t>(nhdr.n_descsz), align);
        if (name_padded > bytes.size() - pos || desc_padded > bytes.size() - pos - name_padded)
        {
            break;
        }
        const bool is_gnu_build_id =
            nhdr.n_type == NT_GNU_BUILD_ID && nhdr.n_namesz == kGnuNoteNameBytes &&
            std::memcmp(bytes.data() + pos, "GNU\0", kGnuNoteNameBytes) == 0;
        if (is_gnu_build_id && nhdr.n_descsz > 0U)
        {
            return detail::FormatHexLowerBytes(
                bytes.subspan(pos + name_padded, static_cast<std::size_t>(nhdr.n_descsz)));
        }
        pos += name_padded + desc_padded;
    }
    return {};
}

bool NoteSegmentIsMapped(const dl_phdr_info* info, const ElfW(Phdr) & note) noexcept
{
    if (note.p_vaddr == 0U || note.p_memsz < sizeof(ElfW(Nhdr)) ||
        note.p_memsz > kMaxInMemoryNoteBytes)
    {
        return false;
    }
    const auto note_vaddr = static_cast<std::uintptr_t>(note.p_vaddr);
    const auto note_size = static_cast<std::size_t>(note.p_memsz);
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & load = info->dlpi_phdr[i];
        if (load.p_type != PT_LOAD || (load.p_flags & PF_R) == 0U)
        {
            continue;
        }
        const auto load_vaddr = static_cast<std::uintptr_t>(load.p_vaddr);
        const auto load_size = static_cast<std::size_t>(load.p_memsz);
        if (note_vaddr >= load_vaddr && note_size <= load_size &&
            (note_vaddr - load_vaddr) <= (load_size - note_size))
        {
            return true;
        }
    }
    return false;
}

std::string ReadBuildIDFromPhdrs(const dl_phdr_info* info)
{
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || !NoteSegmentIsMapped(info, ph))
        {
            continue;
        }
        const auto addr =
            static_cast<std::uintptr_t>(info->dlpi_addr) + static_cast<std::uintptr_t>(ph.p_vaddr);
        const std::span<const std::uint8_t> note_bytes(reinterpret_cast<const std::uint8_t*>(addr),
                                                       static_cast<std::size_t>(ph.p_memsz));
        // GNU build-id notes typically use 4-byte alignment; retry 8-byte for mixed PT_NOTE.
        std::string id = ParseInMemoryElfBuildID(note_bytes, 4U);
        if (id.empty() && ph.p_align == 8U)
        {
            id = ParseInMemoryElfBuildID(note_bytes, 8U);
        }
        if (!id.empty())
        {
            return id;
        }
    }
    return {};
}

std::uintptr_t LowestLoadBase(const dl_phdr_info* info) noexcept
{
    bool has_load = false;
    std::uintptr_t min_vaddr = 0U;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        if (!has_load || vaddr < min_vaddr)
        {
            min_vaddr = vaddr;
            has_load = true;
        }
    }
    return has_load ? static_cast<std::uintptr_t>(info->dlpi_addr) + min_vaddr : 0U;
}

std::string ReadProcSelfExeLink()
{
    std::array<char, kSelfExePathBufSize> buf{};
    const auto len = readlink("/proc/self/exe", buf.data(), buf.size() - 1U);
    if (len <= 0)
    {
        return {};
    }
    return {buf.data(), static_cast<std::size_t>(len)};
}

struct LoadedImageInfoQuery
{
    std::uintptr_t module_base = 0U;
    std::string build_id;
    bool found = false;
};

int ReadMainImageCallback(dl_phdr_info* info, [[maybe_unused]] std::size_t size, void* data)
{
    auto* out = static_cast<LoadedImageInfoQuery*>(data);
    if (info == nullptr || info->dlpi_phdr == nullptr || out == nullptr)
    {
        return 0;
    }
    const bool is_main = info->dlpi_name == nullptr || info->dlpi_name[0] == '\0';
    if (!out->found || is_main)
    {
        out->module_base = LowestLoadBase(info);
        out->build_id = ReadBuildIDFromPhdrs(info);
        out->found = true;
    }
    return is_main ? 1 : 0;
}

struct LoadedModuleQuery
{
    std::filesystem::path target_path;
    std::filesystem::path target_filename;
    std::string build_id;
    bool found = false;
};

int FindModuleBuildIDCallback(dl_phdr_info* info, [[maybe_unused]] std::size_t size, void* data)
{
    auto* q = static_cast<LoadedModuleQuery*>(data);
    if (info == nullptr || info->dlpi_phdr == nullptr || q == nullptr ||
        info->dlpi_name == nullptr || info->dlpi_name[0] == '\0')
    {
        return 0;
    }
    const std::filesystem::path loaded(info->dlpi_name);
    if (loaded != q->target_path)
    {
        if (q->target_filename.empty() || loaded.filename() != q->target_filename)
        {
            return 0;
        }
        std::error_code ec_a;
        std::error_code ec_b;
        const auto canon_loaded = std::filesystem::weakly_canonical(loaded, ec_a);
        const auto canon_target = std::filesystem::weakly_canonical(q->target_path, ec_b);
        if (ec_a || ec_b || canon_loaded != canon_target)
        {
            return 0;
        }
    }
    q->build_id = ReadBuildIDFromPhdrs(info);
    q->found = true;
    return 1;
}
} // namespace
#elif CORE_PLATFORM_MACOS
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
} // namespace
#endif

ProcessBinaryInfo ReadProcessBinaryInfo()
{
#if CORE_PLATFORM_LINUX
    LoadedImageInfoQuery query{};
    dl_iterate_phdr(&ReadMainImageCallback, &query);
    return ProcessBinaryInfo{
        .supported = true,
        .module_base = query.module_base,
        .build_id = std::move(query.build_id),
        .executable_path = ReadProcSelfExeLink(),
        .status = "ok",
    };
#elif CORE_PLATFORM_MACOS
    const mach_header* header = _dyld_get_image_header(0U);
    return ProcessBinaryInfo{
        .supported = true,
        .module_base = reinterpret_cast<std::uintptr_t>(header),
        .build_id = ReadMachOUuid(header),
        .executable_path = ReadMacMainExecutablePath(),
        .status = "ok",
    };
#else
    ProcessBinaryInfo info;
    info.status = "not supported yet";
    return info;
#endif
}

namespace detail
{
std::string FindLoadedElfBuildID(const std::filesystem::path& binary_path)
{
#if CORE_PLATFORM_LINUX
    if (binary_path.empty())
    {
        return {};
    }
    if (binary_path == "/proc/self/exe")
    {
        return ReadProcessBinaryInfo().build_id;
    }
    LoadedModuleQuery query{
        .target_path = binary_path,
        .target_filename = binary_path.filename(),
        .build_id = {},
        .found = false,
    };
    dl_iterate_phdr(&FindModuleBuildIDCallback, &query);
    return std::move(query.build_id);
#else
    (void)binary_path;
    return {};
#endif
}
} // namespace detail

} // namespace core

namespace platform::memory
{

bool MapReadOnlyFile(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    out = {};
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

void UnmapReadOnlyFile(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
        ::munmap(const_cast<std::uint8_t*>(view.data), view.size);
    }
    view = {};
}

std::size_t VirtualPageSize() noexcept
{
    constexpr std::size_t kFallbackPageSize = 4096U;
    const long page = ::sysconf(_SC_PAGESIZE);
    return page > 0 ? static_cast<std::size_t>(page) : kFallbackPageSize;
}

std::size_t VirtualAllocationGranularity() noexcept
{
    return VirtualPageSize();
}

void* VirtualReserve(std::size_t bytes) noexcept
{
    if (bytes == 0U)
    {
        return nullptr;
    }
    void* base = ::mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return base == MAP_FAILED ? nullptr : base;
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
    return ::mprotect(ptr, bytes, PROT_READ | PROT_WRITE) == 0;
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
    (void)::madvise(ptr, bytes, MADV_DONTNEED);
    return ::mprotect(ptr, bytes, PROT_NONE) == 0;
}

void VirtualRelease(void* ptr, std::size_t bytes) noexcept
{
    if (ptr != nullptr && bytes > 0U)
    {
        (void)::munmap(ptr, bytes);
    }
}

} // namespace platform::memory

namespace core
{

std::string_view SharedLibraryExtension() noexcept
{
#if CORE_PLATFORM_MACOS
    return "dylib";
#else
    return "so";
#endif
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

namespace detail
{
unsigned long ProcessIDForNames() noexcept
{
    return static_cast<unsigned long>(getpid());
}

void MarkExecutable(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    const auto current = std::filesystem::status(path, ec).permissions();
    if (ec)
    {
        return;
    }
    std::filesystem::permissions(path,
                                 current | std::filesystem::perms::owner_exec |
                                     std::filesystem::perms::group_exec |
                                     std::filesystem::perms::others_exec,
                                 std::filesystem::perm_options::replace, ec);
}

bool WaitForParentExit(unsigned long pid) noexcept
{
    if (pid == 0U)
    {
        return true;
    }
    const auto target = static_cast<pid_t>(pid);
    for (int attempt = 0; attempt < kHelperWaitAttempts; ++attempt)
    {
        if (::kill(target, 0) != 0 && errno == ESRCH)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(kHelperDelayMs));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kHelperDelayMs));
    }
    return false;
}

bool LaunchDetached(const std::filesystem::path& executable, const std::vector<std::string>& args,
                    bool /*helper*/, std::string* error_out)
{
    ExecArgv command = MakeExecArgv(executable, args);
    int pipe_fds[2] = {-1, -1};
    if (pipe(pipe_fds) != 0)
    {
        SetProcessError(error_out, std::strerror(errno));
        return false;
    }
    (void)fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid < 0)
    {
        SetProcessError(error_out, std::strerror(errno));
        (void)close(pipe_fds[0]);
        (void)close(pipe_fds[1]);
        return false;
    }
    if (pid == 0)
    {
        (void)close(pipe_fds[0]);
        execv(executable.c_str(), command.argv.data());
        const int exec_errno = errno;
        const ssize_t written = write(pipe_fds[1], &exec_errno, sizeof(exec_errno));
        (void)written;
        _exit(kExecFailureExitCode);
    }
    (void)close(pipe_fds[1]);
    int exec_errno = 0;
    if (ReadHelperExecError(pid, pipe_fds[0], exec_errno))
    {
        SetProcessError(error_out, std::strerror(exec_errno));
        return false;
    }
    return true;
}

bool LaunchHelperProcess(const std::filesystem::path& helper_exe,
                         const std::vector<std::string>& helper_args, std::string& error_out)
{
    ExecArgv command = MakeExecArgv(helper_exe, helper_args);
    int pipe_fds[2] = {-1, -1};
    if (pipe(pipe_fds) != 0)
    {
        error_out = std::format("cannot start the update helper: {}", std::strerror(errno));
        return false;
    }
    (void)fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid < 0)
    {
        error_out = std::format("cannot start the update helper: {}", std::strerror(errno));
        (void)close(pipe_fds[0]);
        (void)close(pipe_fds[1]);
        return false;
    }
    if (pid == 0)
    {
        RunHelperChild(command, helper_exe, pipe_fds[0], pipe_fds[1]);
    }
    (void)close(pipe_fds[1]);
    int exec_errno = 0;
    if (ReadHelperExecError(pid, pipe_fds[0], exec_errno))
    {
        error_out = std::format("cannot start the update helper: {}", std::strerror(exec_errno));
        return false;
    }
    return true;
}

void CleanupUpdateHelperDir(char** argv) noexcept
{
    const std::filesystem::path self_dir =
        std::filesystem::path(argv[0] != nullptr ? argv[0] : "").parent_path();
    if (!self_dir.empty())
    {
        RemoveDirectoryQuietly(self_dir);
    }
}
} // namespace detail

void ConfigureCurrentThreadForPacing() noexcept
{
#if defined(__linux__)
    (void)prctl(PR_SET_TIMERSLACK, 1UL, 0, 0, 0);
#elif defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

void ConfigureCurrentThreadForBackground() noexcept
{
#if defined(__linux__)
    constexpr unsigned long kBackgroundTimerSlackNs = 1'000'000UL;
    constexpr int kBackgroundNiceValue = 10;
    (void)prctl(PR_SET_TIMERSLACK, kBackgroundTimerSlackNs, 0, 0, 0);
    (void)setpriority(PRIO_PROCESS, 0, kBackgroundNiceValue);
#elif defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
}

void SleepPreciseNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns <= 0)
    {
        return;
    }
    using Clock = std::chrono::steady_clock;
    constexpr std::int64_t kNsPerSec = 1'000'000'000;
    constexpr std::int64_t kMinMarginNs = 100'000;
    constexpr std::int64_t kMaxMarginNs = 2'000'000;
#if CORE_PLATFORM_LINUX
    constexpr std::int64_t kInitMarginNs = 250'000;
#else
    constexpr std::int64_t kInitMarginNs = 500'000;
#endif
    thread_local std::int64_t margin_ns = kInitMarginNs;
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::nanoseconds(sleep_ns);
    if (sleep_ns > margin_ns)
    {
        const std::int64_t coarse_ns = sleep_ns - margin_ns;
        const auto target_wake = start + std::chrono::nanoseconds(coarse_ns);
#if CORE_PLATFORM_LINUX
        timespec ts{};
        if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        {
            const std::int64_t abs_ns =
                static_cast<std::int64_t>(ts.tv_sec) * kNsPerSec + ts.tv_nsec + coarse_ns;
            ts.tv_sec = static_cast<time_t>(abs_ns / kNsPerSec);
            ts.tv_nsec = static_cast<long>(abs_ns % kNsPerSec);
            while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR)
            {
            }
        }
#else
        timespec req{
            .tv_sec = static_cast<time_t>(coarse_ns / kNsPerSec),
            .tv_nsec = static_cast<long>(coarse_ns % kNsPerSec),
        };
        timespec rem{};
        while (nanosleep(&req, &rem) == -1 && errno == EINTR)
        {
            req = rem;
        }
#endif
        const std::int64_t overshoot =
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - target_wake)
                .count();
        const std::int64_t sample = std::clamp(overshoot + 50'000, kMinMarginNs, kMaxMarginNs);
        margin_ns = (margin_ns * 7 + sample) / 8;
    }
    while (Clock::now() < deadline)
    {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ volatile("yield" ::: "memory");
#else
        std::this_thread::yield();
#endif
    }
}

} // namespace core
