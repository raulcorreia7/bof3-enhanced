#include "engine/asset_source.h"

#include "console/cdrom/disc.h"

#include "base/os.h"
#include "base/strings.h"
#include "engine/asset_cache.h"
#include "runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <physfs.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kMaxPathBytes = 4096U;
constexpr std::size_t kMaxComponentBytes = 255U;
constexpr std::size_t kReadChunkBytes = 16UZ * 1024UZ;

std::string PathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

bool IsSeparator(char c) noexcept
{
    return c == '/' || c == '\\';
}

bool IsForbiddenChar(char c) noexcept
{
    constexpr unsigned char kDelete = 0x7FU;
    const auto byte = static_cast<unsigned char>(c);
    return byte < ' ' || byte == kDelete || c == ':' || c == ';';
}

std::string_view StripIsoVersion(std::string_view name) noexcept
{
    const auto mark = name.rfind(';');
    if (mark == std::string_view::npos || mark + 1U == name.size())
    {
        return name;
    }
    const std::string_view digits = name.substr(mark + 1U);
    if (!std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; }))
    {
        return name;
    }
    name = name.substr(0U, mark);
    if (name.size() > 1U && name.ends_with('.'))
    {
        name.remove_suffix(1U);
    }
    return name;
}

bool ValidComponent(std::string_view component) noexcept
{
    return !component.empty() && component != "." && component != ".." &&
           component.size() <= kMaxComponentBytes &&
           std::ranges::none_of(component, IsForbiddenChar);
}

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

    bool EnsureInitializedLocked(std::string* error_out)
    {
        if (initialized)
        {
            return true;
        }
        if (PHYSFS_isInit() == 0 && PHYSFS_init(nullptr) == 0)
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

bool IsPk4File(const std::filesystem::path& path)
{
    return core::LowerAscii(path.extension().string()) == ".pk4";
}

class VfsEmiDiscDecorator final : public psx::IDiscSource
{
public:
    VfsEmiDiscDecorator(std::unique_ptr<psx::IDiscSource> source, const machine::Game& game,
                        std::shared_ptr<const AssetSource> vfs)
        : m_source(std::move(source)), m_resolve_asset(game.resolve_asset), m_vfs(std::move(vfs))
    {
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        const auto file = m_source->Find(path);
        if (file && m_resolve_asset != nullptr && m_vfs != nullptr)
        {
            const std::string canonical = psx::NormalizeDiscPath(path);
            if (canonical.starts_with("BIN/") && canonical.ends_with(".EMI"))
            {
                CacheArchiveOverrides(canonical, *file);
            }
        }
        return file;
    }

    std::optional<psx::DiscFile> TimingExtent(std::string_view path) override
    {
        return m_source->TimingExtent(path);
    }

    [[nodiscard]] std::string_view DataSerial() const override { return m_source->DataSerial(); }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_source->Cue(); }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_source->TotalSectors(); }

    [[nodiscard]] psx::DiscCacheStats CacheStats() const override { return m_source->CacheStats(); }

    [[nodiscard]] std::string Describe() const override { return m_source->Describe(); }

    void BindSlotLbas(std::span<const std::uint32_t> slots) override
    {
        m_source->BindSlotLbas(slots);
        m_ranges.clear();
        m_scanned_archives.clear();
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, psx::kRawSectorSize> scratch) override
    {
        const auto data = m_source->SectorView(lba, scratch);
        const auto payload = OverridePayload(lba);
        if (payload.empty())
        {
            return data;
        }
        if (data.size() != scratch.size())
        {
            return {};
        }
        if (data.data() != scratch.data())
        {
            std::ranges::copy(data, scratch.begin());
        }
        std::ranges::copy(payload, scratch.subspan(psx::kSectorDataOffset).begin());
        return scratch;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr || !m_source->ReadSector(lba, raw))
        {
            return false;
        }
        const auto payload = OverridePayload(lba);
        if (!payload.empty())
        {
            std::ranges::copy(payload, raw + psx::kSectorDataOffset);
        }
        return true;
    }

