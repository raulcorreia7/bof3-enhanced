#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
  #define CORE_PLATFORM_WINDOWS 1
#else
  #define CORE_PLATFORM_WINDOWS 0
#endif

#if defined(__linux__)
  #define CORE_PLATFORM_LINUX 1
#else
  #define CORE_PLATFORM_LINUX 0
#endif

#if defined(__APPLE__) && defined(__MACH__)
  #define CORE_PLATFORM_MACOS 1
#else
  #define CORE_PLATFORM_MACOS 0
#endif

#if defined(__EMSCRIPTEN__)
  #define CORE_PLATFORM_WASM 1
#else
  #define CORE_PLATFORM_WASM 0
#endif

#if defined(__x86_64__) || defined(_M_X64)
  #define CORE_ARCH_X64 1
#else
  #define CORE_ARCH_X64 0
#endif

#if defined(__i386__) || defined(_M_IX86)
  #define CORE_ARCH_X86 1
#else
  #define CORE_ARCH_X86 0
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
  #define CORE_ARCH_ARM64 1
#else
  #define CORE_ARCH_ARM64 0
#endif

#if defined(__wasm__)
  #define CORE_ARCH_WASM 1
#else
  #define CORE_ARCH_WASM 0
#endif

#if UINTPTR_MAX == 0xFFFFFFFFu
  #define CORE_PTR32 1
#else
  #define CORE_PTR32 0
#endif

#if defined(__clang__)
  #define CORE_COMPILER_CLANG 1
#else
  #define CORE_COMPILER_CLANG 0
#endif

#if defined(__GNUC__) && !defined(__clang__)
  #define CORE_COMPILER_GCC 1
#else
  #define CORE_COMPILER_GCC 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
  #define CORE_COMPILER_MSVC 1
#else
  #define CORE_COMPILER_MSVC 0
#endif

#if CORE_PLATFORM_WINDOWS
  #define CORE_EXPORT __declspec(dllexport)
#else
  #define CORE_EXPORT __attribute__((visibility("default")))
#endif

#if defined(CORE_SHARED)
  #if CORE_PLATFORM_WINDOWS
    #if defined(CORE_EXPORTS)
      #define CORE_API __declspec(dllexport)
    #else
      #define CORE_API __declspec(dllimport)
    #endif
  #else
    #define CORE_API __attribute__((visibility("default")))
  #endif
#else
  #define CORE_API
#endif

#if CORE_COMPILER_MSVC
  #define CORE_FORCEINLINE __forceinline
  #define CORE_NOINLINE __declspec(noinline)
  #define CORE_UNREACHABLE() __assume(0)
#elif CORE_COMPILER_GCC || CORE_COMPILER_CLANG
  #define CORE_FORCEINLINE inline __attribute__((always_inline))
  #define CORE_NOINLINE __attribute__((noinline))
  #define CORE_UNREACHABLE() __builtin_unreachable()
#else
  #define CORE_FORCEINLINE inline
  #define CORE_NOINLINE
  #define CORE_UNREACHABLE() ((void)0)
#endif

#define CORE_ALIGN_N(n) alignas(n)

namespace core
{

using CrashHandlerFn = void (*)(const char* reason, std::span<const std::uintptr_t> stack);

bool IsStderrTty();

void RecordObservedThread();

std::span<const std::uintptr_t> SampleObservedThreadStack();

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept;

void InstallCrashHandlers(CrashHandlerFn handler);

void UninstallCrashHandlers();

bool MakeDirectoryRaw(const char* path) noexcept;

int OpenWriteFileRaw(const char* path) noexcept;

void WriteBytesRaw(int fd, std::span<const char> data) noexcept;

void WriteTextRaw(int fd, std::string_view text) noexcept;

void WriteStderrRaw(std::string_view text) noexcept;

void CloseFileRaw(int fd) noexcept;

void WriteStackTraceRaw(int fd, std::span<const std::uintptr_t> stack) noexcept;

[[nodiscard]] std::filesystem::file_status LinkStatus(const std::filesystem::path& path,
                                                      std::error_code& ec);

[[nodiscard]] bool IsExecutableFile(const std::filesystem::path& path) noexcept;

struct RegularFileStamp
{
    std::uint64_t size = 0U;
    std::uint64_t dev = 0U;
    std::uint64_t ino = 0U;
    std::int64_t mtime_sec = 0;
    std::int64_t mtime_nsec = 0;
    std::int64_t ctime_sec = 0;
    std::int64_t ctime_nsec = 0;

