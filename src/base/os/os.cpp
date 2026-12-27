#include "base/os/os.h"

#include "base/os/cpu.h"
#include "base/os/os_internal.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
  #include <intrin.h>
#endif

namespace core
{
namespace
{
constexpr int kHexDigitsPerByte = 2;
constexpr std::size_t kHexAddrChars = sizeof(std::uintptr_t) * kHexDigitsPerByte;
constexpr std::size_t kHexFramingChars = 3U;
constexpr std::size_t kHexLineSize = kHexAddrChars + kHexFramingChars;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uintptr_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789ABCDEF";

constexpr int kSwapAttempts = 20;
constexpr int kUniqueDirectoryAttempts = 100;
constexpr int kHelperMinArgc = 8;
constexpr int kHelperPidArgIndex = 2;
constexpr int kHelperInstallArgIndex = 3;
constexpr int kHelperStagingArgIndex = 4;
constexpr int kHelperBackupArgIndex = 5;
constexpr int kHelperRelaunchExeArgIndex = 6;
constexpr int kHelperCleanupArgIndex = 7;
constexpr int kHelperRelaunchArgIndex = 8;
constexpr std::size_t kHelperFixedArgCount = 7U;

std::atomic<CrashHandlerFn> s_crash_handler{nullptr};
std::atomic<std::uint64_t> s_unique_dir_seq{0U};

constexpr std::uint32_t kCPUBitSse2 = 1U << 0U;
constexpr std::uint32_t kCPUBitSse41 = 1U << 1U;
constexpr std::uint32_t kCPUBitAvx2 = 1U << 2U;
constexpr std::uint32_t kCPUBitFma = 1U << 3U;
constexpr std::uint32_t kCPUBitNeon = 1U << 4U;

[[nodiscard]] std::uint32_t PackCPUFeatures(CPUFeatureSet f) noexcept
{
    return (f.sse2 ? kCPUBitSse2 : 0U) | (f.sse4_1 ? kCPUBitSse41 : 0U) |
           (f.avx2 ? kCPUBitAvx2 : 0U) | (f.fma ? kCPUBitFma : 0U) | (f.neon ? kCPUBitNeon : 0U);
}

[[nodiscard]] CPUFeatureSet UnpackCPUFeatures(std::uint32_t bits) noexcept
{
    return CPUFeatureSet{
        .sse2 = (bits & kCPUBitSse2) != 0U,
        .sse4_1 = (bits & kCPUBitSse41) != 0U,
        .avx2 = (bits & kCPUBitAvx2) != 0U,
        .fma = (bits & kCPUBitFma) != 0U,
        .neon = (bits & kCPUBitNeon) != 0U,
    };
}

[[nodiscard]] CPUFeatureSet FallbackCPUFeatures() noexcept
{
    CPUFeatureSet f{};
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    f.sse2 = __builtin_cpu_supports("sse2") != 0;
    f.sse4_1 = __builtin_cpu_supports("sse4.1") != 0;
    f.avx2 = __builtin_cpu_supports("avx2") != 0;
    f.fma = __builtin_cpu_supports("fma") != 0;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int leaf0[4]{};
    __cpuid(leaf0, 0);
    const int max_leaf = leaf0[0];
    if (max_leaf >= 1)
    {
        int leaf1[4]{};
        __cpuid(leaf1, 1);
        constexpr int kEdxSse2Bit = 1 << 26;
        constexpr int kEcxFmaBit = 1 << 12;
        constexpr int kEcxSse41Bit = 1 << 19;
        constexpr int kEcxOsxsaveBit = 1 << 27;
        constexpr int kEcxAvxBit = 1 << 28;
        f.sse2 = (leaf1[3] & kEdxSse2Bit) != 0;
        f.sse4_1 = (leaf1[2] & kEcxSse41Bit) != 0;
        const bool osxsave_avx =
            (leaf1[2] & (kEcxOsxsaveBit | kEcxAvxBit)) == (kEcxOsxsaveBit | kEcxAvxBit);
        if (osxsave_avx)
        {
            constexpr unsigned long long kXcr0SseAvxMask = (1ULL << 1U) | (1ULL << 2U);
            if ((_xgetbv(0) & kXcr0SseAvxMask) == kXcr0SseAvxMask)
            {
                f.fma = (leaf1[2] & kEcxFmaBit) != 0;
                if (max_leaf >= 7)
                {
                    int leaf7[4]{};
                    __cpuidex(leaf7, 7, 0);
                    constexpr int kEbxAvx2Bit = 1 << 5;
                    f.avx2 = (leaf7[1] & kEbxAvx2Bit) != 0;
                }
            }
        }
    }
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    f.sse2 = true;
#endif
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    f.neon = true;
#endif
    return f;
}

std::atomic<std::uint32_t>& CPUFeatureBitsStore() noexcept
{
    static std::atomic<std::uint32_t> s_bits{PackCPUFeatures(FallbackCPUFeatures())};
    return s_bits;
}

std::atomic<std::uint32_t>& CPUFeatureGenerationStore() noexcept
{
    static std::atomic<std::uint32_t> s_gen{1U};
    return s_gen;
}

std::atomic<int>& SystemRamMiBStore() noexcept
{
    static std::atomic<int> s_mib{0};
    return s_mib;
}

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

bool RemoveAllRetry(const std::filesystem::path& path, std::string* error_out)
{
    if (path.empty())
    {
        return true;
    }
    std::error_code ec;
    for (int attempt = 0; attempt < kSwapAttempts; ++attempt)
    {
        ec.clear();
        std::filesystem::remove_all(path, ec);
        if (!ec)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(detail::kHelperDelayMs));
    }
    if (error_out != nullptr)
    {
        *error_out = std::format("cannot remove \"{}\": {}", path.string(), ec.message());
    }
    return false;
}

bool RenameRetry(const std::filesystem::path& from, const std::filesystem::path& to,
                 std::string* error_out)
{
    std::error_code ec;
    for (int attempt = 0; attempt < kSwapAttempts; ++attempt)
    {
        ec.clear();
        std::filesystem::rename(from, to, ec);
        if (!ec)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(detail::kHelperDelayMs));
    }
    if (error_out != nullptr)
    {
        *error_out = std::format(R"(cannot move "{}" to "{}": {})", from.string(), to.string(),
                                 ec.message());
    }
    return false;
}

