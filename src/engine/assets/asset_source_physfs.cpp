#include "base/memory/string_map.h"
#include "engine/assets/asset_source_backend.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <physfs.h>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::detail
{
namespace
{
std::string LastPhysFsError()
{
    const PHYSFS_ErrorCode code = PHYSFS_getLastErrorCode();
    const char* msg = PHYSFS_getErrorByCode(code);
    return msg != nullptr ? std::string(msg) : std::string("unknown PhysFS error");
}

struct PhysFsRuntime
{
    std::mutex mutex;
    bool initialized = false;
    std::uint64_t next_instance_id = 1U;
    core::memory::StringMap<std::size_t> mount_refcounts;
    AndroidInitContext android_ctx{};

    bool EnsureInitializedLocked(std::string* error_out)
    {
        if (initialized)
        {
            return true;
        }
#ifdef __ANDROID__
        PHYSFS_AndroidInit android_init{};
        const char* init_arg = nullptr;
        if (android_ctx.jni_env != nullptr && android_ctx.activity != nullptr)
        {
            android_init.jnienv = android_ctx.jni_env;
            android_init.context = android_ctx.activity;
            init_arg = reinterpret_cast<const char*>(&android_init);
        }
        if (PHYSFS_isInit() == 0 && PHYSFS_init(init_arg) == 0)
#else
        if (PHYSFS_isInit() == 0 && PHYSFS_init(nullptr) == 0)
#endif
        {
            if (error_out != nullptr)
            {
                *error_out = "PhysFS initialization failed: " + LastPhysFsError();
            }
            return false;
        }
        PHYSFS_permitSymbolicLinks(0);
        initialized = true;
        return true;
    }
};

PhysFsRuntime& Runtime()
{
    static PhysFsRuntime s_runtime;
    return s_runtime;
}

struct PhysFsFileCloser
{
    void operator()(PHYSFS_File* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)PHYSFS_close(file);
        }
    }
};

using UniquePhysFsFile = std::unique_ptr<PHYSFS_File, PhysFsFileCloser>;

struct PhysFsListCloser
{
    void operator()(char** list) const noexcept
    {
        if (list != nullptr)
        {
            PHYSFS_freeList(static_cast<void*>(list));
        }
    }
};

using UniquePhysFsList = std::unique_ptr<char*, PhysFsListCloser>;

std::optional<std::vector<std::uint8_t>>
ReadBoundedPhysFs(PHYSFS_File* handle, PHYSFS_sint64 hinted_size, std::uint64_t effective_limit)
{
    std::vector<std::uint8_t> result;
    if (hinted_size > 0)
    {
        result.reserve(static_cast<std::size_t>(hinted_size));
    }
    std::array<std::uint8_t, kReadChunkBytes> chunk{};
    for (;;)
    {
        const PHYSFS_sint64 got = PHYSFS_readBytes(handle, chunk.data(), chunk.size());
        if (got < 0)
        {
            return std::nullopt;
        }
        if (got == 0)
        {
            return result;
        }
        const auto count = static_cast<std::size_t>(got);
        if (count > effective_limit - result.size())
        {
            // Decompressed payload exceeded the configured byte bound (zip-bomb guard).
            return std::nullopt;
        }
        result.insert(result.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
}
} // namespace

struct BackendState
{
    std::string mount_root;
    std::vector<std::string> mounted_paths;

    BackendState()
    {
        const std::scoped_lock lock(Runtime().mutex);
        const std::uint64_t id = Runtime().next_instance_id++;
        mount_root = std::format("/vfs_{}", id);
    }

    [[nodiscard]] std::string FullVFSPath(std::string_view normalized) const
    {
        if (normalized.empty())
        {
            return mount_root;
        }
        return mount_root + "/" + std::string(normalized);
    }
};

void BackendDeleter::operator()(BackendState* state) const noexcept
{
    delete state;
}

BackendPtr Create()
{
    return BackendPtr(std::make_unique<BackendState>().release());
}

void SetAndroidInitContext(AndroidInitContext context) noexcept
{
    const std::scoped_lock lock(Runtime().mutex);
    Runtime().android_ctx = context;
}

void UnmountAll(BackendState& state)
{
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        state.mounted_paths.clear();
        return;
    }
    auto& refcounts = Runtime().mount_refcounts;
    for (const std::string& path : state.mounted_paths)
    {
        if (const auto it = refcounts.find(path); it != refcounts.end())
        {
            if (--it->second == 0U)
            {
                refcounts.erase(it);
                (void)PHYSFS_unmount(path.c_str());
            }
        }
        else
        {
            (void)PHYSFS_unmount(path.c_str());
        }
    }
    state.mounted_paths.clear();
}

