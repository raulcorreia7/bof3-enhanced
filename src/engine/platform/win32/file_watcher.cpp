#include "engine/platform/os/file_watcher_os.h"
#include "engine/platform/os/file_watcher_os_internal.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
  #define NOMINMAX
#endif
#include <windows.h>

namespace core::os
{
namespace
{

[[nodiscard]] std::string WideToUtf8(std::wstring_view wide)
{
    if (wide.empty())
    {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
    {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    (void)WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(),
                              needed, nullptr, nullptr);
    return out;
}

[[nodiscard]] std::uint64_t FileTimeToU64(const FILETIME& ft) noexcept
{
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32U) |
           static_cast<std::uint64_t>(ft.dwLowDateTime);
}

[[nodiscard]] std::uint64_t WinSizeToU64(DWORD high, DWORD low) noexcept
{
    return (static_cast<std::uint64_t>(high) << 32U) | static_cast<std::uint64_t>(low);
}

void CollectWin32Dir(std::wstring& abs_dir, std::string& rel_prefix,
                     std::span<const std::string> extensions, bool recursive, bool is_root,
                     detail::DirVisitFn on_dir, void* user, std::vector<RawFileSignature>& out)
{
    if (on_dir != nullptr)
    {
        on_dir(std::filesystem::path(abs_dir), is_root, user);
    }
    const std::size_t base_abs_len = abs_dir.size();
    const std::size_t base_rel_len = rel_prefix.size();
    std::wstring pattern = abs_dir;
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/')
    {
        pattern.push_back(L'\\');
    }
    pattern.push_back(L'*');

    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE)
    {
        return;
    }
    do
    {
        const std::wstring_view wname(fd.cFileName);
        if (wname == L"." || wname == L"..")
        {
            continue;
        }
        const std::string name = WideToUtf8(wname);
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U)
        {
            if (recursive && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0U)
            {
                if (!abs_dir.empty() && abs_dir.back() != L'\\' && abs_dir.back() != L'/')
                {
                    abs_dir.push_back(L'\\');
                }
                abs_dir.append(wname);
                if (!rel_prefix.empty())
                {
                    rel_prefix.push_back('/');
                }
                rel_prefix.append(name);
                CollectWin32Dir(abs_dir, rel_prefix, extensions, true, false, on_dir, user, out);
                abs_dir.resize(base_abs_len);
                rel_prefix.resize(base_rel_len);
            }
            continue;
        }
        if (!MatchesWatchExtensions(name, extensions))
        {
            continue;
        }
        out.push_back(RawFileSignature{
            .rel_path = detail::JoinRelativeKey(rel_prefix, name),
            .size = WinSizeToU64(fd.nFileSizeHigh, fd.nFileSizeLow),
            .mtime = FileTimeToU64(fd.ftLastWriteTime),
        });
    } while (FindNextFileW(find, &fd) != 0);
    FindClose(find);
}

} // namespace

namespace detail
{

bool DirectoryExistsOs(const std::filesystem::path& dir) noexcept
{
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0U;
}

NativeScanResult ScanFileOs(const std::filesystem::path& path)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) == 0 ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0U)
    {
        return NativeScanResult{.files = {}, .missing = true};
    }
    NativeScanResult out;
    out.missing = false;
    out.files.push_back(RawFileSignature{
        .rel_path = path.generic_string(),
        .size = WinSizeToU64(data.nFileSizeHigh, data.nFileSizeLow),
        .mtime = FileTimeToU64(data.ftLastWriteTime),
    });
    return out;
}

NativeScanResult ScanDirectoryOs(const std::filesystem::path& dir,
                                 std::span<const std::string> extensions, bool recursive,
                                 DirVisitFn on_dir, void* user)
{
    if (!DirectoryExistsOs(dir))
    {
        return NativeScanResult{.files = {}, .missing = true};
    }
    NativeScanResult out;
    out.missing = false;
    std::wstring abs_dir = dir.wstring();
    std::string rel_prefix;
    CollectWin32Dir(abs_dir, rel_prefix, extensions, recursive, true, on_dir, user, out.files);
    return out;
}

} // namespace detail

