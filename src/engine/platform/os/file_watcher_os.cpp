#include "engine/platform/os/file_watcher_os.h"

#include "engine/platform/os/file_watcher_os_internal.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace core::os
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

} // namespace

namespace detail
{

std::string JoinRelativeKey(std::string_view prefix, std::string_view name)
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

std::filesystem::path WatchParentDir(const std::filesystem::path& file_path)
{
    const std::filesystem::path parent = file_path.parent_path();
    return parent.empty() ? std::filesystem::path(".") : parent;
}

std::string WatchTargetName(const std::filesystem::path& file_path)
{
    return file_path.filename().string();
}

} // namespace detail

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

NativeScanResult NativeFileWatch::ScanFile(const std::filesystem::path& path) const
{
    return detail::ScanFileOs(path);
}

NativeScanResult NativeFileWatch::ScanDirectory(const std::filesystem::path& dir,
                                                std::span<const std::string> extensions,
                                                bool recursive) const
{
    return detail::ScanDirectoryOs(dir, extensions, recursive);
}

} // namespace core::os
