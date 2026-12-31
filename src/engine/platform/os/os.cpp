#include "engine/platform/os/os.h"

#include "engine/core/feature_flags.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/os/os_internal.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace core::os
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
std::atomic<const WebBridgeHooks*> s_web_bridge_hooks{nullptr};
std::atomic<std::uint64_t> s_unique_dir_seq{0U};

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

namespace
{

bool EnsureCleanDirectory(const std::filesystem::path& directory, std::string_view empty_error,
                          std::filesystem::path& out, std::string* error_out)
{
    out = NormalizeDirectoryPath(directory);
    if (out.empty())
    {
        detail::SetProcessError(error_out, empty_error);
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(out, ec);
    if (ec)
    {
        detail::SetProcessError(error_out, std::format("cannot create directory \"{}\": {}",
                                                       out.string(), ec.message()));
        return false;
    }
    return true;
}

std::filesystem::path NextUniquePath(const std::filesystem::path& directory,
                                     std::string_view prefix)
{
    const std::uint64_t seq = s_unique_dir_seq.fetch_add(1U, std::memory_order_relaxed);
    return directory / std::format("{}{}-{}", prefix, detail::ProcessIDForNames(), seq);
}

} // namespace

bool EnsureDirectoryWritable(const std::filesystem::path& directory, std::string* error_out)
{
    std::filesystem::path target;
    if (!EnsureCleanDirectory(directory, "no temporary folder path was provided", target,
                              error_out))
    {
        return false;
    }
    const std::filesystem::path probe = NextUniquePath(target, ".bof3-write-test-");
    {
        memory::UniqueFile file(OpenFilePlatform(probe, "wb"));
        if (!file)
        {
            detail::SetProcessError(
                error_out, std::format("directory \"{}\" is not writable", target.string()));
            return false;
        }
        const bool write_ok = std::fputc('x', file.get()) != EOF;
        const bool close_ok = std::fclose(file.release()) == 0;
        if (!write_ok || !close_ok)
        {
            std::error_code remove_ec;
            std::filesystem::remove(probe, remove_ec);
            detail::SetProcessError(
                error_out, std::format("directory \"{}\" is not writable", target.string()));
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove(probe, ec);
    return true;
}

bool CreateUniqueDirectory(const std::filesystem::path& parent, std::string_view prefix,
                           std::filesystem::path& out, std::string* error_out)
{
    out.clear();
    std::filesystem::path clean_parent;
    if (!EnsureCleanDirectory(parent, "no parent folder for a temporary directory", clean_parent,
                              error_out))
    {
        return false;
    }
    for (int attempt = 0; attempt < kUniqueDirectoryAttempts; ++attempt)
    {
        const std::filesystem::path candidate = NextUniquePath(clean_parent, prefix);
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

ProcessImageRange MainExecutableImageRange() noexcept
{
    static const ProcessImageRange s_range = detail::ComputeMainExecutableImageRange();
    return s_range;
}

std::filesystem::path ResolveBundledSharedLibraryPath(const std::filesystem::path& executable_path,
                                                      std::string_view stem)
{
    if constexpr (kPlatformAndroid)
    {
        (void)executable_path;
        return std::filesystem::path("lib" + SharedLibraryFilename(stem));
    }
    else
    {
        const std::string filename = SharedLibraryFilename(stem);
        if (!executable_path.empty())
        {
            std::error_code ec;
            const std::filesystem::path resolved = std::filesystem::canonical(executable_path, ec);
            const std::filesystem::path& base = ec ? executable_path : resolved;
            const std::filesystem::path exe_dir = base.parent_path();
            if (!exe_dir.empty())
            {
                return exe_dir / filename;
            }
        }
        return std::filesystem::path(filename);
    }
}

bool IsRegularNonSymlinkFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    return !ec && size > 0U;
}

bool ReplaceFileAtomic(const std::filesystem::path& staged_file,
                       const std::filesystem::path& target_file, std::string& error_out,
                       std::string_view file_label)
{
    const auto path_utf8 = [](const std::filesystem::path& p) -> std::string
    {
        const std::u8string u8 = p.u8string();
        return {reinterpret_cast<const char*>(u8.data()), u8.size()};
    };
    std::error_code ec;
    std::filesystem::rename(staged_file, target_file, ec);
    if (!ec)
    {
        return true;
    }
    const std::filesystem::path displaced =
        target_file.parent_path() / (target_file.filename().string() + ".hotfix-old");
    std::error_code rm_ec;
    std::filesystem::remove(displaced, rm_ec);
    std::error_code move_ec;
    const bool had_target = std::filesystem::exists(target_file, move_ec) && !move_ec;
    if (had_target)
    {
        std::filesystem::rename(target_file, displaced, move_ec);
        if (move_ec)
        {
            error_out = "could not move active " + std::string(file_label) + " \"" +
                        path_utf8(target_file) + "\" aside: " + move_ec.message();
            return false;
        }
    }
    ec.clear();
    std::filesystem::rename(staged_file, target_file, ec);
    if (ec)
    {
        if (had_target)
        {
            std::error_code restore_ec;
            std::filesystem::rename(displaced, target_file, restore_ec);
        }
        error_out = "could not swap staged " + std::string(file_label) + " into \"" +
                    path_utf8(target_file) + "\": " + ec.message();
        return false;
    }
    std::filesystem::remove(displaced, rm_ec);
    return true;
}

void RegisterWebBridgeHooks(const WebBridgeHooks* hooks) noexcept
{
    s_web_bridge_hooks.store(hooks, std::memory_order_release);
}

const WebBridgeHooks* ActiveWebBridgeHooks() noexcept
{
    return s_web_bridge_hooks.load(std::memory_order_acquire);
}
} // namespace core::os