struct NativeFileWatch::Impl
{
    static constexpr DWORD kNotifyFilter = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE |
                                           FILE_NOTIFY_CHANGE_FILE_NAME |
                                           FILE_NOTIFY_CHANGE_DIR_NAME;
    static constexpr std::size_t kBufferBytes = 16384U;
    static constexpr int kMaxDrainReads = 16;

    HANDLE dir_handle = INVALID_HANDLE_VALUE;
    HANDLE event_handle = nullptr;
    OVERLAPPED overlapped{};
    std::vector<std::uint8_t> buffer;
    std::string target_name;
    bool pending_io = false;
    bool watched = false;
    bool fallback = false;

    ~Impl() { Close(); }

    void Close() noexcept
    {
        if (pending_io && dir_handle != INVALID_HANDLE_VALUE)
        {
            const BOOL canceled = CancelIoEx(dir_handle, &overlapped);
            DWORD bytes = 0;
            (void)GetOverlappedResult(dir_handle, &overlapped, &bytes,
                                      canceled != 0 ? TRUE : FALSE);
            pending_io = false;
        }
        if (event_handle != nullptr)
        {
            CloseHandle(event_handle);
            event_handle = nullptr;
        }
        if (dir_handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(dir_handle);
            dir_handle = INVALID_HANDLE_VALUE;
        }
        watched = false;
    }

    bool IssueRead(bool recursive) noexcept
    {
        if (dir_handle == INVALID_HANDLE_VALUE || event_handle == nullptr)
        {
            return false;
        }
        ResetEvent(event_handle);
        overlapped = {};
        overlapped.hEvent = event_handle;
        const BOOL ok = ReadDirectoryChangesW(
            dir_handle, buffer.data(), static_cast<DWORD>(buffer.size()), recursive ? TRUE : FALSE,
            kNotifyFilter, nullptr, &overlapped, nullptr);
        if (ok != 0 || GetLastError() == ERROR_IO_PENDING)
        {
            pending_io = true;
            return true;
        }
        pending_io = false;
        return false;
    }