private:
    struct OverrideRange
    {
        std::uint64_t first_sector = 0U;
        std::vector<std::uint8_t> bytes;
    };

    static std::optional<std::size_t> ParseEntryIndex(std::string_view name)
    {
        if (name.empty())
        {
            return std::nullopt;
        }
        std::size_t entry_idx = 0U;
        constexpr std::size_t kDecimalBase = 10U;
        for (const char c : name)
        {
            if (c < '0' || c > '9')
            {
                return std::nullopt;
            }
            entry_idx = (entry_idx * kDecimalBase) + static_cast<std::size_t>(c - '0');
        }
        return entry_idx;
    }

    void TryCacheEntryOverride(const std::string& canonical, const psx::DiscFile& file,
                               std::span<const std::uint8_t> archive_data, std::string_view name)
    {
        const auto entry_idx = ParseEntryIndex(name);
        if (!entry_idx)
        {
            return;
        }
        std::uint32_t offset = 0U;
        std::uint32_t size = 0U;
        if (!m_resolve_asset(canonical, *entry_idx, archive_data, offset, size) ||
            offset % psx::kSectorSize != 0U || offset > archive_data.size() || size == 0U ||
            size > archive_data.size() - offset)
        {
            return;
        }
        auto replacement = m_vfs->FindEmiOverride(canonical, *entry_idx, size);
        if (!replacement || replacement->size() != size)
        {
            return;
        }
        const std::uint64_t first_sector =
            static_cast<std::uint64_t>(file.lba) + (offset / psx::kSectorSize);
        m_ranges.push_back(
            OverrideRange{.first_sector = first_sector, .bytes = std::move(*replacement)});
    }

    void CacheArchiveOverrides(const std::string& canonical, const psx::DiscFile& file)
    {
        constexpr std::uint32_t kMaxArchiveBytes = 8U * 1024U * 1024U;
        if (!m_scanned_archives.insert(canonical).second || file.size == 0U ||
            file.size > kMaxArchiveBytes)
        {
            return;
        }
        const auto entries = m_vfs->Enumerate("emi/" + core::LowerAscii(canonical));
        if (entries.empty())
        {
            return;
        }
        const auto archive_data = m_source->ReadFile(canonical);
        if (!archive_data)
        {
            return;
        }
        for (const std::string& name : entries)
        {
            TryCacheEntryOverride(canonical, file, *archive_data, name);
        }
        std::ranges::sort(m_ranges, {}, &OverrideRange::first_sector);
    }

    [[nodiscard]] std::span<const std::uint8_t> OverridePayload(std::uint32_t lba) const
    {
        if (m_ranges.empty())
        {
            return {};
        }
        const auto next = std::ranges::upper_bound(m_ranges, lba, {}, &OverrideRange::first_sector);
        if (next == m_ranges.begin())
        {
            return {};
        }
        const auto& range = *std::prev(next);
        const std::uint64_t offset = (lba - range.first_sector) * psx::kSectorSize;
        if (offset >= range.bytes.size())
        {
            return {};
        }
        const auto tail = std::span(range.bytes).subspan(static_cast<std::size_t>(offset));
        return tail.first(std::min<std::size_t>(psx::kSectorSize, tail.size()));
    }

    std::unique_ptr<psx::IDiscSource> m_source;
    decltype(machine::Game::resolve_asset) m_resolve_asset = nullptr;
    std::shared_ptr<const AssetSource> m_vfs;
    std::set<std::string> m_scanned_archives;
    std::vector<OverrideRange> m_ranges;
};

} // namespace

struct AssetSource::State
{
    AssetLimits limits;
    std::string mount_root;
    std::vector<std::string> mounted_paths;
    std::shared_ptr<BoundedByteLruCache> cache;

    explicit State(AssetLimits lim) : limits(lim)
    {
        const std::scoped_lock lock(Runtime().mutex);
        const std::uint64_t id = Runtime().next_instance_id++;
        mount_root = std::format("/vfs_{}", id);
    }