std::vector<std::string> MakeHelperArgs(const SelfUpdateRequest& request, unsigned long parent_pid)
{
    std::vector<std::string> args;
    args.reserve(kHelperFixedArgCount + request.relaunch_args.size());
    args.emplace_back(kUpdateHelperFlag);
    args.emplace_back(std::to_string(parent_pid));
    args.push_back(request.install_dir.string());
    args.push_back(request.staging_dir.string());
    args.push_back(request.backup_dir.string());
    args.push_back(request.relaunch_executable.string());
    args.push_back(request.cleanup_dir.string());
    args.insert(args.end(), request.relaunch_args.begin(), request.relaunch_args.end());
    return args;
}

bool ValidateSelfUpdateRequest(const SelfUpdateRequest& request, std::string* error_out)
{
    if (request.install_dir.empty() || request.staging_dir.empty() || request.backup_dir.empty() ||
        request.source_executable.empty() || request.relaunch_executable.empty())
    {
        detail::SetProcessError(error_out, "invalid update install, staging or backup path");
        return false;
    }
    if (request.helper_temp_roots.empty())
    {
        detail::SetProcessError(error_out,
                                "no writable temporary folder is available for the update");
        return false;
    }
    return true;
}

struct UpdateHelperArgs
{
    unsigned long parent_pid = 0U;
    std::filesystem::path install_dir;
    std::filesystem::path staging_dir;
    std::filesystem::path backup_dir;
    std::filesystem::path relaunch_exe;
    std::filesystem::path cleanup_dir;
};

const char* HelperArg(char** argv, int index) noexcept
{
    return argv[index] != nullptr ? argv[index] : "";
}

