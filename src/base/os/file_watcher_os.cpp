#include "base/os/file_watcher_os.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <dirent.h>
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
  #if defined(__linux__) && !defined(__ANDROID__)
    #include <sys/inotify.h>
  #elif defined(__APPLE__)
    #include <sys/event.h>
    #include <sys/resource.h>
    #include <sys/time.h>
  #endif
#endif

namespace core
{
namespace
{

[[nodiscard]] char AsciiLowerChar(char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    return ch;
}

[[nodiscard]] bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        if (AsciiLowerChar(a[i]) != b[i])
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string JoinRelativeKey(std::string_view prefix, std::string_view name)
{
    if (prefix.empty())
    {
        return std::string(name);
    }
    std::string key;
    key.reserve(prefix.size() + 1U + name.size());
    key.append(prefix);
    key.push_back('/');
    key.append(name);
    return key;
}

[[maybe_unused, nodiscard]] std::filesystem::path
WatchParentDir(const std::filesystem::path& file_path)
{
    const std::filesystem::path parent = file_path.parent_path();
    return parent.empty() ? std::filesystem::path(".") : parent;
}

[[maybe_unused, nodiscard]] std::string WatchTargetName(const std::filesystem::path& file_path)
{
    return file_path.filename().string();
}

using DirVisitFn = void (*)(const std::filesystem::path& abs_dir, bool is_root, void* user);

#if defined(_WIN32)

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

[[nodiscard]] bool DirectoryExists(const std::filesystem::path& dir) noexcept
{
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0U;
}

[[nodiscard]] NativeScanResult ScanFileOs(const std::filesystem::path& path)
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

void CollectWin32Dir(std::wstring& abs_dir, std::string& rel_prefix,
                     std::span<const std::string> extensions, bool recursive, bool is_root,
                     DirVisitFn on_dir, void* user, std::vector<RawFileSignature>& out)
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
            .rel_path = JoinRelativeKey(rel_prefix, name),
            .size = WinSizeToU64(fd.nFileSizeHigh, fd.nFileSizeLow),
            .mtime = FileTimeToU64(fd.ftLastWriteTime),
        });
    } while (FindNextFileW(find, &fd) != 0);
    FindClose(find);
}