    ~State() { UnmountAll(); }

    State(const State&) = delete;
    State& operator=(const State&) = delete;

    void UnmountAll()
    {
        const std::scoped_lock lock(Runtime().mutex);
        if (!Runtime().initialized)
        {
            mounted_paths.clear();
            return;
        }
        for (const std::string& path : mounted_paths)
        {
            (void)PHYSFS_unmount(path.c_str());
        }
        mounted_paths.clear();
        if (cache)
        {
            cache->Clear();
        }
    }

    [[nodiscard]] std::string FullVfsPath(std::string_view normalized) const
    {
        if (normalized.empty())
        {
            return mount_root;
        }
        return mount_root + "/" + std::string(normalized);
    }
};

AssetSource::AssetSource(AssetLimits limits) : m_state(std::make_unique<State>(limits)) {}

AssetSource::~AssetSource() = default;

AssetSource::AssetSource(AssetSource&& other) noexcept = default;
AssetSource& AssetSource::operator=(AssetSource&& other) noexcept = default;

std::optional<std::string> AssetSource::NormalizePath(std::string_view path)
{
    if (path.empty() || path.size() > kMaxPathBytes || IsSeparator(path.front()) ||
        IsSeparator(path.back()))
    {
        return std::nullopt;
    }

    std::vector<std::string_view> components;
    std::string_view remaining = path;
    while (!remaining.empty())
    {
        const auto* const sep = std::ranges::find_if(remaining, IsSeparator);
        const auto len = static_cast<std::size_t>(sep - remaining.begin());
        const std::string_view part = remaining.substr(0U, len);
        remaining.remove_prefix(std::min(remaining.size(), len + 1U));
        if (part.empty() || part == "." || part == "..")
        {
            return std::nullopt;
        }
        components.push_back(part);
    }
    if (components.empty())
    {
        return std::nullopt;
    }

    components.back() = StripIsoVersion(components.back());
    std::string out;
    out.reserve(path.size());
    for (const std::string_view part : components)
    {
        if (!ValidComponent(part))
        {
            return std::nullopt;
        }
        if (!out.empty())
        {
            out.push_back('/');
        }
        out.append(part);
    }
    return out;
}

std::optional<std::string> AssetSource::EmiOverridePath(std::string_view archive, std::size_t entry)
{
    const auto normalized = NormalizePath(archive);
    if (!normalized)
    {
        return std::nullopt;
    }
    return std::format("emi/{}/{}", core::LowerAscii(*normalized), entry);
}

namespace
{
void SetError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
}

std::optional<std::string> ResolveMountUtf8(const std::filesystem::path& path,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(path, ec);
    if (ec || std::filesystem::is_symlink(status) ||
        (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)))
    {
        SetError(error_out,
                 std::format(R"(cannot mount "{}": missing, symlink, or unsupported type)",
                             PathUtf8(path)));
        return std::nullopt;
    }
    const std::filesystem::path canonical = std::filesystem::canonical(path, ec);
    if (ec)
    {
        SetError(error_out, std::format(R"(cannot resolve mount path "{}")", PathUtf8(path)));
        return std::nullopt;
    }
    return PathUtf8(canonical);
}

std::set<std::filesystem::path> CollectLocalePacks(const std::filesystem::path& dir)
{
    std::set<std::filesystem::path> locale_packs;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto entry_status = core::LinkStatus(it->path(), ec);
        const std::string name = core::LowerAscii(it->path().filename().string());
        if (!ec && std::filesystem::is_regular_file(entry_status) &&
            name.starts_with("bof3-locale-") && name.ends_with(".pk4"))
        {
            locale_packs.insert(it->path());
        }
    }
    return locale_packs;
}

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