    [[nodiscard]] bool operator==(const RegularFileStamp&) const noexcept = default;
};

[[nodiscard]] bool ReadRegularFileStamp(const std::filesystem::path& path,
                                        RegularFileStamp& out) noexcept;

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode);

std::FILE* OpenPrivateWriteFilePlatform(const std::filesystem::path& file_path);

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept;

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out);

struct RawProcessCounters
{
    std::uint64_t rss_bytes = 0U;
    double cpu_time_sec = 0.0;
};

RawProcessCounters ReadProcessCountersPlatform() noexcept;

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept;

[[nodiscard]] std::int64_t WallClockSecondsPlatform() noexcept;

struct ProcessBinaryInfo
{
    bool supported = false;
    std::uintptr_t module_base = 0U;
    std::string build_id;
    std::string executable_path;
    std::string status;
};

struct ProcessImageRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

[[nodiscard]] ProcessImageRange MainExecutableImageRange() noexcept;
[[nodiscard]] ProcessImageRange ImageRangeForAddress(const void* address) noexcept;
[[nodiscard]] std::filesystem::path MainExecutablePath();

struct SymbolizedFrame
{
    std::uintptr_t address = 0U;
    std::string symbol;
    std::uintptr_t offset = 0U;
    bool resolved = false;
};

struct SymbolizeResult
{
    bool supported = false;
    bool ok = false;
    std::string status;
    std::vector<SymbolizedFrame> frames;
};

[[nodiscard]] ProcessBinaryInfo ReadProcessBinaryInfo();
[[nodiscard]] std::string ReadBinaryBuildID(const std::filesystem::path& binary_path);

[[nodiscard]] SymbolizeResult SymbolizeAddressesPlatform(const std::filesystem::path& binary_path,
                                                         std::string_view expected_build_id,
                                                         std::uintptr_t module_base,
                                                         std::span<const std::uintptr_t> addresses);

} // namespace core

namespace platform::memory
{

struct MappedFileView
{
    const std::uint8_t* data = nullptr;
    std::size_t size = 0U;
    void* os_handle = nullptr;
};

[[nodiscard]] bool MapReadOnlyFile(const std::filesystem::path& file_path, MappedFileView& out,
                                   bool sequential = false) noexcept;

void UnmapReadOnlyFile(MappedFileView& view) noexcept;

[[nodiscard]] std::size_t VirtualPageSize() noexcept;
[[nodiscard]] std::size_t VirtualAllocationGranularity() noexcept;
[[nodiscard]] void* VirtualReserve(std::size_t bytes) noexcept;
[[nodiscard]] bool VirtualCommit(void* ptr, std::size_t bytes) noexcept;
[[nodiscard]] bool VirtualDecommit(void* ptr, std::size_t bytes) noexcept;
void VirtualRelease(void* ptr, std::size_t bytes) noexcept;

} // namespace platform::memory

