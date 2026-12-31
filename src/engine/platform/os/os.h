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

namespace core::os
{

using CrashHandlerFn = void (*)(const char* reason, std::span<const std::uintptr_t> stack);

bool IsStderrTty();

bool TryReadStdinChunk(std::string& out);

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

struct WebBridgeHooks
{
    void (*set_paused)(int paused) = nullptr;
    int (*is_paused)() = nullptr;
    void (*reset)() = nullptr;
    void (*set_turbo)(int factor) = nullptr;
    void (*set_muted)(int muted) = nullptr;
    void (*set_volume)(float volume) = nullptr;
    int (*quick_save)(int slot) = nullptr;
    int (*quick_load)(int slot) = nullptr;
    void (*set_preset)(const char* preset) = nullptr;
    void (*set_aspect)(const char* aspect) = nullptr;
    void (*set_virtual_pad)(std::uint32_t buttons) = nullptr;
    const std::uint8_t* (*capture_rgba)() = nullptr;
    int (*capture_width)() = nullptr;
    int (*capture_height)() = nullptr;
    const char* (*get_telemetry)() = nullptr;
    const char* (*dev_exec)(const char* cmd) = nullptr;
};

void RegisterWebBridgeHooks(const WebBridgeHooks* hooks) noexcept;
[[nodiscard]] const WebBridgeHooks* ActiveWebBridgeHooks() noexcept;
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

} // namespace core::os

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

namespace core::os
{

[[nodiscard]] std::string_view SharedLibraryExtension() noexcept;
[[nodiscard]] std::string SharedLibraryFilename(std::string_view stem);

[[nodiscard]] const char* GetEnv(const char* name) noexcept;

[[nodiscard]] inline bool EnvFlagTruthy(const char* name) noexcept
{
    const char* value = GetEnv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
}

[[nodiscard]] std::filesystem::path NormalizeDirectoryPath(const std::filesystem::path& path);
[[nodiscard]] bool PathIsSameOrInside(const std::filesystem::path& parent,
                                      const std::filesystem::path& child) noexcept;
[[nodiscard]] bool EnsureDirectoryWritable(const std::filesystem::path& directory,
                                           std::string* error_out = nullptr);
[[nodiscard]] bool CreateUniqueDirectory(const std::filesystem::path& parent,
                                         std::string_view prefix, std::filesystem::path& out,
                                         std::string* error_out = nullptr);

void RemoveDirectoryQuietly(const std::filesystem::path& path) noexcept;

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

[[nodiscard]] bool ScheduleSelfUpdate(const SelfUpdateRequest& request,
                                      std::string* error_out = nullptr);
[[nodiscard]] bool LaunchProcessDetached(const std::filesystem::path& executable,
                                         const std::vector<std::string>& args,
                                         std::string* error_out = nullptr);
[[nodiscard]] bool IsUpdateHelperInvocation(int argc, char** argv) noexcept;
[[nodiscard]] int RunUpdateHelper(int argc, char** argv) noexcept;

using MainLoopStepFn = bool (*)(void* user_data);

void RunMainLoopPlatform(MainLoopStepFn step, void* user_data);
void MountPersistentSavesPlatform(std::string_view mount_path);
void FlushPersistentSavesPlatform();
void ConfigureCurrentThreadForPacing() noexcept;
void ConfigureCurrentThreadForBackground() noexcept;
void SleepPreciseNs(std::int64_t sleep_ns) noexcept;
[[nodiscard]] unsigned int AvailableHardwareThreads() noexcept;
[[nodiscard]] int OpenReadFileRaw(const std::filesystem::path& path) noexcept;
[[nodiscard]] std::ptrdiff_t ReadBytesRaw(int fd, std::span<std::uint8_t> out) noexcept;
void RewindFdRaw(int fd) noexcept;
[[nodiscard]] int DupFdRaw(int fd) noexcept;
void MarkFileExecutable(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool WaitFdReadable(int fd) noexcept;
[[nodiscard]] std::filesystem::path ModuleDirectoryForAddress(const void* address);
[[nodiscard]] std::filesystem::path UserDataDirectory(std::string_view app_name);
[[nodiscard]] std::filesystem::path LocalCacheDirectory(std::string_view app_name);
[[nodiscard]] std::filesystem::path
ResolveBundledSharedLibraryPath(const std::filesystem::path& executable_path,
                                std::string_view stem);
[[nodiscard]] bool IsRegularNonSymlinkFile(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool ReplaceFileAtomic(const std::filesystem::path& staged_file,
                                     const std::filesystem::path& target_file,
                                     std::string& error_out, std::string_view file_label = "file");

} // namespace core::os

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using os::GetEnv;
using os::MainExecutablePath;
using os::ProcessBinaryInfo;
using os::ReadBinaryBuildID;
using os::ReadProcessBinaryInfo;
} // namespace core
