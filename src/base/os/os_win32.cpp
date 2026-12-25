#include "base/os/os.h"
#include "base/os/os_internal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
  #define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <bcrypt.h>
#include <psapi.h>
// clang-format on
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

namespace core
{
namespace
{
LONG WINAPI WindowsCrashFilter([[maybe_unused]] EXCEPTION_POINTERS* info)
{
    std::array<std::uintptr_t, detail::kMaxStack> frames{};
    const std::size_t count = CaptureCurrentStack(frames);
    if (CrashHandlerFn fn = detail::LoadCrashHandler())
    {
        fn("exception", std::span<const std::uintptr_t>(frames.data(), count));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

std::wstring WideFromUTF8(std::string_view text)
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

std::wstring QuoteWindowsArg(std::wstring_view arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos)
    {
        return std::wstring(arg);
    }
    std::wstring out;
    out.push_back(L'"');
    for (auto it = arg.begin();; ++it)
    {
        std::size_t backslashes = 0U;
        while (it != arg.end() && *it == L'\\')
        {
            ++it;
            ++backslashes;
        }
        if (it == arg.end())
        {
            out.append(backslashes * 2U, L'\\');
            break;
        }
        if (*it == L'"')
        {
            out.append((backslashes * 2U) + 1U, L'\\');
            out.push_back(L'"');
        }
        else
        {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}
} // namespace

bool IsStderrTty()
{
    return false;
}

void RecordObservedThread() {}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
    return {};
}

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
    std::array<void*, detail::kMaxStack> raw{};
    const auto want = static_cast<USHORT>(std::min(out.size(), raw.size()));
    const USHORT got = CaptureStackBackTrace(0U, want, raw.data(), nullptr);
    for (USHORT i = 0; i < got; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return static_cast<std::size_t>(got);
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    detail::StoreCrashHandler(handler);
    SetUnhandledExceptionFilter(WindowsCrashFilter);
}

void UninstallCrashHandlers()
{
    detail::StoreCrashHandler(nullptr);
    SetUnhandledExceptionFilter(nullptr);
}

bool MakeDirectoryRaw(const char* path) noexcept
{
    return _mkdir(path) == 0;
}

int OpenWriteFileRaw(const char* path) noexcept
{
    return _open(path, _O_CREAT | _O_WRONLY | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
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
        const auto chunk = static_cast<unsigned>(
            std::min<std::size_t>(data.size() - offset, static_cast<std::size_t>(INT_MAX)));
        const int wrote = _write(fd, data.data() + offset, chunk);
        if (wrote <= 0)
        {
            break;
        }
        offset += static_cast<std::size_t>(wrote);
    }
}

void WriteStderrRaw(std::string_view text) noexcept
{
    constexpr int kStderrFd = 2;
    WriteTextRaw(kStderrFd, text);
}

void CloseFileRaw(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)_close(fd);
    }
}

std::filesystem::file_status LinkStatus(const std::filesystem::path& path, std::error_code& ec)
{
    // MinGW can report a directory link as its target. Reject junctions as well.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        ec.clear();
        return std::filesystem::file_status(std::filesystem::file_type::symlink);
    }
    return std::filesystem::symlink_status(path, ec);
}

bool IsExecutableFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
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
}

std::FILE* OpenPrivateWriteFilePlatform(const std::filesystem::path& file_path)
{
    return OpenFilePlatform(file_path, "wb");
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
    return _fseeki64(file, offset, SEEK_SET) == 0;
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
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
}

RawProcessCounters ReadProcessCountersPlatform() noexcept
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

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
    return localtime_s(&out, &seconds) == 0;
}

} // namespace core

namespace platform::memory
{

bool MapReadOnlyFile(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    out = {};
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

void UnmapReadOnlyFile(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
        UnmapViewOfFile(view.data);
        if (view.os_handle != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(view.os_handle));
        }
    }
    view = {};
}

} // namespace platform::memory