bool ParseUpdateHelperArgs(int argc, char** argv, UpdateHelperArgs& out)
{
    if (!IsUpdateHelperInvocation(argc, argv) || argc < kHelperMinArgc ||
        argv[kHelperCleanupArgIndex] == nullptr)
    {
        return false;
    }
    const std::string_view pid_text(HelperArg(argv, kHelperPidArgIndex));
    const auto [ptr, ec] =
        std::from_chars(pid_text.data(), pid_text.data() + pid_text.size(), out.parent_pid);
    if (ec != std::errc{} || ptr != pid_text.data() + pid_text.size())
    {
        return false;
    }
    out.install_dir = NormalizeDirectoryPath(HelperArg(argv, kHelperInstallArgIndex));
    out.staging_dir = NormalizeDirectoryPath(HelperArg(argv, kHelperStagingArgIndex));
    out.backup_dir = NormalizeDirectoryPath(HelperArg(argv, kHelperBackupArgIndex));
    out.relaunch_exe = NormalizeDirectoryPath(HelperArg(argv, kHelperRelaunchExeArgIndex));
    out.cleanup_dir = argv[kHelperCleanupArgIndex][0] != '\0'
                          ? NormalizeDirectoryPath(argv[kHelperCleanupArgIndex])
                          : std::filesystem::path{};
    return !out.install_dir.empty() && !out.staging_dir.empty() && !out.backup_dir.empty() &&
           !out.relaunch_exe.empty();
}

bool InstallStagedUpdate(const UpdateHelperArgs& args)
{
    std::error_code fs_ec;
    if (!std::filesystem::is_directory(args.staging_dir, fs_ec))
    {
        return false;
    }
    if (!RemoveAllRetry(args.backup_dir, nullptr))
    {
        return false;
    }
    if (!RenameRetry(args.install_dir, args.backup_dir, nullptr))
    {
        return false;
    }
    if (!RenameRetry(args.staging_dir, args.install_dir, nullptr))
    {
        std::string restore_error;
        (void)RenameRetry(args.backup_dir, args.install_dir, &restore_error);
        return false;
    }
    RemoveDirectoryQuietly(args.install_dir / ".update-new");
    RemoveDirectoryQuietly(args.install_dir.parent_path() /
                           (args.install_dir.filename().string() + ".update-new"));
    if (!args.cleanup_dir.empty())
    {
        RemoveDirectoryQuietly(args.cleanup_dir);
    }
    return true;
}

std::vector<std::string> CollectRelaunchArgs(int argc, char** argv)
{
    std::vector<std::string> relaunch_args;
    relaunch_args.reserve(static_cast<std::size_t>(argc - kHelperRelaunchArgIndex));
    for (int i = kHelperRelaunchArgIndex; i < argc; ++i)
    {
        if (argv[i] != nullptr)
        {
            relaunch_args.emplace_back(argv[i]);
        }
    }
    return relaunch_args;
}

void RollBackFailedRelaunch(const UpdateHelperArgs& args)
{
    const std::filesystem::path failed_dir =
        args.install_dir.parent_path() / (args.install_dir.filename().string() + ".failed-update");
    RemoveDirectoryQuietly(failed_dir);
    std::string swap_error;
    if (RenameRetry(args.install_dir, failed_dir, &swap_error) &&
        RenameRetry(args.backup_dir, args.install_dir, &swap_error))
    {
        RemoveDirectoryQuietly(failed_dir);
        return;
    }
    std::error_code fs_ec;
    if (!std::filesystem::exists(args.install_dir, fs_ec))
    {
        (void)RenameRetry(failed_dir, args.install_dir, nullptr);
        (void)RenameRetry(args.staging_dir, args.install_dir, nullptr);
    }
}

