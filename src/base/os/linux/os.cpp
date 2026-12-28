#include "base/os/os.h"

#include "base/os/file_watcher_os_internal.h"
#include "base/os/os_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <link.h>
#include <pthread.h>
#include <sched.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <system_error>
#include <thread>
#include <time.h> // NOLINT(modernize-deprecated-headers)
#include <ucontext.h> // IWYU pragma: keep
#include <unistd.h>
#include <vector>

#if !defined(__ANDROID__) || __ANDROID_API__ >= 33
  #include <execinfo.h>
#endif

#if CORE_COMPILER_GCC || CORE_COMPILER_CLANG
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __sanitizer_set_death_callback(void (*callback)()) __attribute__((weak));
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
#endif

namespace core
{
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" const char __executable_start;
extern "C" const char etext;

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace
{

constexpr std::size_t kScanWords = 2048U;
constexpr int kSampleAttempts = 100;
constexpr int kSampleWaitMs = 10;
constexpr std::size_t kSelfExePathBufSize = 4096U;
constexpr std::size_t kMaxInMemoryNoteBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kGnuNoteNameBytes = 4U;

#if CORE_ARCH_ARM64
constexpr unsigned kArm64UserVaBits = 48U;
constexpr std::uintptr_t kArm64UserAddressMask = (std::uintptr_t{1} << kArm64UserVaBits) - 1U;
#endif

std::array<std::uintptr_t, detail::kMaxStack> s_hang_stack{};
std::atomic<int> s_hang_depth{-1};
pthread_t s_game_thread{};
std::atomic<std::uintptr_t> s_hang_esp{0};

std::uintptr_t ContextPc(void* context) noexcept
{
#if CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RIP]);
    }
#elif CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_EIP]);
    }
#elif CORE_ARCH_ARM64
    if (context != nullptr)
    {
        return static_cast<ucontext_t*>(context)->uc_mcontext.pc;
    }
#else
    (void)context;
#endif
    return 0U;
}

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

constexpr std::size_t AlignUpNote(std::size_t n, std::size_t align) noexcept
{
    return (n + (align - 1U)) & ~(align - 1U);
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
        std::string id = detail::ParseInMemoryElfBuildID(note_bytes, 4U);
        if (id.empty() && ph.p_align == 8U)
        {
            id = detail::ParseInMemoryElfBuildID(note_bytes, 8U);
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

void RecordObservedThread()
{
    s_game_thread = pthread_self();
    s_hang_depth = -1;
}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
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
#else
    std::array<void*, detail::kMaxStack> raw{};
    const int want = static_cast<int>(std::min(out.size(), raw.size()));
    const int got = backtrace(raw.data(), want);
    const std::size_t count = got > 0 ? static_cast<std::size_t>(got) : 0U;
    for (std::size_t i = 0; i < count; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return count;
#endif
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
    return RawProcessCounters{
        .rss_bytes = ReadLinuxRssBytes(),
        .cpu_time_sec = ReadLinuxCPUSeconds(),
    };
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
    LoadedImageInfoQuery query{};
    dl_iterate_phdr(&ReadMainImageCallback, &query);
    return ProcessBinaryInfo{
        .supported = true,
        .module_base = query.module_base,
        .build_id = std::move(query.build_id),
        .executable_path = ReadProcSelfExeLink(),
        .status = "ok",
    };
}

std::string_view SharedLibraryExtension() noexcept
{
    return "so";
}

void ConfigureCurrentThreadForPacing() noexcept
{
    (void)prctl(PR_SET_TIMERSLACK, 1UL, 0, 0, 0);
}

void ConfigureCurrentThreadForBackground() noexcept
{
    constexpr unsigned long kBackgroundTimerSlackNs = 1'000'000UL;
    constexpr int kBackgroundNiceValue = 10;
    (void)prctl(PR_SET_TIMERSLACK, kBackgroundTimerSlackNs, 0, 0, 0);
    (void)setpriority(PRIO_PROCESS, 0, kBackgroundNiceValue);
}

unsigned int AvailableHardwareThreads() noexcept
{
    unsigned int count = std::thread::hardware_concurrency();
    cpu_set_t mask{};
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof(mask), &mask) == 0)
    {
        const int aff = CPU_COUNT(&mask);
        if (aff > 0)
        {
            count = static_cast<unsigned int>(aff);
        }
    }
    // Honor cgroup v2 CPU bandwidth quota when set (e.g. "200000 100000" -> 2 CPUs).
    if (std::FILE* f = std::fopen("/sys/fs/cgroup/cpu.max", "r"); f != nullptr)
    {
        unsigned long long quota = 0ULL;
        unsigned long long period = 0ULL;
        const int parsed = std::fscanf(f, "%llu %llu", &quota, &period);
        (void)std::fclose(f);
        if (parsed == 2 && quota > 0ULL && period > 0ULL)
        {
            const unsigned long long max_q = std::numeric_limits<unsigned long long>::max();
            const unsigned long long rounded = quota <= max_q - (period - 1ULL)
                                                   ? (quota + period - 1ULL) / period
                                                   : quota / period;
            const unsigned long long clamped = std::max<unsigned long long>(1ULL, rounded);
            const unsigned int cgroup_cpus = clamped > std::numeric_limits<unsigned int>::max()
                                                 ? std::numeric_limits<unsigned int>::max()
                                                 : static_cast<unsigned int>(clamped);
            count = count > 0U ? std::min(count, cgroup_cpus) : cgroup_cpus;
        }
    }
    return count;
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
    constexpr std::size_t kFdinfoBytes = 4096U;
    std::vector<std::string> texts;
    std::error_code error;
    for (std::filesystem::directory_iterator it("/proc/self/fd", error), end; !error && it != end;
         it.increment(error))
    {
        std::error_code link_error;
        const auto target = std::filesystem::read_symlink(it->path(), link_error);
        if (link_error || !target.native().starts_with("/dev/dri/"))
        {
            continue;
        }
        const std::filesystem::path fdinfo_path =
            std::filesystem::path("/proc/self/fdinfo") / it->path().filename();
        std::FILE* file = std::fopen(fdinfo_path.c_str(), "rb");
        if (file == nullptr)
        {
            continue;
        }
        std::array<char, kFdinfoBytes> buffer{};
        const std::size_t bytes_read = std::fread(buffer.data(), 1U, buffer.size(), file);
        (void)std::fclose(file);
        if (bytes_read > 0U)
        {
            texts.emplace_back(buffer.data(), bytes_read);
        }
    }
    return texts;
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
    return true;
}

std::size_t CaptureSignalCrashStack(void* context, std::span<std::uintptr_t> out) noexcept
{
    return ScanStackFromSp(ContextPc(context), ContextSp(context), out);
}

void InstallSanitizerDeathHandler() noexcept
{
#if CORE_COMPILER_GCC || CORE_COMPILER_CLANG
    if (&__sanitizer_set_death_callback != nullptr)
    {
        __sanitizer_set_death_callback(OnSanitizerDeath);
    }
#endif
}

std::int64_t InitialSleepMarginNs() noexcept
{
    return 250'000;
}

void CoarseSleepNs(std::int64_t coarse_ns) noexcept
{
    constexpr std::int64_t kNsPerSec = 1'000'000'000;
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
            return FormatHexLowerBytes(
                bytes.subspan(pos + name_padded, static_cast<std::size_t>(nhdr.n_descsz)));
        }
        pos += name_padded + desc_padded;
    }
    return {};
}

std::string FindLoadedElfBuildID(const std::filesystem::path& binary_path)
{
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