    bool OpenWatchDir(const std::filesystem::path& dir, bool recursive)
    {
        Close();
        if (fallback)
        {
            return false;
        }
        dir_handle =
            CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir_handle == INVALID_HANDLE_VALUE)
        {
            fallback = true;
            return false;
        }
        event_handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (event_handle == nullptr)
        {
            Close();
            fallback = true;
            return false;
        }
        buffer.resize(kBufferBytes);
        if (!IssueRead(recursive))
        {
            Close();
            fallback = true;
            return false;
        }
        watched = true;
        return true;
    }

    [[nodiscard]] NativeScanResult AttachFile(const std::filesystem::path& path)
    {
        target_name = detail::WatchTargetName(path);
        const std::filesystem::path parent = detail::WatchParentDir(path);
        if (detail::DirectoryExistsOs(parent))
        {
            (void)OpenWatchDir(parent, false);
        }
        else
        {
            Close();
        }
        return detail::ScanFileOs(path);
    }

    [[nodiscard]] NativeScanResult AttachDir(const std::filesystem::path& dir,
                                             std::span<const std::string> extensions,
                                             bool recursive)
    {
        if (!detail::DirectoryExistsOs(dir))
        {
            Close();
            return NativeScanResult{.files = {}, .missing = true};
        }
        (void)OpenWatchDir(dir, recursive);
        return detail::ScanDirectoryOs(dir, extensions, recursive);
    }

    [[nodiscard]] bool MatchBuffer(DWORD bytes, std::span<const std::string> extensions,
                                   bool is_directory) const
    {
        if (bytes == 0U)
        {
            return true;
        }
        std::size_t offset = 0U;
        const auto total = static_cast<std::size_t>(bytes);
        while (offset + sizeof(FILE_NOTIFY_INFORMATION) <= total)
        {
            FILE_NOTIFY_INFORMATION info{};
            std::memcpy(&info, buffer.data() + offset, sizeof(info));
            const auto name_bytes = static_cast<std::size_t>(info.FileNameLength);
            const std::size_t name_off = offset + offsetof(FILE_NOTIFY_INFORMATION, FileName);
            if ((name_bytes % sizeof(wchar_t)) != 0U || name_off > total ||
                name_bytes > total - name_off)
            {
                return true;
            }
            const auto* wchars = reinterpret_cast<const wchar_t*>(buffer.data() + name_off);
            const std::wstring_view wname(wchars, name_bytes / sizeof(wchar_t));
            const std::string utf8 = WideToUtf8(wname);
            const std::size_t sep = utf8.find_last_of("\\/");
            const std::string_view base = sep == std::string::npos
                                              ? std::string_view(utf8)
                                              : std::string_view(utf8).substr(sep + 1U);
            if (is_directory)
            {
                if (info.Action == FILE_ACTION_ADDED || info.Action == FILE_ACTION_REMOVED ||
                    info.Action == FILE_ACTION_RENAMED_OLD_NAME ||
                    info.Action == FILE_ACTION_RENAMED_NEW_NAME ||
                    MatchesWatchExtensions(base, extensions))
                {
                    return true;
                }
            }
            else if (base == target_name)
            {
                return true;
            }
            if (info.NextEntryOffset == 0U)
            {
                break;
            }
            const auto next_off = static_cast<std::size_t>(info.NextEntryOffset);
            if (next_off > total - offset)
            {
                return true;
            }
            offset += next_off;
        }
        return false;
    }

    [[nodiscard]] bool CheckDirty(const std::filesystem::path& path,
                                  std::span<const std::string> extensions, bool is_directory,
                                  bool recursive, bool& needs_rewatch)
    {
        needs_rewatch = false;
        if (fallback)
        {
            return true;
        }
        if (!watched || !pending_io || dir_handle == INVALID_HANDLE_VALUE)
        {
            const std::filesystem::path check_dir =
                is_directory ? path : detail::WatchParentDir(path);
            if (detail::DirectoryExistsOs(check_dir))
            {
                needs_rewatch = true;
                return true;
            }
            return false;
        }
        bool dirty = false;
        for (int i = 0; i < kMaxDrainReads; ++i)
        {
            DWORD bytes = 0;
            const BOOL ok = GetOverlappedResult(dir_handle, &overlapped, &bytes, FALSE);
            if (ok == 0)
            {
                if (GetLastError() == ERROR_IO_INCOMPLETE)
                {
                    break;
                }
                Close();
                needs_rewatch = true;
                return true;
            }
            pending_io = false;
            if (MatchBuffer(bytes, extensions, is_directory))
            {
                dirty = true;
            }
            if (!IssueRead(is_directory && recursive))
            {
                Close();
                needs_rewatch = true;
                return true;
            }
        }
        return dirty;
    }
};

void NativeFileWatch::ImplDeleter::operator()(Impl* ptr) const noexcept
{
    delete ptr;
}

NativeScanResult NativeFileWatch::AttachAndScanFile(const std::filesystem::path& path)
{
    if (!m_impl)
    {
        m_impl.reset(new Impl());
    }
    return m_impl->AttachFile(path);
}

NativeScanResult NativeFileWatch::AttachAndScanDirectory(const std::filesystem::path& dir,
                                                         std::span<const std::string> extensions,
                                                         bool recursive)
{
    if (!m_impl)
    {
        m_impl.reset(new Impl());
    }
    return m_impl->AttachDir(dir, extensions, recursive);
}

bool NativeFileWatch::CheckDirty(const std::filesystem::path& path,
                                 std::span<const std::string> extensions, bool is_directory,
                                 bool recursive, bool& needs_rewatch)
{
    if (!m_impl)
    {
        needs_rewatch = true;
        return true;
    }
    return m_impl->CheckDirty(path, extensions, is_directory, recursive, needs_rewatch);
}

} // namespace core::os
