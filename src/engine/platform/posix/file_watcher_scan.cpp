#include "engine/platform/os/file_watcher_os_internal.h"

#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace core::os::detail
{
namespace
{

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

} // namespace

bool DirectoryExistsOs(const std::filesystem::path& dir) noexcept
{
    struct stat st{};
    return ::stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

NativeScanResult ScanFileOs(const std::filesystem::path& path)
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
    std::string abs_dir = dir.string();
    std::string rel_prefix;
    CollectPosixDir(abs_dir, rel_prefix, extensions, recursive, true, on_dir, user, out.files);
    return out;
}

} // namespace core::os::detail