[[nodiscard]] NativeScanResult ScanDirectoryOs(const std::filesystem::path& dir,
                                               std::span<const std::string> extensions,
                                               bool recursive, DirVisitFn on_dir = nullptr,
                                               void* user = nullptr)
{
    if (!DirectoryExists(dir))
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

#else

[[nodiscard]] std::uint64_t StatMtimeNs(const struct stat& st) noexcept
{
    constexpr std::uint64_t kNsPerSec = 1'000'000'000ULL;
  #if defined(__APPLE__)
    const auto sec = static_cast<std::uint64_t>(st.st_mtimespec.tv_sec);
    const auto nsec = static_cast<std::uint64_t>(st.st_mtimespec.tv_nsec);
  #else
    const auto sec = static_cast<std::uint64_t>(st.st_mtim.tv_sec);
    const auto nsec = static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
  #endif
    return (sec * kNsPerSec) + nsec;
}

[[nodiscard]] bool DirectoryExists(const std::filesystem::path& dir) noexcept
{
    struct stat st{};
    return ::stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

[[nodiscard]] NativeScanResult ScanFileOs(const std::filesystem::path& path)
{
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
    {
        return NativeScanResult{.files = {}, .missing = true};
    }
    NativeScanResult out;
    out.missing = false;
    out.files.push_back(RawFileSignature{
        .rel_path = path.generic_string(),
        .size = static_cast<std::uint64_t>(st.st_size),
        .mtime = StatMtimeNs(st),
    });
    return out;
}

void CollectPosixDir(std::string& abs_dir, std::string& rel_prefix,
                     std::span<const std::string> extensions, bool recursive, bool is_root,
                     DirVisitFn on_dir, void* user, std::vector<RawFileSignature>& out)
{
    DIR* stream = ::opendir(abs_dir.c_str());
    if (stream == nullptr)
    {
        return;
    }
    if (on_dir != nullptr)
    {
        on_dir(std::filesystem::path(abs_dir), is_root, user);
    }
    const int dfd = ::dirfd(stream);
    const std::size_t base_abs_len = abs_dir.size();
    const std::size_t base_rel_len = rel_prefix.size();
    while (const struct dirent* ent = ::readdir(stream))
    {
        const std::string_view name(ent->d_name);
        if (name == "." || name == "..")
        {
            continue;
        }
        const unsigned char dtype = ent->d_type;
        if (dtype == DT_DIR)
        {
            if (recursive)
            {
                if (!abs_dir.empty() && abs_dir.back() != '/')
                {
                    abs_dir.push_back('/');
                }
                abs_dir.append(name);
                if (!rel_prefix.empty())
                {
                    rel_prefix.push_back('/');
                }
                rel_prefix.append(name);
                CollectPosixDir(abs_dir, rel_prefix, extensions, true, false, on_dir, user, out);
                abs_dir.resize(base_abs_len);
                rel_prefix.resize(base_rel_len);
            }
            continue;
        }
        if (dtype == DT_REG)
        {
            if (!MatchesWatchExtensions(name, extensions))
            {
                continue;
            }
            struct stat st{};
            if (dfd >= 0 && ::fstatat(dfd, ent->d_name, &st, 0) == 0 && S_ISREG(st.st_mode))
            {
                out.push_back(RawFileSignature{
                    .rel_path = JoinRelativeKey(rel_prefix, name),
                    .size = static_cast<std::uint64_t>(st.st_size),
                    .mtime = StatMtimeNs(st),
                });
            }
            continue;
        }
        if (dtype == DT_UNKNOWN)
        {
            struct stat lst{};
            if (dfd < 0 || ::fstatat(dfd, ent->d_name, &lst, AT_SYMLINK_NOFOLLOW) != 0)
            {
                continue;
            }
            if (S_ISDIR(lst.st_mode))
            {
                if (recursive)
                {
                    if (!abs_dir.empty() && abs_dir.back() != '/')
                    {
                        abs_dir.push_back('/');
                    }
                    abs_dir.append(name);
                    if (!rel_prefix.empty())
                    {
                        rel_prefix.push_back('/');
                    }
                    rel_prefix.append(name);
                    CollectPosixDir(abs_dir, rel_prefix, extensions, true, false, on_dir, user,
                                    out);
                    abs_dir.resize(base_abs_len);
                    rel_prefix.resize(base_rel_len);
                }
                continue;
            }
            if (S_ISREG(lst.st_mode))
            {
                if (MatchesWatchExtensions(name, extensions))
                {
                    out.push_back(RawFileSignature{
                        .rel_path = JoinRelativeKey(rel_prefix, name),
                        .size = static_cast<std::uint64_t>(lst.st_size),
                        .mtime = StatMtimeNs(lst),
                    });
                }
                continue;
            }
            if (!S_ISLNK(lst.st_mode))
            {
                continue;
            }
        }
        if (dtype == DT_LNK || dtype == DT_UNKNOWN)
        {
            if (!MatchesWatchExtensions(name, extensions))
            {
                continue;
            }
            struct stat st{};
            if (dfd >= 0 && ::fstatat(dfd, ent->d_name, &st, 0) == 0 && S_ISREG(st.st_mode))
            {
                out.push_back(RawFileSignature{
                    .rel_path = JoinRelativeKey(rel_prefix, name),
                    .size = static_cast<std::uint64_t>(st.st_size),
                    .mtime = StatMtimeNs(st),
                });
            }
        }
    }
    ::closedir(stream);
}

[[nodiscard]] NativeScanResult ScanDirectoryOs(const std::filesystem::path& dir,
                                               std::span<const std::string> extensions,
                                               bool recursive, DirVisitFn on_dir = nullptr,
                                               void* user = nullptr)
{
    if (!DirectoryExists(dir))
    {
        return NativeScanResult{.files = {}, .missing = true};
    }
    NativeScanResult out;
    out.missing = false;
    std::string abs_dir = dir.string();
    std::string rel_prefix;
    CollectPosixDir(abs_dir, rel_prefix, extensions, recursive, true, on_dir, user, out.files);
    return out;
}

#endif

} // namespace

bool MatchesWatchExtensions(std::string_view name, std::span<const std::string> extensions) noexcept
{
    if (extensions.empty())
    {
        return true;
    }
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos)
    {
        return false;
    }
    const std::string_view ext = name.substr(dot);
    for (const std::string& candidate : extensions)
    {
        if (EqualsIgnoreCaseAscii(ext, candidate))
        {
            return true;
        }
    }
    return false;
}

