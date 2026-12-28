#include "engine/assets/asset_source_backend.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/endian.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef ENHANCED_PK4
  #include <zip.h>
#endif

namespace runtime::detail
{
namespace
{
struct FallbackEntry
{
    std::uint64_t size = 0U;
    std::uint64_t data_offset = 0U;
    std::uint64_t zip_index = 0U;
};

#ifdef ENHANCED_PK4
struct LibzipCloser
{
    void operator()(zip_t* archive) const noexcept
    {
        if (archive != nullptr)
        {
            (void)zip_close(archive);
        }
    }
};

using UniqueZipArchive = std::unique_ptr<zip_t, LibzipCloser>;

struct LibzipFileCloser
{
    void operator()(zip_file_t* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)zip_fclose(file);
        }
    }
};

using UniqueZipFile = std::unique_ptr<zip_file_t, LibzipFileCloser>;
#endif

struct FallbackMount
{
    enum class Kind : std::uint8_t
    {
        Directory,
        Zip,
    };

    Kind kind = Kind::Directory;
    std::filesystem::path root;
#ifdef ENHANCED_PK4
    UniqueZipArchive zip_handle;
#endif
    std::map<std::string, FallbackEntry, std::less<>> entries;
};

std::optional<std::filesystem::path> ResolveNoSymlinkChild(const std::filesystem::path& root,
                                                           std::string_view normalized)
{
    std::filesystem::path cur = root;
    std::string_view rem = normalized;
    std::error_code ec;
    while (!rem.empty())
    {
        const std::size_t slash = rem.find('/');
        const std::string_view part = slash == std::string_view::npos ? rem : rem.substr(0U, slash);
        cur /= part;
        const auto st = core::os::LinkStatus(cur, ec);
        if (ec || std::filesystem::is_symlink(st))
        {
            return std::nullopt;
        }
        if (slash == std::string_view::npos)
        {
            break;
        }
        rem.remove_prefix(slash + 1U);
    }
    return cur;
}

#ifndef ENHANCED_PK4
constexpr std::uint32_t kZipLocalSig = 0x04034B50U;
constexpr std::uint32_t kZipCentralSig = 0x02014B50U;
constexpr std::uint32_t kZipEocdSig = 0x06054B50U;
constexpr std::size_t kZipEocdMinSize = 22U;
constexpr std::size_t kZipMaxTailRead = 65557U;
constexpr std::size_t kZipCentralFixedSize = 46U;
constexpr std::size_t kZipLocalFixedSize = 30U;

struct ZipEocd
{
    std::uint16_t count = 0U;
    std::uint32_t cd_size = 0U;
    std::uint32_t cd_off = 0U;
};