namespace core
{

[[nodiscard]] std::string_view SharedLibraryExtension() noexcept;
[[nodiscard]] std::string SharedLibraryFilename(std::string_view stem);

[[nodiscard]] const char* GetEnv(const char* name) noexcept;

[[nodiscard]] inline bool EnvFlagTruthy(const char* name) noexcept
{
    const char* value = GetEnv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
}

/// Resolve lexical path elements and remove trailing directory separators so sibling paths such
/// as INSTALL_DIR.update-staging never land inside INSTALL_DIR when a base path includes one.
[[nodiscard]] std::filesystem::path NormalizeDirectoryPath(const std::filesystem::path& path);

/// True when child names the same directory as parent or lies inside it.
[[nodiscard]] bool PathIsSameOrInside(const std::filesystem::path& parent,
                                      const std::filesystem::path& child) noexcept;

/// Create the directory if needed and verify a regular file can be written inside it.
[[nodiscard]] bool EnsureDirectoryWritable(const std::filesystem::path& directory,
                                           std::string* error_out = nullptr);

/// Create a fresh unique directory under parent. Parent must already exist or be creatable.
[[nodiscard]] bool CreateUniqueDirectory(const std::filesystem::path& parent,
                                         std::string_view prefix, std::filesystem::path& out,
                                         std::string* error_out = nullptr);

void RemoveDirectoryQuietly(const std::filesystem::path& path) noexcept;

/// Internal CLI flag emitted when the game binary runs as its own out-of-process update helper.
inline constexpr std::string_view kUpdateHelperFlag = "--bof3-update-helper";

struct SelfUpdateRequest
{
    std::filesystem::path install_dir;
    std::filesystem::path staging_dir;
    std::filesystem::path backup_dir;
    std::filesystem::path source_executable;
    std::filesystem::path relaunch_executable;
    std::filesystem::path cleanup_dir;
    std::vector<std::filesystem::path> helper_temp_roots;
    std::vector<std::string> relaunch_args;
};

/// Copy the running executable into a writable temp folder and launch it detached in helper mode.
/// The helper waits for this process to exit, backs up the install, swaps the prepared directory,
/// rolls back on failure, cleans stale directories, and relaunches the updated executable.
[[nodiscard]] bool ScheduleSelfUpdate(const SelfUpdateRequest& request,
                                      std::string* error_out = nullptr);

/// True when argv selects the out-of-process update helper mode.
/// Start a replacement process without waiting for it. `args` excludes argv[0].
[[nodiscard]] bool LaunchProcessDetached(const std::filesystem::path& executable,
                                         const std::vector<std::string>& args,
                                         std::string* error_out = nullptr);

[[nodiscard]] bool IsUpdateHelperInvocation(int argc, char** argv) noexcept;

/// Run the self-invoked update helper; call before loading game modules or initializing SDL.
[[nodiscard]] int RunUpdateHelper(int argc, char** argv) noexcept;

using MainLoopStepFn = bool (*)(void* user_data);

/// Drive a frame callback until it returns false (yields to requestAnimationFrame on WebAssembly).
void RunMainLoopPlatform(MainLoopStepFn step, void* user_data);

/// Mount persistent save storage (IDBFS on WebAssembly; no-op on native platforms).
void MountPersistentSavesPlatform(std::string_view mount_path);

/// Flush buffered persistent saves (IDBFS syncfs on WebAssembly; no-op on native platforms).
void FlushPersistentSavesPlatform();

/// Configure the current thread for low-jitter interactive frame pacing (zero privilege).
void ConfigureCurrentThreadForPacing() noexcept;

/// Configure the current thread for low-power background work (timer coalescing / E-core QoS).
void ConfigureCurrentThreadForBackground() noexcept;

/// Adaptive coarse-sleep + short spin-tail for sub-100us frame pacing without constant busy-wait.
void SleepPreciseNs(std::int64_t sleep_ns) noexcept;

/// Logical hardware threads available to this process (honoring Linux affinity and cgroup quotas).
[[nodiscard]] unsigned int AvailableHardwareThreads() noexcept;

/// Open a file read-only as a raw OS file descriptor (-1 on failure).
[[nodiscard]] int OpenReadFileRaw(const std::filesystem::path& path) noexcept;

/// Read bytes from a raw OS file descriptor (-1 on error, 0 on EOF).
[[nodiscard]] std::ptrdiff_t ReadBytesRaw(int fd, std::span<std::uint8_t> out) noexcept;

/// Seek a raw OS file descriptor back to byte offset 0.
void RewindFdRaw(int fd) noexcept;

/// Duplicate a raw OS file descriptor (-1 on failure).
[[nodiscard]] int DupFdRaw(int fd) noexcept;

/// Set executable permission bits on a regular file (no-op on Windows/Wasm).
void MarkFileExecutable(const std::filesystem::path& path) noexcept;

/// Block until a raw OS file descriptor is readable (returns false if polling is unsupported).
[[nodiscard]] bool WaitFdReadable(int fd) noexcept;

/// Return the directory containing the shared object/module that owns `address` (empty if unknown).
[[nodiscard]] std::filesystem::path ModuleDirectoryForAddress(const void* address);

/// Read raw Linux `/proc/self/fdinfo/*` texts for open `/dev/dri/*` descriptors (empty on
/// non-Linux).
[[nodiscard]] std::vector<std::string> ReadDrmFdinfoTexts();

/// Side-effect-free OS user data directory for `app_name` (does not create directories).
[[nodiscard]] std::filesystem::path UserDataDirectory(std::string_view app_name);

/// Side-effect-free OS local cache/temp directory for `app_name` (does not create directories).
[[nodiscard]] std::filesystem::path LocalCacheDirectory(std::string_view app_name);

/// Resolve a bundled shared library next to `executable_path` (or bare Android SONAME).
[[nodiscard]] std::filesystem::path
ResolveBundledSharedLibraryPath(const std::filesystem::path& executable_path,
                                std::string_view stem);

}