namespace core
{

std::string_view SharedLibraryExtension() noexcept
{
    return "dll";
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

void ConfigureCurrentThreadForPacing() noexcept {}

void ConfigureCurrentThreadForBackground() noexcept
{
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

namespace detail
{
unsigned long ProcessIDForNames() noexcept
{
    return static_cast<unsigned long>(GetCurrentProcessId());
}

void MarkExecutable(const std::filesystem::path& /*path*/) noexcept {}

bool WaitForParentExit(unsigned long pid) noexcept
{
    if (pid == 0U)
    {
        return true;
    }
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr)
    {
        return true;
    }
    constexpr DWORD kParentWaitMs = 60000U;
    const DWORD wait = WaitForSingleObject(process, kParentWaitMs);
    CloseHandle(process);
    if (wait != WAIT_OBJECT_0)
    {
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kHelperDelayMs));
    return true;
}

bool LaunchDetached(const std::filesystem::path& executable, const std::vector<std::string>& args,
                    bool helper, std::string* error_out)
{
    const std::wstring wide_exe = WideFromUTF8(executable.string());
    if (wide_exe.empty())
    {
        SetProcessError(error_out, std::format("could not encode \"{}\"", executable.string()));
        return false;
    }
    std::wstring command = QuoteWindowsArg(wide_exe);
    for (const std::string& arg : args)
    {
        command.push_back(L' ');
        command += QuoteWindowsArg(WideFromUTF8(arg));
    }
    std::vector<wchar_t> cmdline(command.begin(), command.end());
    cmdline.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const DWORD flags = helper ? (CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP)
                               : CREATE_NEW_PROCESS_GROUP;
    if (CreateProcessW(wide_exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE, flags, nullptr,
                       nullptr, &startup, &process) == 0)
    {
        SetProcessError(error_out,
                        std::format("could not start \"{}\": error {}", executable.string(),
                                    static_cast<unsigned long>(GetLastError())));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool LaunchHelperProcess(const std::filesystem::path& helper_exe,
                         const std::vector<std::string>& helper_args, std::string& error_out)
{
    return LaunchDetached(helper_exe, helper_args, true, &error_out);
}

void CleanupUpdateHelperDir(char** /*argv*/) noexcept {}

namespace
{
struct BcryptAlgProvider
{
    BCRYPT_ALG_HANDLE handle = nullptr;
    DWORD object_length = 0U;

    BcryptAlgProvider() noexcept
    {
        if (!BCRYPT_SUCCESS(
                BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0U)))
        {
            handle = nullptr;
            return;
        }
        ULONG cb_result = 0U;
        if (!BCRYPT_SUCCESS(BCryptGetProperty(handle, BCRYPT_OBJECT_LENGTH,
                                              reinterpret_cast<PUCHAR>(&object_length),
                                              sizeof(object_length), &cb_result, 0U)) ||
            cb_result != sizeof(object_length) || object_length == 0U)
        {
            (void)BCryptCloseAlgorithmProvider(handle, 0U);
            handle = nullptr;
            object_length = 0U;
        }
    }

    ~BcryptAlgProvider() noexcept
    {
        if (handle != nullptr)
        {
            (void)BCryptCloseAlgorithmProvider(handle, 0U);
        }
    }

    BcryptAlgProvider(const BcryptAlgProvider&) = delete;
    BcryptAlgProvider& operator=(const BcryptAlgProvider&) = delete;
    BcryptAlgProvider(BcryptAlgProvider&&) = delete;
    BcryptAlgProvider& operator=(BcryptAlgProvider&&) = delete;
};

[[nodiscard]] const BcryptAlgProvider& SharedBcryptProvider() noexcept
{
    static const BcryptAlgProvider kProvider;
    return kProvider;
}

struct Win32Sha256State
{
    // Declare hash_object before hash so BCryptDestroyHash runs before freeing the object buffer.
    std::unique_ptr<UCHAR[]> hash_object;
    BCRYPT_HASH_HANDLE hash = nullptr;

    ~Win32Sha256State() noexcept
    {
        if (hash != nullptr)
        {
            (void)BCryptDestroyHash(hash);
        }
    }

    Win32Sha256State() = default;
    Win32Sha256State(const Win32Sha256State&) = delete;
    Win32Sha256State& operator=(const Win32Sha256State&) = delete;
    Win32Sha256State(Win32Sha256State&&) = delete;
    Win32Sha256State& operator=(Win32Sha256State&&) = delete;
};
} // namespace

void* Sha256Win32Open() noexcept
{
    const BcryptAlgProvider& provider = SharedBcryptProvider();
    if (provider.handle == nullptr)
    {
        return nullptr;
    }
    std::unique_ptr<Win32Sha256State> state(new (std::nothrow) Win32Sha256State());
    if (!state)
    {
        return nullptr;
    }
    state->hash_object.reset(new (std::nothrow) UCHAR[provider.object_length]);
    if (!state->hash_object)
    {
        return nullptr;
    }
    if (!BCRYPT_SUCCESS(BCryptCreateHash(provider.handle, &state->hash, state->hash_object.get(),
                                         provider.object_length, nullptr, 0U, 0U)))
    {
        return nullptr;
    }
    return state.release();
}

bool Sha256Win32Update(void* raw_state, const std::uint8_t* data, std::size_t size) noexcept
{
    if (raw_state == nullptr || (size > 0U && data == nullptr))
    {
        return false;
    }
    auto* state = static_cast<Win32Sha256State*>(raw_state);
    constexpr std::size_t kMaxChunk = static_cast<std::size_t>(std::numeric_limits<ULONG>::max());
    const std::uint8_t* ptr = data;
    std::size_t remaining = size;
    while (remaining > 0U)
    {
        const auto chunk = static_cast<ULONG>(std::min(remaining, kMaxChunk));
        if (!BCRYPT_SUCCESS(BCryptHashData(
                state->hash, const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(ptr)), chunk, 0U)))
        {
            return false;
        }
        ptr += chunk;
        remaining -= chunk;
    }
    return true;
}

bool Sha256Win32Finish(void* raw_state, std::uint8_t* digest_out) noexcept
{
    if (raw_state == nullptr || digest_out == nullptr)
    {
        return false;
    }
    constexpr ULONG kSha256Bytes = 32U;
    auto* state = static_cast<Win32Sha256State*>(raw_state);
    return BCRYPT_SUCCESS(
        BCryptFinishHash(state->hash, reinterpret_cast<PUCHAR>(digest_out), kSha256Bytes, 0U));
}

void Sha256Win32Close(void* raw_state) noexcept
{
    delete static_cast<Win32Sha256State*>(raw_state);
}
} // namespace detail
} // namespace core