bool AssetSource::Mount(const std::filesystem::path& path, MountPriority priority,
                        std::string* error_out)
{
    if (!m_state || path.empty())
    {
        SetError(error_out, "mount path is empty");
        return false;
    }
    const auto utf8 = ResolveMountUtf8(path, error_out);
    if (!utf8)
    {
        return false;
    }
    const std::scoped_lock lock(Runtime().mutex);
    if (m_state->mounted_paths.size() >= m_state->limits.max_mounts)
    {
        SetError(error_out, "mount limit exceeded");
        return false;
    }
    if (!Runtime().EnsureInitializedLocked(error_out))
    {
        return false;
    }
    const int append_flag = priority == MountPriority::Append ? 1 : 0;
    if (PHYSFS_mount(utf8->c_str(), m_state->mount_root.c_str(), append_flag) == 0)
    {
        SetError(error_out,
                 std::format(R"(PhysFS failed to mount "{}": {})", *utf8, LastPhysFsError()));
        return false;
    }
    m_state->mounted_paths.push_back(*utf8);
    return true;
}

std::size_t AssetSource::MountModsDirectory(const std::filesystem::path& mods_dir,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(mods_dir, ec);
    if (ec || !std::filesystem::is_directory(status))
    {
        return 0U;
    }

    std::set<std::filesystem::path> packs;
    for (std::filesystem::directory_iterator it(mods_dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto entry_status = core::LinkStatus(it->path(), ec);
        if (!ec && std::filesystem::is_regular_file(entry_status) && IsPk4File(it->path()))
        {
            packs.insert(it->path());
        }
    }

    std::size_t mounted = 0U;
    // Mount .pk4 packs in sorted order so later packs override earlier ones.
    for (const auto& pack : packs)
    {
        if (Mount(pack, MountPriority::Prepend, error_out))
        {
            ++mounted;
        }
    }
    // Mount the loose mods directory at highest priority so loose files override packed ones.
    if (Mount(mods_dir, MountPriority::Prepend, error_out))
    {
        ++mounted;
    }
    return mounted;
}

bool AssetSource::MountLanguages(const std::filesystem::path& languages_path,
                                 std::string* error_out)
{
    std::error_code ec;
    const auto status = core::LinkStatus(languages_path, ec);
    if (ec || std::filesystem::is_symlink(status))
    {
        return false;
    }
    if (std::filesystem::is_regular_file(status))
    {
        return Mount(languages_path, MountPriority::Append, error_out);
    }
    if (!std::filesystem::is_directory(status))
    {
        return false;
    }

    bool any = false;
    const auto bundled = languages_path / "languages.pk4";
    if (std::filesystem::is_regular_file(core::LinkStatus(bundled, ec)) && !ec)
    {
        any = Mount(bundled, MountPriority::Append, error_out) || any;
    }
    for (const auto& pack : CollectLocalePacks(languages_path))
    {
        any = Mount(pack, MountPriority::Append, error_out) || any;
    }
    any = Mount(languages_path, MountPriority::Append, error_out) || any;
    return any;
}

void AssetSource::UnmountAll()
{
    if (m_state)
    {
        m_state->UnmountAll();
    }
}

std::size_t AssetSource::MountCount() const noexcept
{
    return m_state ? m_state->mounted_paths.size() : 0U;
}

bool AssetSource::Exists(std::string_view path) const
{
    if (!m_state)
    {
        return false;
    }
    const auto normalized = NormalizePath(path);
    if (!normalized)
    {
        return false;
    }
    const std::string vfs_path = m_state->FullVfsPath(*normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return false;
    }
    PHYSFS_Stat stat{};
    return PHYSFS_stat(vfs_path.c_str(), &stat) != 0 && stat.filetype == PHYSFS_FILETYPE_REGULAR;
}

std::optional<std::uint64_t> AssetSource::FileSize(std::string_view path) const
{
    if (!m_state)
    {
        return std::nullopt;
    }
    const auto normalized = NormalizePath(path);
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::string vfs_path = m_state->FullVfsPath(*normalized);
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

namespace
{
std::optional<std::vector<std::uint8_t>> ReadPhysFsEntry(const std::string& vfs_path,
                                                         std::uint64_t effective_limit)
{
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
} // namespace

std::optional<std::vector<std::uint8_t>> AssetSource::ReadAll(std::string_view path,
                                                              std::size_t max_bytes) const
{
    const auto normalized = m_state ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return std::nullopt;
    }
    const std::uint64_t effective_limit =
        max_bytes == 0U ? m_state->limits.max_file_size
                        : std::min<std::uint64_t>(max_bytes, m_state->limits.max_file_size);
    if (effective_limit > std::numeric_limits<std::size_t>::max())
    {
        return std::nullopt;
    }
    const bool use_cache = m_state->cache && m_state->cache->IsEnabled();
    if (use_cache)
    {
        if (const auto cached = m_state->cache->Get(*normalized);
            cached && cached->size() <= effective_limit)
        {
            return *cached;
        }
    }

    auto result = ReadPhysFsEntry(m_state->FullVfsPath(*normalized), effective_limit);
    if (result && use_cache)
    {
        (void)m_state->cache->Put(*normalized, *result);
    }
    return result;
}

void AssetSource::SetCache(std::shared_ptr<BoundedByteLruCache> cache)
{
    if (m_state)
    {
        m_state->cache = std::move(cache);
    }
}

std::shared_ptr<BoundedByteLruCache> AssetSource::Cache() const noexcept
{
    return m_state ? m_state->cache : nullptr;
}

std::optional<std::size_t> AssetSource::ReadAt(std::string_view path, std::uint64_t offset,
                                               std::span<std::uint8_t> out) const
{
    if (!m_state)
    {
        return std::nullopt;
    }
    const auto normalized = NormalizePath(path);
    if (!normalized || offset > m_state->limits.max_file_size ||
        out.size() > m_state->limits.max_file_size)
    {
        return std::nullopt;
    }

    const std::string vfs_path = m_state->FullVfsPath(*normalized);
    const std::scoped_lock lock(Runtime().mutex);
    if (!Runtime().initialized)
    {
        return std::nullopt;
    }

    PHYSFS_Stat stat{};
    if (PHYSFS_stat(vfs_path.c_str(), &stat) == 0 || stat.filetype != PHYSFS_FILETYPE_REGULAR ||
        stat.filesize < 0 || std::cmp_greater(stat.filesize, m_state->limits.max_file_size) ||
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
    if (got < 0)
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>(got);
}

std::vector<std::string> AssetSource::Enumerate(std::string_view directory) const
{
    if (!m_state)
    {
        return {};
    }
    std::string dir_path;
    if (directory.empty())
    {
        dir_path = m_state->mount_root;
    }
    else
    {
        const auto normalized = NormalizePath(directory);
        if (!normalized)
        {
            return {};
        }
        dir_path = m_state->FullVfsPath(*normalized);
    }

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

std::optional<std::vector<std::uint8_t>> AssetSource::FindEmiOverride(std::string_view archive,
                                                                      std::size_t entry,
                                                                      std::size_t max_bytes) const
{
    const auto key = EmiOverridePath(archive, entry);
    if (!key)
    {
        return std::nullopt;
    }
    if (auto bytes = ReadAll(*key, max_bytes))
    {
        return bytes;
    }
    const auto exact_archive = NormalizePath(archive);
    if (exact_archive)
    {
        const std::string exact_key = std::format("emi/{}/{}", *exact_archive, entry);
        if (exact_key != *key)
        {
            return ReadAll(exact_key, max_bytes);
        }
    }
    return std::nullopt;
}

std::unique_ptr<psx::IDiscSource> WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc,
                                                           const machine::Game& game,
                                                           std::shared_ptr<const AssetSource> vfs,
                                                           bool vanilla)
{
    if (vanilla || !disc || !vfs || game.resolve_asset == nullptr)
    {
        return disc;
    }
    return std::make_unique<VfsEmiDiscDecorator>(std::move(disc), game, std::move(vfs));
}

} // namespace engine