std::optional<ZipEocd> ReadZipEocd(std::FILE* file, std::uint64_t file_size)
{
    const auto tail_len =
        static_cast<std::size_t>(std::min<std::uint64_t>(file_size, kZipMaxTailRead));
    if (!core::fs::SeekFile(file, static_cast<std::int64_t>(file_size - tail_len)))
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> tail(tail_len);
    if (std::fread(tail.data(), 1U, tail_len, file) != tail_len)
    {
        return std::nullopt;
    }
    constexpr std::size_t kEocdCountOff = 10U;
    constexpr std::size_t kEocdCdSizeOff = 12U;
    constexpr std::size_t kEocdCdOff = 16U;
    for (std::size_t pos = tail_len - kZipEocdMinSize + 1U; pos-- > 0U;)
    {
        if (core::endian::ReadLe32(tail.data() + pos) == kZipEocdSig)
        {
            const ZipEocd eocd{
                .count = core::endian::ReadLe16(tail.data() + pos + kEocdCountOff),
                .cd_size = core::endian::ReadLe32(tail.data() + pos + kEocdCdSizeOff),
                .cd_off = core::endian::ReadLe32(tail.data() + pos + kEocdCdOff),
            };
            if (static_cast<std::uint64_t>(eocd.cd_off) + eocd.cd_size <= file_size)
            {
                return eocd;
            }
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<std::uint64_t> ResolveLocalDataOffset(std::FILE* file, std::uint64_t file_size,
                                                    std::uint32_t local_off,
                                                    std::uint32_t uncomp_size)
{
    if (static_cast<std::uint64_t>(local_off) + kZipLocalFixedSize > file_size ||
        !core::fs::SeekFile(file, static_cast<std::int64_t>(local_off)))
    {
        return std::nullopt;
    }
    std::array<std::uint8_t, kZipLocalFixedSize> lh{};
    if (std::fread(lh.data(), 1U, lh.size(), file) != lh.size() ||
        core::endian::ReadLe32(lh.data()) != kZipLocalSig)
    {
        return std::nullopt;
    }
    constexpr std::size_t kLhNameOff = 26U;
    constexpr std::size_t kLhExtraOff = 28U;
    const std::uint64_t data_off = static_cast<std::uint64_t>(local_off) + kZipLocalFixedSize +
                                   core::endian::ReadLe16(lh.data() + kLhNameOff) +
                                   core::endian::ReadLe16(lh.data() + kLhExtraOff);
    if (data_off + uncomp_size > file_size)
    {
        return std::nullopt;
    }
    return data_off;
}

bool ParseCentralRecord(std::FILE* file, std::uint64_t file_size, std::span<const std::uint8_t> cd,
                        std::size_t& cur,
                        std::map<std::string, FallbackEntry, std::less<>>& entries_out)
{
    if (cur + kZipCentralFixedSize > cd.size() ||
        core::endian::ReadLe32(cd.data() + cur) != kZipCentralSig)
    {
        return false;
    }
    constexpr std::size_t kMethodOff = 10U;
    constexpr std::size_t kUncompOff = 24U;
    constexpr std::size_t kNameLenOff = 28U;
    constexpr std::size_t kExtraLenOff = 30U;
    constexpr std::size_t kCommentLenOff = 32U;
    constexpr std::size_t kLocalOff = 42U;
    const std::uint16_t method = core::endian::ReadLe16(cd.data() + cur + kMethodOff);
    const std::uint32_t uncomp_size = core::endian::ReadLe32(cd.data() + cur + kUncompOff);
    const std::uint16_t name_len = core::endian::ReadLe16(cd.data() + cur + kNameLenOff);
    const std::uint16_t extra_len = core::endian::ReadLe16(cd.data() + cur + kExtraLenOff);
    const std::uint16_t comment_len = core::endian::ReadLe16(cd.data() + cur + kCommentLenOff);
    const std::uint32_t local_off = core::endian::ReadLe32(cd.data() + cur + kLocalOff);
    const std::size_t name_start = cur + kZipCentralFixedSize;
    if (name_start + name_len + extra_len + comment_len > cd.size())
    {
        return false;
    }
    const std::string_view raw_name(reinterpret_cast<const char*>(cd.data() + name_start),
                                    name_len);
    cur = name_start + name_len + extra_len + comment_len;
    if (method != 0U || raw_name.empty() || raw_name.back() == '/')
    {
        return true;
    }
    const auto norm = AssetSource::NormalizePath(raw_name);
    if (!norm)
    {
        return true;
    }
    const auto data_off = ResolveLocalDataOffset(file, file_size, local_off, uncomp_size);
    if (!data_off)
    {
        return false;
    }
    entries_out[*norm] = FallbackEntry{.size = uncomp_size, .data_offset = *data_off};
    return true;
}

bool ParseStoredZipEntries(const std::filesystem::path& path,
                           std::map<std::string, FallbackEntry, std::less<>>& entries_out)
{
    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(path, ec);
    const core::memory::UniqueFile file = (!ec && file_size >= kZipEocdMinSize)
                                              ? core::fs::OpenFile(path, "rb")
                                              : core::memory::UniqueFile{};
    const auto eocd = file ? ReadZipEocd(file.get(), file_size) : std::nullopt;
    if (!eocd || !core::fs::SeekFile(file.get(), static_cast<std::int64_t>(eocd->cd_off)))
    {
        return false;
    }
    std::vector<std::uint8_t> cd(eocd->cd_size);
    if (eocd->cd_size > 0U && std::fread(cd.data(), 1U, eocd->cd_size, file.get()) != eocd->cd_size)
    {
        return false;
    }
    std::size_t cur = 0U;
    for (std::uint16_t i = 0U; i < eocd->count; ++i)
    {
        if (!ParseCentralRecord(file.get(), file_size, cd, cur, entries_out))
        {
            return false;
        }
    }
    return true;
}
#endif

bool OpenFallbackZipMount(const std::filesystem::path& path, FallbackMount& out)
{
    out.kind = FallbackMount::Kind::Zip;
    out.root = path;
#ifdef ENHANCED_PK4
    int zip_err = 0;
    UniqueZipArchive archive(zip_open(core::fs::PathUTF8(path).c_str(), ZIP_RDONLY, &zip_err));
    if (!archive)
    {
        return false;
    }
    const zip_int64_t num_entries = zip_get_num_entries(archive.get(), 0);
    if (num_entries < 0)
    {
        return false;
    }
    for (zip_uint64_t i = 0U; i < static_cast<zip_uint64_t>(num_entries); ++i)
    {
        zip_stat_t st{};
        if (zip_stat_index(archive.get(), i, ZIP_FL_ENC_RAW, &st) != 0 ||
            (st.valid & (ZIP_STAT_NAME | ZIP_STAT_SIZE)) != (ZIP_STAT_NAME | ZIP_STAT_SIZE) ||
            st.name == nullptr)
        {
            continue;
        }
        const std::string_view raw_name(st.name);
        if (raw_name.empty() || raw_name.back() == '/')
        {
            continue;
        }
        if (const auto norm = AssetSource::NormalizePath(raw_name))
        {
            out.entries[*norm] = FallbackEntry{.size = st.size, .zip_index = i};
        }
    }
    out.zip_handle = std::move(archive);
    return true;
#else
    return ParseStoredZipEntries(path, out.entries);
#endif
}

std::optional<std::vector<std::uint8_t>> ReadFallbackZipEntry(const FallbackMount& mount,
                                                              const FallbackEntry& entry,
                                                              std::uint64_t effective_limit)
{
    if (entry.size > effective_limit)
    {
        return std::nullopt;
    }
#ifdef ENHANCED_PK4
    if (!mount.zip_handle)
    {
        return std::nullopt;
    }
    const UniqueZipFile zf(zip_fopen_index(mount.zip_handle.get(), entry.zip_index, 0));
    if (!zf)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> result;
    result.reserve(static_cast<std::size_t>(entry.size));
    std::array<std::uint8_t, kReadChunkBytes> chunk{};
    for (;;)
    {
        const zip_int64_t got = zip_fread(zf.get(), chunk.data(), chunk.size());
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
            return std::nullopt;
        }
        result.insert(result.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
#else
    const core::memory::UniqueFile file = core::fs::OpenFile(mount.root, "rb");
    if (!file || !core::fs::SeekFile(file.get(), static_cast<std::int64_t>(entry.data_offset)))
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(entry.size));
    if (!out.empty() && std::fread(out.data(), 1U, out.size(), file.get()) != out.size())
    {
        return std::nullopt;
    }
    return out;
#endif
}

bool FallbackMountHasFile(const FallbackMount& mount, std::string_view normalized)
{
    if (mount.kind != FallbackMount::Kind::Directory)
    {
        return mount.entries.contains(normalized);
    }
    const auto full = ResolveNoSymlinkChild(mount.root, normalized);
    std::error_code ec;
    return full && std::filesystem::is_regular_file(core::os::LinkStatus(*full, ec)) && !ec;
}

std::optional<std::uint64_t> FallbackMountFileSize(const FallbackMount& mount,
                                                   std::string_view normalized)
{
    if (mount.kind != FallbackMount::Kind::Directory)
    {
        const auto it = mount.entries.find(normalized);
        return it != mount.entries.end() ? std::optional<std::uint64_t>(it->second.size)
                                         : std::nullopt;
    }
    const auto full = ResolveNoSymlinkChild(mount.root, normalized);
    std::error_code ec;
    if (!full || !std::filesystem::is_regular_file(core::os::LinkStatus(*full, ec)) || ec)
    {
        return std::nullopt;
    }
    const std::uint64_t sz = std::filesystem::file_size(*full, ec);
    return ec ? std::nullopt : std::optional<std::uint64_t>(sz);
}

std::optional<std::vector<std::uint8_t>> FallbackMountRead(const FallbackMount& mount,
                                                           std::string_view normalized,
                                                           std::uint64_t effective_limit,
                                                           bool& found)
{
    if (mount.kind == FallbackMount::Kind::Directory)
    {
        const auto full = ResolveNoSymlinkChild(mount.root, normalized);
        std::error_code ec;
        if (full && std::filesystem::is_regular_file(core::os::LinkStatus(*full, ec)) && !ec)
        {
            found = true;
            const auto max_bytes = static_cast<std::size_t>(
                std::min<std::uint64_t>(effective_limit, std::numeric_limits<std::size_t>::max()));
            if (max_bytes == 0U)
            {
                return (!ec && std::filesystem::file_size(*full, ec) == 0U && !ec)
                           ? std::optional<std::vector<std::uint8_t>>(std::in_place)
                           : std::nullopt;
            }
            return core::fs::ReadFileBytes(*full, nullptr, max_bytes);
        }
        return std::nullopt;
    }
    if (const auto it = mount.entries.find(normalized); it != mount.entries.end())
    {
        found = true;
        return ReadFallbackZipEntry(mount, it->second, effective_limit);
    }
    return std::nullopt;
}

void EnumerateFallbackDir(const std::filesystem::path& root, std::string_view prefix,
                          std::set<std::string>& names)
{
    const auto dir = prefix.empty() ? std::optional<std::filesystem::path>(root)
                                    : ResolveNoSymlinkChild(root, prefix);
    std::error_code ec;
    if (!dir || !std::filesystem::is_directory(core::os::LinkStatus(*dir, ec)) || ec)
    {
        return;
    }
    for (std::filesystem::directory_iterator it(*dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto st = core::os::LinkStatus(it->path(), ec);
        if (!ec && !std::filesystem::is_symlink(st))
        {
            names.insert(core::fs::PathUTF8(it->path().filename()));
        }
    }
}

void EnumerateFallbackZip(const FallbackMount& mount, std::string_view prefix,
                          std::set<std::string>& names)
{
    const std::string match_prefix = prefix.empty() ? std::string{} : (std::string(prefix) + "/");
    for (const auto& [key, entry] : mount.entries)
    {
        (void)entry;
        if (!match_prefix.empty() && !key.starts_with(match_prefix))
        {
            continue;
        }
        const std::string_view rest = std::string_view(key).substr(match_prefix.size());
        const std::size_t slash = rest.find('/');
        names.emplace(slash == std::string_view::npos ? rest : rest.substr(0U, slash));
    }
}
} // namespace

struct BackendState
{
    mutable std::mutex mutex;
    std::vector<FallbackMount> mounts;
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
    (void)context;
}

void UnmountAll(BackendState& state)
{
    const std::scoped_lock lock(state.mutex);
    state.mounts.clear();
}

bool Mount(BackendState& state, const AssetLimits& limits, const std::filesystem::path& path,
           MountPriority priority, std::string* error_out)
{
    const auto utf8 = ResolveMountUTF8(path, error_out);
    std::error_code ec;
    const std::filesystem::path canonical =
        utf8 ? std::filesystem::canonical(path, ec) : std::filesystem::path{};
    if (!utf8 || ec)
    {
        return false;
    }
    FallbackMount mount{};
    if (std::filesystem::is_directory(canonical, ec) && !ec)
    {
        mount.kind = FallbackMount::Kind::Directory;
        mount.root = canonical;
    }
    else if (!OpenFallbackZipMount(canonical, mount))
    {
        SetError(error_out, std::format(R"(failed to open archive "{}")", *utf8));
        return false;
    }
    const std::scoped_lock lock(state.mutex);
    if (state.mounts.size() >= limits.max_mounts)
    {
        SetError(error_out, "mount limit exceeded");
        return false;
    }
    const auto pos = priority == MountPriority::Append ? state.mounts.end() : state.mounts.begin();
    state.mounts.insert(pos, std::move(mount));
    return true;
}

std::size_t MountCount(const BackendState& state) noexcept
{
    const std::scoped_lock lock(state.mutex);
    return state.mounts.size();
}

bool Exists(const BackendState& state, std::string_view normalized)
{
    const std::scoped_lock lock(state.mutex);
    return std::ranges::any_of(state.mounts, [&](const FallbackMount& mount)
                               { return FallbackMountHasFile(mount, normalized); });
}

std::optional<std::uint64_t> FileSize(const BackendState& state, std::string_view normalized)
{
    const std::scoped_lock lock(state.mutex);
    for (const auto& mount : state.mounts)
    {
        if (const auto sz = FallbackMountFileSize(mount, normalized))
        {
            return sz;
        }
    }
    return std::nullopt;
}

std::optional<std::vector<std::uint8_t>>
ReadEntry(const BackendState& state, std::string_view normalized, std::uint64_t effective_limit)
{
    const std::scoped_lock lock(state.mutex);
    for (const auto& mount : state.mounts)
    {
        bool found = false;
        auto data = FallbackMountRead(mount, normalized, effective_limit, found);
        if (found)
        {
            return data;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> ReadAt(const BackendState& state, const AssetLimits& limits,
                                  std::string_view normalized, std::uint64_t offset,
                                  std::span<std::uint8_t> out)
{
    const auto all = ReadEntry(state, normalized, limits.max_file_size);
    if (!all || offset > all->size())
    {
        return std::nullopt;
    }
    const std::size_t to_copy =
        std::min<std::size_t>(out.size(), all->size() - static_cast<std::size_t>(offset));
    if (to_copy > 0U)
    {
        std::ranges::copy_n(all->begin() + static_cast<std::ptrdiff_t>(offset),
                            static_cast<std::ptrdiff_t>(to_copy), out.begin());
    }
    return to_copy;
}

std::vector<std::string> Enumerate(const BackendState& state, std::string_view normalized_dir)
{
    std::set<std::string> names;
    const std::scoped_lock lock(state.mutex);
    for (const auto& mount : state.mounts)
    {
        if (mount.kind == FallbackMount::Kind::Directory)
        {
            EnumerateFallbackDir(mount.root, normalized_dir, names);
        }
        else
        {
            EnumerateFallbackZip(mount, normalized_dir, names);
        }
    }
    return {names.begin(), names.end()};
}
} // namespace runtime::detail