bool PrepareUpdateHelper(const SelfUpdateRequest& request, const std::filesystem::path& root,
                         std::filesystem::path& helper_dir, std::filesystem::path& helper_exe,
                         std::string& error_out)
{
    if (!EnsureDirectoryWritable(root, &error_out))
    {
        return false;
    }
    if (!CreateUniqueDirectory(root, "bof3-update-helper-", helper_dir, &error_out))
    {
        return false;
    }
    helper_exe = helper_dir / request.source_executable.filename();
    std::error_code copy_ec;
    std::filesystem::copy_file(request.source_executable, helper_exe,
                               std::filesystem::copy_options::overwrite_existing, copy_ec);
    if (copy_ec)
    {
        error_out = std::format("cannot copy the update helper to \"{}\": {}", helper_exe.string(),
                                copy_ec.message());
        return false;
    }
    detail::MarkExecutable(helper_exe);
    return true;
}
} // namespace

namespace detail
{
void StoreCrashHandler(CrashHandlerFn handler) noexcept
{
    s_crash_handler.store(handler, std::memory_order_release);
}

CrashHandlerFn LoadCrashHandler() noexcept
{
    return s_crash_handler.load(std::memory_order_acquire);
}

void SetProcessError(std::string* error_out, std::string_view message)
{
    if (error_out != nullptr)
    {
        *error_out = std::string(message);
    }
}
} // namespace detail