#if defined(__linux__) && !defined(__ANDROID__)

struct NativeFileWatch::Impl
{
    static constexpr std::uint32_t kWatchMask = IN_CLOSE_WRITE | IN_MODIFY | IN_MOVED_TO |
                                                IN_MOVED_FROM | IN_CREATE | IN_DELETE | IN_ATTRIB |
                                                IN_DELETE_SELF | IN_MOVE_SELF;
    static constexpr std::size_t kEventBufSize = 4096U;

    int fd = -1;
    int root_wd = -1;
    std::string target_name;
    bool watched = false;
    bool fallback = false;

    ~Impl() { Close(); }

    void Close() noexcept
    {
        if (fd >= 0)
        {
            ::close(fd);
            fd = -1;
        }
        root_wd = -1;
        watched = false;
    }

    bool Init() noexcept
    {
        Close();
        if (fallback)
        {
            return false;
        }
        fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd < 0)
        {
            fallback = true;
            return false;
        }
        return true;
    }

    void AddWatchDir(const std::filesystem::path& abs_dir, bool is_root)
    {
        if (fd < 0 || fallback)
        {
            return;
        }
        const std::string path_str = abs_dir.string();
        const int wd = ::inotify_add_watch(fd, path_str.c_str(), kWatchMask);
        if (wd < 0)
        {
            if (errno == ENOSPC || errno == EMFILE)
            {
                Close();
                fallback = true;
            }
            return;
        }
        if (is_root)
        {
            root_wd = wd;
        }
        watched = true;
    }

    static void OnDirVisit(const std::filesystem::path& abs_dir, bool is_root, void* user)
    {
        static_cast<Impl*>(user)->AddWatchDir(abs_dir, is_root);
    }

    [[nodiscard]] NativeScanResult AttachFile(const std::filesystem::path& path)
    {
        target_name = WatchTargetName(path);
        const std::filesystem::path parent = WatchParentDir(path);
        if (DirectoryExists(parent) && Init())
        {
            AddWatchDir(parent, true);
        }
        else
        {
            Close();
        }
        return ScanFileOs(path);
    }

    [[nodiscard]] NativeScanResult AttachDir(const std::filesystem::path& dir,
                                             std::span<const std::string> extensions,
                                             bool recursive)
    {
        if (!DirectoryExists(dir))
        {
            Close();
            return NativeScanResult{.files = {}, .missing = true};
        }
        if (Init())
        {
            NativeScanResult res = ScanDirectoryOs(dir, extensions, recursive, &OnDirVisit, this);
            if (!watched)
            {
                Close();
            }
            return res;
        }
        return ScanDirectoryOs(dir, extensions, recursive);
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
        if (!watched || fd < 0)
        {
            const std::filesystem::path check_dir = is_directory ? path : WatchParentDir(path);
            if (DirectoryExists(check_dir))
            {
                needs_rewatch = true;
                return true;
            }
            return false;
        }

        bool dirty = false;
        alignas(struct inotify_event) std::array<char, kEventBufSize> buf{};
        for (;;)
        {
            const ssize_t count = ::read(fd, buf.data(), buf.size());
            if (count < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                {
                    break;
                }
                needs_rewatch = true;
                return true;
            }
            if (count == 0)
            {
                break;
            }
            const auto total = static_cast<std::size_t>(count);
            std::size_t offset = 0U;
            while (offset + sizeof(struct inotify_event) <= total)
            {
                struct inotify_event ev{};
                std::memcpy(&ev, buf.data() + offset, sizeof(ev));
                if (ev.len > total - offset - sizeof(struct inotify_event))
                {
                    needs_rewatch = true;
                    return true;
                }
                const std::size_t step = sizeof(struct inotify_event) + ev.len;
                const char* name_ptr = buf.data() + offset + sizeof(struct inotify_event);
                const std::string_view name =
                    ev.len > 0U ? std::string_view(name_ptr, ::strnlen(name_ptr, ev.len))
                                : std::string_view{};
                offset += step;

                if ((ev.mask & (IN_Q_OVERFLOW | IN_UNMOUNT)) != 0U)
                {
                    needs_rewatch = true;
                    return true;
                }
                if ((ev.mask & IN_IGNORED) != 0U)
                {
                    dirty = true;
                    if (ev.wd == root_wd)
                    {
                        root_wd = -1;
                        needs_rewatch = true;
                        return true;
                    }
                    continue;
                }
                if ((ev.mask & (IN_DELETE_SELF | IN_MOVE_SELF)) != 0U)
                {
                    dirty = true;
                    if (ev.wd == root_wd)
                    {
                        needs_rewatch = true;
                        return true;
                    }
                    continue;
                }
                if (is_directory)
                {
                    if ((ev.mask & IN_ISDIR) != 0U)
                    {
                        dirty = true;
                        if (recursive && (ev.mask & (IN_CREATE | IN_MOVED_TO)) != 0U)
                        {
                            needs_rewatch = true;
                            return true;
                        }
                    }
                    else if (!name.empty() && MatchesWatchExtensions(name, extensions))
                    {
                        dirty = true;
                    }
                }
                else if (!name.empty() && name == target_name)
                {
                    dirty = true;
                }
            }
        }
        return dirty;
    }
};