bool Mount(BackendState& state, const AssetLimits& limits, const std::filesystem::path& path,
           MountPriority priority, std::string* error_out)
{
    const auto utf8 = ResolveMountUTF8(path, error_out);
    if (!utf8)
    {
        return false;
    }
    const std::scoped_lock lock(Runtime().mutex);
    if (state.mounted_paths.size() >= limits.max_mounts)
    {
        SetError(error_out, "mount limit exceeded");
        return false;
    }
    if (!Runtime().EnsureInitializedLocked(error_out))
    {
        return false;
    }
    const int append_flag = priority == MountPriority::Append ? 1 : 0;
    if (PHYSFS_mount(utf8->c_str(), state.mount_root.c_str(), append_flag) == 0)
    {
        SetError(error_out,
                 std::format(R"(PhysFS failed to mount "{}": {})", *utf8, LastPhysFsError()));
        return false;
    }
    ++Runtime().mount_refcounts[*utf8];
    state.mounted_paths.push_back(*utf8);
    return true;
}

std::size_t MountCount(const BackendState& state) noexcept
{
    const std::scoped_lock lock(Runtime().mutex);
    return state.mounted_paths.size();
}

bool Exists(const BackendState& state, std::string_view normalized)
{
    const std::string vfs_path = state.FullVFSPath(normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return false;
    }
    PHYSFS_Stat stat{};
    return PHYSFS_stat(vfs_path.c_str(), &stat) != 0 && stat.filetype == PHYSFS_FILETYPE_REGULAR;
}

std::optional<std::uint64_t> FileSize(const BackendState& state, std::string_view normalized)
{
    const std::string vfs_path = state.FullVFSPath(normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        stat.filesize < 0)
    {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(stat.filesize);
}

std::optional<std::vector<std::uint8_t>>
ReadEntry(const BackendState& state, std::string_view normalized, std::uint64_t effective_limit)
{
    const std::string vfs_path = state.FullVFSPath(normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        std::cmp_greater(stat.filesize, effective_limit))
    {
        return std::nullopt;
    }
    const UniquePhysFsFile handle(PHYSFS_openRead(vfs_path.c_str()));
    if (!handle)
    {
        return std::nullopt;
    }
    return ReadBoundedPhysFs(handle.get(), stat.filesize, effective_limit);
}

std::optional<std::size_t> ReadAt(const BackendState& state, const AssetLimits& limits,
                                  std::string_view normalized, std::uint64_t offset,
                                  std::span<std::uint8_t> out)
{
    const std::string vfs_path = state.FullVFSPath(normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }
    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        stat.filesize < 0 || std::cmp_greater(stat.filesize, limits.max_file_size) ||
        std::cmp_greater(offset, stat.filesize))
    {
        return std::nullopt;
    }
    if (out.empty())
    {
        return 0U;
    }
    const UniquePhysFsFile handle(PHYSFS_openRead(vfs_path.c_str()));
    if (!handle || PHYSFS_seek(handle.get(), offset) == 0)
    {
        return std::nullopt;
    }
    const std::size_t to_read = std::min<std::size_t>(
        out.size(), static_cast<std::size_t>(static_cast<std::uint64_t>(stat.filesize) - offset));
    const PHYSFS_sint64 got = PHYSFS_readBytes(handle.get(), out.data(), to_read);
    return got < 0 ? std::nullopt : std::optional<std::size_t>(static_cast<std::size_t>(got));
}

std::vector<std::string> Enumerate(const BackendState& state, std::string_view normalized_dir)
{
    const std::string dir_path =
        normalized_dir.empty() ? state.mount_root : state.FullVFSPath(normalized_dir);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return {};
    }
    const UniquePhysFsList list(PHYSFS_enumerateFiles(dir_path.c_str()));
    if (!list)
    {
        return {};
    }
    std::vector<std::string> entries;
    for (char** item = list.get(); *item != nullptr; ++item)
    {
        entries.emplace_back(*item);
    }
    std::ranges::sort(entries);
    return entries;
}
} // namespace runtime::detail
