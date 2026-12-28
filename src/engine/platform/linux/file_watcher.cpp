#include "engine/platform/os/file_watcher_os.h"
#include "engine/platform/os/file_watcher_os_internal.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <unistd.h>

namespace core::os
{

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
        target_name = detail::WatchTargetName(path);
        const std::filesystem::path parent = detail::WatchParentDir(path);
        if (detail::DirectoryExistsOs(parent) && Init())
        {
            AddWatchDir(parent, true);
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
        if (Init())
        {
            NativeScanResult res =
                detail::ScanDirectoryOs(dir, extensions, recursive, &OnDirVisit, this);
            if (!watched)
            {
                Close();
            }
            return res;
        }
        return detail::ScanDirectoryOs(dir, extensions, recursive);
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