void WriteTextRaw(int fd, std::string_view text) noexcept
{
    WriteBytesRaw(fd, std::span<const char>(text.data(), text.size()));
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

std::int64_t WallClockSecondsPlatform() noexcept
{
    return static_cast<std::int64_t>(std::time(nullptr));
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

bool LaunchProcessDetached(const std::filesystem::path& executable,
                           const std::vector<std::string>& args, std::string* error_out)
{
    return detail::LaunchDetached(executable, args, false, error_out);
}

std::filesystem::path NormalizeDirectoryPath(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return {};
    }
    std::filesystem::path out = path.lexically_normal();
    while (out.has_parent_path() && out.filename().empty() && out != out.root_path())
    {
        out = out.parent_path();
    }
    return out;
}

bool PathIsSameOrInside(const std::filesystem::path& parent,
                        const std::filesystem::path& child) noexcept
{
    const std::filesystem::path clean_parent = NormalizeDirectoryPath(parent);
    const std::filesystem::path clean_child = NormalizeDirectoryPath(child);
    if (clean_parent.empty() || clean_child.empty())
    {
        return false;
    }
    auto p = clean_parent.begin();
    auto c = clean_child.begin();
    const auto p_end = clean_parent.end();
    const auto c_end = clean_child.end();
    for (; p != p_end && c != c_end; ++p, ++c)
    {
        if (*p != *c)
        {
            return false;
        }
    }
    return p == p_end;
}

bool EnsureDirectoryWritable(const std::filesystem::path& directory, std::string* error_out)
{
    const std::filesystem::path target = NormalizeDirectoryPath(directory);
    if (target.empty())
    {
        detail::SetProcessError(error_out, "no temporary folder path was provided");
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(target, ec);
    if (ec)
    {
        detail::SetProcessError(error_out, std::format("cannot create directory \"{}\": {}",
                                                       target.string(), ec.message()));
        return false;
    }
    const std::uint64_t seq = s_unique_dir_seq.fetch_add(1U, std::memory_order_relaxed);
    const std::filesystem::path probe =
        target / std::format(".bof3-write-test-{}-{}", detail::ProcessIDForNames(), seq);
    {
        std::ofstream file(probe, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            detail::SetProcessError(
                error_out, std::format("directory \"{}\" is not writable", target.string()));
            return false;
        }
        file.put('x');
        file.close();
        if (!file)
        {
            std::error_code remove_ec;
            std::filesystem::remove(probe, remove_ec);
            detail::SetProcessError(
                error_out, std::format("directory \"{}\" is not writable", target.string()));
            return false;
        }
    }
    std::filesystem::remove(probe, ec);
    return true;
}

bool CreateUniqueDirectory(const std::filesystem::path& parent, std::string_view prefix,
                           std::filesystem::path& out, std::string* error_out)
{
    out.clear();
    const std::filesystem::path clean_parent = NormalizeDirectoryPath(parent);
    if (clean_parent.empty())
    {
        detail::SetProcessError(error_out, "no parent folder for a temporary directory");
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(clean_parent, ec);
    if (ec)
    {
        detail::SetProcessError(error_out, std::format("cannot create directory \"{}\": {}",
                                                       clean_parent.string(), ec.message()));
        return false;
    }
    for (int attempt = 0; attempt < kUniqueDirectoryAttempts; ++attempt)
    {
        const std::uint64_t seq = s_unique_dir_seq.fetch_add(1U, std::memory_order_relaxed);
        const std::filesystem::path candidate =
            clean_parent / std::format("{}{}-{}", prefix, detail::ProcessIDForNames(), seq);
        std::error_code create_ec;
        if (std::filesystem::create_directory(candidate, create_ec))
        {
            out = candidate;
            return true;
        }
        if (create_ec && create_ec != std::errc::file_exists)
        {
            detail::SetProcessError(error_out,
                                    std::format("cannot create directory \"{}\": {}",
                                                candidate.string(), create_ec.message()));
            return false;
        }
    }
    detail::SetProcessError(error_out, std::format("could not create a unique folder under \"{}\"",
                                                   clean_parent.string()));
    return false;
}

void RemoveDirectoryQuietly(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}

bool IsUpdateHelperInvocation(int argc, char** argv) noexcept
{
    return argc >= 2 && argv != nullptr && argv[1] != nullptr &&
           std::string_view(argv[1]) == kUpdateHelperFlag;
}

int RunUpdateHelper(int argc, char** argv) noexcept
{
    UpdateHelperArgs args;
    if (!ParseUpdateHelperArgs(argc, argv, args) || !detail::WaitForParentExit(args.parent_pid))
    {
        return 1;
    }
    if (!InstallStagedUpdate(args))
    {
        return 1;
    }
    const std::vector<std::string> relaunch_args = CollectRelaunchArgs(argc, argv);
    std::string launch_error;
    if (!detail::LaunchDetached(args.relaunch_exe, relaunch_args, false, &launch_error))
    {
        RollBackFailedRelaunch(args);
        return 1;
    }
    detail::CleanupUpdateHelperDir(argv);
    return 0;
}

bool ScheduleSelfUpdate(const SelfUpdateRequest& request, std::string* error_out)
{
    if (!ValidateSelfUpdateRequest(request, error_out))
    {
        return false;
    }
    std::string last_error;
    const unsigned long parent_pid = detail::ProcessIDForNames();
    for (const std::filesystem::path& root : request.helper_temp_roots)
    {
        std::filesystem::path helper_dir;
        std::filesystem::path helper_exe;
        std::string root_error;
        if (!PrepareUpdateHelper(request, root, helper_dir, helper_exe, root_error))
        {
            RemoveDirectoryQuietly(helper_dir);
            last_error = root_error;
            continue;
        }
        const std::vector<std::string> helper_args = MakeHelperArgs(request, parent_pid);
        std::string launch_error;
        if (!detail::LaunchHelperProcess(helper_exe, helper_args, launch_error))
        {
            RemoveDirectoryQuietly(helper_dir);
            last_error = launch_error;
            continue;
        }
        return true;
    }
    detail::SetProcessError(error_out,
                            last_error.empty() ? "could not start the update helper" : last_error);
    return false;
}

void SetSystemRamMiB(int mib) noexcept
{
    SystemRamMiBStore().store(mib > 0 ? mib : 0, std::memory_order_release);
}

int SystemRamMiB() noexcept
{
    return SystemRamMiBStore().load(std::memory_order_acquire);
}

void SetCPUFeatures(CPUFeatureSet features) noexcept
{
    CPUFeatureBitsStore().store(PackCPUFeatures(features), std::memory_order_release);
    CPUFeatureGenerationStore().fetch_add(1U, std::memory_order_acq_rel);
}

std::uint32_t CPUFeaturesGeneration() noexcept
{
    return CPUFeatureGenerationStore().load(std::memory_order_acquire);
}

CPUFeatureSet CPUFeatures() noexcept
{
    return UnpackCPUFeatures(CPUFeatureBitsStore().load(std::memory_order_acquire));
}
} // namespace core
