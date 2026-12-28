#include "engine/platform/os/file_watcher_os.h"
#include "engine/platform/os/file_watcher_os_internal.h"

#include <filesystem>
#include <span>
#include <string>

namespace core::os
{

struct NativeFileWatch::Impl
{
    [[nodiscard]] static NativeScanResult AttachFile(const std::filesystem::path& path)
    {
        return detail::ScanFileOs(path);
    }

    [[nodiscard]] static NativeScanResult AttachDir(const std::filesystem::path& dir,
                                                    std::span<const std::string> extensions,
                                                    bool recursive)
    {
        return detail::ScanDirectoryOs(dir, extensions, recursive);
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