#elif defined(__APPLE__)

struct NativeFileWatch::Impl
{
    static constexpr std::uint32_t kVnodeNotes = NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB |
                                                 NOTE_RENAME | NOTE_DELETE | NOTE_LINK |
                                                 NOTE_REVOKE;
    static constexpr std::size_t kHardMaxFds = 128U;

    int kq = -1;
    std::vector<int> fds;
    std::size_t max_fds = kHardMaxFds;
    bool watched = false;
    bool fallback = false;

    ~Impl() { Close(); }

    void Close() noexcept
    {
        for (const int item_fd : fds)
        {
            ::close(item_fd);
        }
        fds.clear();
        if (kq >= 0)
        {
            ::close(kq);
            kq = -1;
        }
        watched = false;
    }

    bool Init() noexcept
    {
        Close();
        if (fallback)
        {
            return false;
        }
        struct rlimit rl{};
        if (::getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY)
        {
            const auto soft = static_cast<std::size_t>(rl.rlim_cur);
            max_fds = std::min(kHardMaxFds, soft > 64U ? soft / 4U : soft / 2U);
            if (max_fds == 0U)
            {
                fallback = true;
                return false;
            }
        }
        kq = ::kqueue();
        if (kq < 0)
        {
            fallback = true;
            return false;
        }
        (void)::fcntl(kq, F_SETFD, FD_CLOEXEC);
        return true;
    }

    void AddPathFd(const std::filesystem::path& path)
    {
        if (kq < 0 || fallback)
        {
            return;
        }
        if (fds.size() >= max_fds)
        {
            Close();
            fallback = true;
            return;
        }
        const int item_fd = ::open(path.c_str(), O_EVTONLY | O_CLOEXEC);
        if (item_fd < 0)
        {
            if (errno == EMFILE || errno == ENFILE)
            {
                Close();
                fallback = true;
            }
            return;
        }
        struct kevent change{};
        EV_SET(&change, static_cast<std::uintptr_t>(item_fd), EVFILT_VNODE, EV_ADD | EV_CLEAR,
               kVnodeNotes, 0, nullptr);
        if (::kevent(kq, &change, 1, nullptr, 0, nullptr) < 0)
        {
            ::close(item_fd);
            return;
        }
        fds.push_back(item_fd);
        watched = true;
    }

    static void OnDirVisit(const std::filesystem::path& abs_dir, bool /*is_root*/, void* user)
    {
        static_cast<Impl*>(user)->AddPathFd(abs_dir);
    }

    [[nodiscard]] NativeScanResult AttachFile(const std::filesystem::path& path)
    {
        const NativeScanResult res = ScanFileOs(path);
        const std::filesystem::path parent = WatchParentDir(path);
        if (DirectoryExists(parent) && Init())
        {
            AddPathFd(parent);
            if (!res.missing)
            {
                AddPathFd(path);
            }
        }
        else
        {
            Close();
        }
        return res;
    }

    [[nodiscard]] NativeScanResult AttachDir(const std::filesystem::path& dir,
                                             std::span<const std::string> extensions,
                                             bool recursive)
    {
        if (!DirectoryExists(dir))
        {
            Close();
            return NativeScanResult{.files = {}, .missing = true};
        }
        if (Init())
        {
            NativeScanResult res = ScanDirectoryOs(dir, extensions, recursive, &OnDirVisit, this);
            if (!watched)
            {
                Close();
            }
            return res;
        }
        return ScanDirectoryOs(dir, extensions, recursive);
    }

