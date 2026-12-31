#include "engine/platform/os/os.h"

#include "engine/platform/os/file_watcher_os_internal.h"
#include "engine/platform/os/os_internal.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <emscripten/emscripten.h>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vector>

namespace core::os
{
namespace
{

// clang-format off
// NOLINTBEGIN(readability-identifier-naming)
EM_JS(int, emscripten_is_browser_runtime, (), {
    return (typeof window !== 'undefined' && typeof requestAnimationFrame !== 'undefined') ? 1 : 0;
});

EM_JS(void, emscripten_mount_idbfs, (const char* path_ptr), {
    if (typeof FS === 'undefined' || typeof IDBFS === 'undefined') {
        return;
    }
    const dir = UTF8ToString(path_ptr);
    try {
        FS.mkdirTree(dir);
        FS.mount(IDBFS, {autoPersist: true}, dir);
        FS.syncfs(true, function(err) {
            if (err && typeof console !== 'undefined') {
                console.error('IDBFS mount sync failed:', err);
            }
        });
    } catch (err) {
        // Already mounted or running without IndexedDB.
    }
});

EM_JS(void, emscripten_flush_idbfs, (), {
    if (typeof FS === 'undefined' || typeof IDBFS === 'undefined') {
        return;
    }
    if (FS.__bof3SyncInFlight || (FS.syncFSRequests | 0) > 0) {
        FS.__bof3SyncPending = true;
        return;
    }
    function runSync() {
        FS.__bof3SyncInFlight = true;
        FS.__bof3SyncPending = false;
        FS.syncfs(false, function(err) {
            FS.__bof3SyncInFlight = false;
            if (err && typeof console !== 'undefined') {
                console.error('IDBFS flush failed:', err);
            }
            if (FS.__bof3SyncPending) {
                FS.__bof3SyncPending = false;
                if ((FS.syncFSRequests | 0) === 0) {
                    runSync();
                }
            }
        });
    }
    runSync();
});
// NOLINTEND(readability-identifier-naming)
// clang-format on

struct MainLoopContext
{
    MainLoopStepFn step = nullptr;
    void* user_data = nullptr;
    bool active = false;
};

MainLoopContext s_main_loop{};

bool IsBrowserRuntime() noexcept
{
    return emscripten_is_browser_runtime() != 0;
}

void MainLoopTrampoline(void* raw_ctx)
{
    auto* ctx = static_cast<MainLoopContext*>(raw_ctx);
    if (ctx == nullptr || ctx->step == nullptr || !ctx->active)
    {
        emscripten_cancel_main_loop();
        return;
    }
    if (!ctx->step(ctx->user_data))
    {
        ctx->active = false;
        emscripten_cancel_main_loop();
    }
}

} // namespace

bool IsStderrTty()
{
    return isatty(STDERR_FILENO) != 0;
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

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> /*out*/) noexcept
{
    return 0U;
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    detail::StoreCrashHandler(handler);
}

void UninstallCrashHandlers()
{
    detail::StoreCrashHandler(nullptr);
}

bool MakeDirectoryRaw(const char* path) noexcept
{
    constexpr mode_t kDirMode = 0755;
    return path != nullptr && mkdir(path, kDirMode) == 0;
}

int OpenWriteFileRaw(const char* path) noexcept
{
    constexpr mode_t kFileMode = 0644;
    return path != nullptr ? open(path, O_CREAT | O_WRONLY | O_TRUNC, kFileMode) : -1;
}

int OpenReadFileRaw(const std::filesystem::path& path) noexcept
{
    return ::open(path.c_str(), O_RDONLY);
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

bool WaitFdReadable(int /*fd*/) noexcept
{
    return false;
}

std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& ec)
{
    return std::filesystem::symlink_status(path, ec);
}

bool IsExecutableFile(const std::filesystem::path& /*path*/) noexcept
{
    return false;
}

void MarkFileExecutable(const std::filesystem::path& /*path*/) noexcept {}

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

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    return mode != nullptr ? std::fopen(file_path.c_str(), mode) : nullptr;
}

