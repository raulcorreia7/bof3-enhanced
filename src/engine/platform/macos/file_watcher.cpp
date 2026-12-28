#include "engine/platform/os/file_watcher_os.h"
#include "engine/platform/os/file_watcher_os_internal.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <span>
#include <string>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

namespace core::os
{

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
        const NativeScanResult res = detail::ScanFileOs(path);
        const std::filesystem::path parent = detail::WatchParentDir(path);
        if (detail::DirectoryExistsOs(parent) && Init())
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
            const std::filesystem::path check_dir =
                is_directory ? path : detail::WatchParentDir(path);
            if (detail::DirectoryExistsOs(check_dir))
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