    [[nodiscard]] bool CheckDirty(const std::filesystem::path& path,
                                  std::span<const std::string> /*extensions*/, bool is_directory,
                                  bool /*recursive*/, bool& needs_rewatch)
    {
        needs_rewatch = false;
        if (fallback)
        {
            return true;
        }
        if (!watched || kq < 0)
        {
            const std::filesystem::path check_dir = is_directory ? path : WatchParentDir(path);
            if (DirectoryExists(check_dir))
            {
                needs_rewatch = true;
                return true;
            }
            return false;
        }
        std::array<struct kevent, 32> events{};
        struct timespec timeout{};
        const int count =
            ::kevent(kq, nullptr, 0, events.data(), static_cast<int>(events.size()), &timeout);
        if (count < 0)
        {
            if (errno == EINTR)
            {
                return false;
            }
            needs_rewatch = true;
            return true;
        }
        if (count > 0)
        {
            needs_rewatch = true;
            return true;
        }
        return false;
    }
};

#elif defined(_WIN32)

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
        target_name = WatchTargetName(path);
        const std::filesystem::path parent = WatchParentDir(path);
        if (DirectoryExists(parent))
        {
            (void)OpenWatchDir(parent, false);
        }
        else
        {
            Close();
        }
        return ScanFileOs(path);
    }

    [[nodiscard]] NativeScanResult AttachDir(const std::filesystem::path& dir,
                                             std::span<const std::string> extensions,
                                             bool recursive)
    {
        if (!DirectoryExists(dir))
        {
            Close();
            return NativeScanResult{.files = {}, .missing = true};
        }
        (void)OpenWatchDir(dir, recursive);
        return ScanDirectoryOs(dir, extensions, recursive);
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
            const std::filesystem::path check_dir = is_directory ? path : WatchParentDir(path);
            if (DirectoryExists(check_dir))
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

#else

struct NativeFileWatch::Impl
{
    [[nodiscard]] static NativeScanResult AttachFile(const std::filesystem::path& path)
    {
        return ScanFileOs(path);
    }

    [[nodiscard]] static NativeScanResult AttachDir(const std::filesystem::path& dir,
                                                    std::span<const std::string> extensions,
                                                    bool recursive)
    {
        return ScanDirectoryOs(dir, extensions, recursive);
    }

    [[nodiscard]] static bool CheckDirty(const std::filesystem::path& /*path*/,
                                         std::span<const std::string> /*extensions*/,
                                         bool /*is_directory*/, bool /*recursive*/,
                                         bool& needs_rewatch) noexcept
    {
        needs_rewatch = false;
        return true;
    }
};

#endif

NativeFileWatch::~NativeFileWatch()
{
    delete m_impl;
}

NativeFileWatch::NativeFileWatch(NativeFileWatch&& other) noexcept
    : m_impl(std::exchange(other.m_impl, nullptr))
{
}

NativeFileWatch& NativeFileWatch::operator=(NativeFileWatch&& other) noexcept
{
    if (this != &other)
    {
        delete m_impl;
        m_impl = std::exchange(other.m_impl, nullptr);
    }
    return *this;
}

NativeScanResult NativeFileWatch::AttachAndScanFile(const std::filesystem::path& path)
{
    if (m_impl == nullptr)
    {
        m_impl = new Impl();
    }
    return m_impl->AttachFile(path);
}

NativeScanResult NativeFileWatch::AttachAndScanDirectory(const std::filesystem::path& dir,
                                                         std::span<const std::string> extensions,
                                                         bool recursive)
{
    if (m_impl == nullptr)
    {
        m_impl = new Impl();
    }
    return m_impl->AttachDir(dir, extensions, recursive);
}

NativeScanResult NativeFileWatch::ScanFile(const std::filesystem::path& path) const
{
    return ScanFileOs(path);
}

NativeScanResult NativeFileWatch::ScanDirectory(const std::filesystem::path& dir,
                                                std::span<const std::string> extensions,
                                                bool recursive) const
{
    return ScanDirectoryOs(dir, extensions, recursive);
}

bool NativeFileWatch::CheckDirty(const std::filesystem::path& path,
                                 std::span<const std::string> extensions, bool is_directory,
                                 bool recursive, bool& needs_rewatch)
{
    if (m_impl == nullptr)
    {
        needs_rewatch = true;
        return true;
    }
    return m_impl->CheckDirty(path, extensions, is_directory, recursive, needs_rewatch);
}

} // namespace core