std::FILE* OpenPrivateWriteFilePlatform(const std::filesystem::path& file_path)
{
    constexpr mode_t kOwnerReadWrite = S_IRUSR | S_IWUSR;
    const int fd = open(file_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, kOwnerReadWrite);
    if (fd < 0)
    {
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
        detail::SetProcessError(error_out, "cannot rename \"" + from.string() + "\" to \"" +
                                               to.string() + "\": " + ec.message());
        return false;
    }
    return true;
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    return RawProcessCounters{};
}

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
    return localtime_r(&seconds, &out) != nullptr;
}

extern "C"
{
    extern char __global_base[];
    extern char __heap_base[];
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
    ProcessBinaryInfo info;
    info.build_id = std::format("wasm32:{:x}-{:x}", reinterpret_cast<std::uintptr_t>(__global_base),
                                reinterpret_cast<std::uintptr_t>(__heap_base));
    info.status = "wasm32";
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

unsigned int AvailableHardwareThreads() noexcept
{
    return std::thread::hardware_concurrency();
}

std::filesystem::path ModuleDirectoryForAddress(const void* /*address*/)
{
    return {};
}

std::filesystem::path UserDataDirectory(std::string_view /*app_name*/)
{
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

} // namespace core::os

namespace platform::memory
{
namespace
{

bool ReadFdExact(int fd, std::uint8_t* dst, std::size_t size) noexcept
{
    std::size_t offset = 0U;
    while (offset < size)
    {
        const auto got = ::read(fd, dst + offset, size - offset);
        if (got <= 0)
        {
            return false;
        }
        offset += static_cast<std::size_t>(got);
    }
    return true;
}

} // namespace

bool MapReadOnlyFile(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    out = {};
    // Browser disc tracks may be sparse. Keep them on the seekable stdio path.
    if (sequential && core::os::IsBrowserRuntime() && file_path.string().starts_with("/disc/"))
    {
        return false;
    }
    const int fd = ::open(file_path.c_str(), O_RDONLY);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
    {
        (void)::close(fd);
        return false;
    }
    const auto size = static_cast<std::size_t>(st.st_size);
    auto* buffer = new (std::nothrow) std::uint8_t[size];
    if (buffer == nullptr)
    {
        (void)::close(fd);
        return false;
    }
    const bool ok = ReadFdExact(fd, buffer, size);
    (void)::close(fd);
    if (!ok)
    {
        delete[] buffer;
        return false;
    }
    out.data = buffer;
    out.size = size;
    return true;
}

void UnmapReadOnlyFile(MappedFileView& view) noexcept
{
    delete[] view.data;
    view = {};
}

std::size_t VirtualPageSize() noexcept
{
    constexpr std::size_t kWasmPageSize = 65536U;
    return kWasmPageSize;
}

std::size_t VirtualAllocationGranularity() noexcept
{
    return VirtualPageSize();
}

void* VirtualReserve(std::size_t /*bytes*/) noexcept
{
    return nullptr;
}

bool VirtualCommit(void* /*ptr*/, std::size_t /*bytes*/) noexcept
{
    return false;
}

bool VirtualDecommit(void* /*ptr*/, std::size_t /*bytes*/) noexcept
{
    return false;
}

void VirtualRelease(void* /*ptr*/, std::size_t /*bytes*/) noexcept {}

} // namespace platform::memory

namespace core::os
{

std::string_view SharedLibraryExtension() noexcept
{
    return "wasm";
}

void RunMainLoopPlatform(MainLoopStepFn step, void* user_data)
{
    if (step == nullptr)
    {
        return;
    }
    if (!IsBrowserRuntime())
    {
        while (step(user_data))
        {
        }
        return;
    }
    s_main_loop = MainLoopContext{.step = step, .user_data = user_data, .active = true};
    emscripten_set_main_loop_arg(MainLoopTrampoline, &s_main_loop, 0, true);
}

void MountPersistentSavesPlatform(std::string_view mount_path)
{
    if (mount_path.empty() || !IsBrowserRuntime())
    {
        return;
    }
    const std::string path_str(mount_path);
    emscripten_mount_idbfs(path_str.c_str());
}

void FlushPersistentSavesPlatform()
{
    if (!IsBrowserRuntime())
    {
        return;
    }
    emscripten_flush_idbfs();
}

void ConfigureCurrentThreadForPacing() noexcept {}

void ConfigureCurrentThreadForBackground() noexcept {}

void SleepPreciseNs(std::int64_t /*sleep_ns*/) noexcept {}

namespace detail
{

unsigned long ProcessIDForNames() noexcept
{
    return static_cast<unsigned long>(getpid());
}

void MarkExecutable(const std::filesystem::path& /*path*/) noexcept {}

bool WaitForParentExit(unsigned long /*pid*/) noexcept
{
    return false;
}

bool LaunchDetached(const std::filesystem::path& /*executable*/,
                    const std::vector<std::string>& /*args*/, bool /*helper*/,
                    std::string* error_out)
{
    SetProcessError(error_out, "detached process launch is not supported on WebAssembly");
    return false;
}

bool LaunchHelperProcess(const std::filesystem::path& /*helper_exe*/,
                         const std::vector<std::string>& /*helper_args*/, std::string& error_out)
{
    error_out = "self-update helper processes are not supported on WebAssembly";
    return false;
}

void CleanupUpdateHelperDir(char** /*argv*/) noexcept {}

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
    // WebAssembly is Harvard-architecture: compile-time function table indices live in
    // [1, __global_base) while static .rodata/.data/.bss live in [__global_base, __heap_base).
    // Both are fixed for a given build_id; dynamic heap pointers (>= __heap_base) stay rejected.
    const auto end = reinterpret_cast<std::uintptr_t>(__heap_base);
    if (end > 1U)
    {
        return ProcessImageRange{.begin = 1U, .end = end};
    }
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
} // namespace core::os

extern "C"
{
    EMSCRIPTEN_KEEPALIVE void engine_web_set_paused(int paused)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_paused != nullptr)
        {
            h->set_paused(paused);
        }
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_is_paused()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->is_paused != nullptr)
        {
            return h->is_paused();
        }
        return 0;
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_reset()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks(); h != nullptr && h->reset != nullptr)
        {
            h->reset();
        }
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_turbo(int factor)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_turbo != nullptr)
        {
            h->set_turbo(factor);
        }
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_muted(int muted)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_muted != nullptr)
        {
            h->set_muted(muted);
        }
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_volume(float volume)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_volume != nullptr)
        {
            h->set_volume(volume);
        }
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_quick_save(int slot)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->quick_save != nullptr)
        {
            return h->quick_save(slot);
        }
        return 0;
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_quick_load(int slot)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->quick_load != nullptr)
        {
            return h->quick_load(slot);
        }
        return 0;
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_preset(const char* preset)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_preset != nullptr)
        {
            h->set_preset(preset);
        }
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_aspect(const char* aspect)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_aspect != nullptr)
        {
            h->set_aspect(aspect);
        }
    }

    EMSCRIPTEN_KEEPALIVE void engine_web_set_virtual_pad(std::uint32_t buttons)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->set_virtual_pad != nullptr)
        {
            h->set_virtual_pad(buttons);
        }
    }

    EMSCRIPTEN_KEEPALIVE const std::uint8_t* engine_web_capture_rgba()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->capture_rgba != nullptr)
        {
            return h->capture_rgba();
        }
        return nullptr;
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_capture_width()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->capture_width != nullptr)
        {
            return h->capture_width();
        }
        return 0;
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_capture_height()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->capture_height != nullptr)
        {
            return h->capture_height();
        }
        return 0;
    }

    EMSCRIPTEN_KEEPALIVE const char* engine_web_get_telemetry()
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->get_telemetry != nullptr)
        {
            return h->get_telemetry();
        }
        return "";
    }

    EMSCRIPTEN_KEEPALIVE const char* engine_web_dev_exec(const char* cmd)
    {
        if (const auto* h = core::os::ActiveWebBridgeHooks();
            h != nullptr && h->dev_exec != nullptr)
        {
            return h->dev_exec(cmd);
        }
        return R"({"ok":false,"lines":[{"severity":"error","text":"engine not ready"}]})";
    }
}
