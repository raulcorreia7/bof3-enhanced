#include "engine/platform/os/os.h"

#include "engine/platform/os/os_internal.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#if defined(__linux__) || defined(__APPLE__) || defined(__ANDROID__)
  #include <dlfcn.h>
#endif
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <poll.h>
#include <span>
#include <stdio.h> // NOLINT(modernize-deprecated-headers)
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <time.h> // NOLINT(modernize-deprecated-headers)
#include <unistd.h>
#include <vector>

namespace core::os
{
namespace
{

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

void CrashSignalEntry(int sig, [[maybe_unused]] siginfo_t* info, void* context)
{
    std::array<std::uintptr_t, detail::kMaxStack> frames{};
    const std::size_t count = detail::CaptureSignalCrashStack(context, frames);
    if (CrashHandlerFn fn = detail::LoadCrashHandler())
    {
        fn(SignalName(sig), std::span<const std::uintptr_t>(frames.data(), count));
    }
    std::raise(sig);
}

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

bool TryReadStdinChunk(std::string& out)
{
    struct pollfd pfd{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
    if (::poll(&pfd, 1, 0) <= 0 || (pfd.revents & POLLIN) == 0)
    {
        return false;
    }
    std::array<char, 512> chunk{};
    const ssize_t n = ::read(STDIN_FILENO, chunk.data(), chunk.size());
    if (n <= 0)
    {
        return false;
    }
    out.append(chunk.data(), static_cast<std::size_t>(n));
    return true;
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    detail::StoreCrashHandler(handler);
    if (!detail::SupportsSignalCrashHandlers())
    {
        return;
    }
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
    detail::InstallSanitizerDeathHandler();
}

void UninstallCrashHandlers()
{
    detail::StoreCrashHandler(nullptr);
    if (!detail::SupportsSignalCrashHandlers())
    {
        return;
    }
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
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

int OpenReadFileRaw(const std::filesystem::path& path) noexcept
{
    return ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
}

std::ptrdiff_t ReadBytesRaw(int fd, std::span<std::uint8_t> out) noexcept
{
    if (fd < 0)
    {
        return -1;
    }
    return ::read(fd, out.data(), out.size());
}

void RewindFdRaw(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)::lseek(fd, 0, SEEK_SET);
    }
}

int DupFdRaw(int fd) noexcept
{
    return fd >= 0 ? ::dup(fd) : -1;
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

bool WaitFdReadable(int fd) noexcept
{
    if (fd < 0)
    {
        return false;
    }
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;
    for (;;)
    {
        const int rc = ::poll(&pfd, 1U, -1);
        if (rc < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return false;
        }
        return rc > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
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

void MarkFileExecutable(const std::filesystem::path& path) noexcept
{
    detail::MarkExecutable(path);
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

#if defined(__linux__) || defined(__APPLE__) || defined(__ANDROID__)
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
#endif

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

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
    return localtime_r(&seconds, &out) != nullptr;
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

void SleepPreciseNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns <= 0)
    {
        return;
    }
    using Clock = std::chrono::steady_clock;
    constexpr std::int64_t kMinMarginNs = 100'000;
    constexpr std::int64_t kMaxMarginNs = 2'000'000;
    thread_local std::int64_t margin_ns = detail::InitialSleepMarginNs();
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::nanoseconds(sleep_ns);
    if (sleep_ns > margin_ns)
    {
        const std::int64_t coarse_ns = sleep_ns - margin_ns;
        const auto target_wake = start + std::chrono::nanoseconds(coarse_ns);
        detail::CoarseSleepNs(coarse_ns);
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
        SetProcessError(error_out, std::generic_category().message(errno));
        return false;
    }
    (void)fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid < 0)
    {
        SetProcessError(error_out, std::generic_category().message(errno));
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
        SetProcessError(error_out, std::generic_category().message(exec_errno));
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
        error_out = std::format("cannot start the update helper: {}",
                                std::generic_category().message(errno));
        return false;
    }
    (void)fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid < 0)
    {
        error_out = std::format("cannot start the update helper: {}",
                                std::generic_category().message(errno));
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
        error_out = std::format("cannot start the update helper: {}",
                                std::generic_category().message(exec_errno));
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
} // namespace core::os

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
