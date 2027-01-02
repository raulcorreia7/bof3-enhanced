#include "engine/assets/asset_source.h"

#include "engine/assets/asset_cache.h"
#include "engine/assets/asset_source_backend.h"
#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/hash.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"
#include "psx/cdrom/disc.h"
#include "psx/cdrom/disc_catalog.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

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
           std::ranges::none_of(component, IsForbiddenChar);
}

std::set<std::filesystem::path> CollectLocalePacks(const std::filesystem::path& dir)
{
    std::map<std::string, std::filesystem::path> by_stem;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto entry_status = core::os::LinkStatus(it->path(), ec);
        const std::string name = core::string::LowerAscii(it->path().filename().string());
        if (!ec && std::filesystem::is_regular_file(entry_status) &&
            name.starts_with("bof3-locale-") && HasPackSuffix(name))
        {
            const std::string stem = core::string::LowerAscii(it->path().stem().string());
            const bool is_primary = IsPrimaryPackExtension(it->path().extension().string());
            if (is_primary || !by_stem.contains(stem))
            {
                by_stem[stem] = it->path();
            }
        }
    }
    std::set<std::filesystem::path> locale_packs;
    for (auto& [stem, path] : by_stem)
    {
        locale_packs.insert(std::move(path));
    }
    return locale_packs;
}

class VFSEmiDiscDecorator final : public psx::IDiscSource
{
public:
    VFSEmiDiscDecorator(std::unique_ptr<psx::IDiscSource> source,
                        std::function<const Game&()> current_game,
                        std::shared_ptr<const AssetSource> vfs)
        : m_source(std::move(source)), m_current_game(std::move(current_game)),
          m_vfs(std::move(vfs))
    {
        if (!m_vfs->Exists("media/xa/pcm16-v1"))
        {
            return;
        }
        for (const auto& item : m_current_game().catalog.files)
        {
            if (item.raw_xa && item.path.ends_with(".STR"))
            {
                if (const auto file = m_source->Find(item.path))
                {
                    std::string lower_path = core::string::LowerAscii(item.path);
                    const std::string dir = "media/xa/" + lower_path;
                    for (const std::string& entry : m_vfs->Enumerate(dir))
                    {
                        m_xa_overrides.emplace(std::format("{}/{}", dir, entry));
                    }
                    m_streams.push_back(
                        {file->lba, item.size / psx::kXaSectorSize, std::move(lower_path)});
                }
            }
        }
    }

    [[nodiscard]] std::vector<std::uint8_t> XaPcm(std::uint32_t lba,
                                                  std::span<const std::uint8_t> raw) const override
    {
        if (m_xa_overrides.empty() || m_streams.empty() || raw.size() != psx::kRawSectorSize)
        {
            return {};
        }
        for (const auto& stream : m_streams)
        {
            if (lba < stream.first || lba - stream.first >= stream.count)
            {
                continue;
            }
            // Relative sector identity survives remapped discs. Matching the entire
            // XA payload keeps different channels and disc versions independent.
            constexpr std::size_t kMaxPcmBytes = 4032U * sizeof(std::int16_t);
            const auto key =
                std::format("media/xa/{}/{:08x}-{:016x}.s16le", stream.path, lba - stream.first,
                            core::hash::Fnv1a64(raw.last(psx::kXaSectorSize)));
            if (!m_xa_overrides.contains(key))
            {
                return {};
            }
            if (auto bytes = m_vfs->ReadAll(key, kMaxPcmBytes))
            {
                return std::move(*bytes);
            }
            break;
        }
        return {};
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        const auto file = m_source->Find(path);
        if (file && m_current_game().resolve_asset != nullptr)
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

    [[nodiscard]] std::span<const psx::NativeAsset> NativeAssets() const override
    {
        return m_source->NativeAssets();
    }

    void BindSlotLbas(std::span<const std::uint32_t> slots) override
    {
        m_source->BindSlotLbas(slots);
        m_ranges.clear();
        m_scanned_archives.clear();
        m_stream_archives.clear();
        m_active_archive = nullptr;
        m_archive_data.clear();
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
    struct XaStream
    {
        std::uint32_t first;
        std::uint32_t count;
        std::string path;
    };

    struct StreamArchive
    {
        std::string path;
        psx::DiscFile file;
        std::vector<std::string> entries;
    };

    struct OverrideRange
    {
        std::uint64_t first_sector = 0U;
        std::uint32_t offset = 0;
        std::uint32_t size = 0;
        std::size_t entry = 0;
        std::vector<std::uint8_t> bytes{};
    };

    static std::optional<std::size_t> ParseEntryIndex(std::string_view name)
    {
        if (name.empty() || (name.size() > 1 && name.front() == '0'))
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
            const auto digit = static_cast<std::size_t>(c - '0');
            if (entry_idx > (std::numeric_limits<std::size_t>::max() - digit) / kDecimalBase)
            {
                return std::nullopt;
            }
            entry_idx = entry_idx * kDecimalBase + digit;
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
        const auto& game = m_current_game();
        if (!game.resolve_asset(canonical, *entry_idx, archive_data, offset, size) ||
            offset % psx::kSectorSize != 0U || offset > archive_data.size() || size == 0U ||
            size > archive_data.size() - offset)
        {
            return;
        }
        OverrideRange range{.first_sector =
                                static_cast<std::uint64_t>(file.lba) + (offset / psx::kSectorSize),
                            .offset = offset,
                            .size = size,
                            .entry = *entry_idx};
        if (!m_active_archive && !LoadEntry(range, canonical, archive_data))
        {
            return;
        }
        m_ranges.push_back(std::move(range));
    }

    bool LoadEntry(OverrideRange& range, const std::string& path,
                   std::span<const std::uint8_t> archive)
    {
        auto replacement = m_vfs->FindEmiOverride(path, range.entry, range.size);
        const auto validate = m_current_game().validate_asset;
        if (!replacement || replacement->size() != range.size ||
            (validate && !validate(archive.subspan(range.offset, range.size), *replacement)))
        {
            return false;
        }
        range.bytes = std::move(*replacement);
        return true;
    }

    void CacheArchiveOverrides(const std::string& canonical, const psx::DiscFile& file)
    {
        if (!m_scanned_archives.insert(canonical).second || file.size == 0U)
        {
            return;
        }
        auto entries = m_vfs->Enumerate("emi/" + core::string::LowerAscii(canonical));
        if (entries.empty())
        {
            return;
        }
        // Disc directory scans must not download archive contents or their replacement entries.
        if (m_vfs->HasStream())
        {
            m_stream_archives.emplace(file.lba, StreamArchive{canonical, file, std::move(entries)});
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

    // The title validates entries against the original archive. Keep only the active archive
    // and its touched entries resident, even if the index covers every archive on the disc.
    void SelectArchive(std::uint32_t lba)
    {
        const auto next = m_stream_archives.upper_bound(lba);
        if (next == m_stream_archives.begin())
        {
            return;
        }
        const auto& archive = std::prev(next)->second;
        if (&archive == m_active_archive ||
            std::uint64_t{lba - archive.file.lba} * psx::kSectorSize >= archive.file.size)
        {
            return;
        }
        auto data = m_source->ReadFile(archive.path);
        if (!data || !m_current_game().resolve_asset)
        {
            return;
        }
        m_active_archive = &archive;
        m_archive_data = std::move(*data);
        m_ranges.clear();
        for (const auto& name : archive.entries)
        {
            TryCacheEntryOverride(archive.path, archive.file, m_archive_data, name);
        }
        std::ranges::sort(m_ranges, {}, &OverrideRange::first_sector);
    }

    [[nodiscard]] std::span<const std::uint8_t> OverridePayload(std::uint32_t lba)
    {
        if (!m_stream_archives.empty())
        {
            SelectArchive(lba);
        }
        if (m_ranges.empty())
        {
            return {};
        }
        const auto next = std::ranges::upper_bound(m_ranges, lba, {}, &OverrideRange::first_sector);
        if (next == m_ranges.begin())
        {
            return {};
        }
        auto& range = *std::prev(next);
        const std::uint64_t offset = (lba - range.first_sector) * psx::kSectorSize;
        if (offset >= range.size)
        {
            return {};
        }
        if (range.bytes.empty() &&
            (!m_active_archive || !LoadEntry(range, m_active_archive->path, m_archive_data)))
        {
            // A failed entry must not switch from original to replacement mid-read.
            range.size = 0;
            return {};
        }
        const auto tail = std::span(range.bytes).subspan(static_cast<std::size_t>(offset));
        return tail.first(std::min<std::size_t>(psx::kSectorSize, tail.size()));
    }

    std::unique_ptr<psx::IDiscSource> m_source;
    std::function<const Game&()> m_current_game;
    std::shared_ptr<const AssetSource> m_vfs;
    std::set<std::string> m_scanned_archives;
    std::vector<OverrideRange> m_ranges;
    std::map<std::uint32_t, StreamArchive> m_stream_archives;
    const StreamArchive* m_active_archive = nullptr;
    std::vector<std::uint8_t> m_archive_data;
    std::vector<XaStream> m_streams;
    core::memory::StringSet m_xa_overrides;
};

} // namespace

struct AssetSource::State
{
    struct Layer
    {
        runtime::detail::BackendPtr backend;
        std::unique_ptr<IAssetSource> source{};
#ifdef ENHANCED_PK4
        std::shared_ptr<const PackSet> packs;
#endif
    };

    AssetLimits limits;
    std::vector<Layer> layers;
    std::shared_ptr<BoundedByteLruCache> cache;

    explicit State(AssetLimits lim) : limits(lim) {}

    ~State() { UnmountAll(); }

    State(const State&) = delete;
    State& operator=(const State&) = delete;

    [[nodiscard]] std::size_t MountCount() const noexcept
    {
        std::size_t total = 0U;
        for (const auto& layer : layers)
        {
            if (layer.backend)
            {
                total += runtime::detail::MountCount(*layer.backend);
            }
            else if (layer.source)
            {
                ++total;
            }
#ifdef ENHANCED_PK4
            else if (layer.packs)
            {
                total += layer.packs->Archives().size();
            }
#endif
        }
        return total;
    }

    void InvalidateOverrides(MountPriority priority)
    {
        if (priority == MountPriority::Prepend && cache)
        {
            cache->Clear();
        }
    }

    void AddLayer(Layer layer, MountPriority priority)
    {
        if (priority == MountPriority::Prepend)
        {
            layers.insert(layers.begin(), std::move(layer));
        }
        else
        {
            layers.push_back(std::move(layer));
        }
        InvalidateOverrides(priority);
    }

    void UnmountAll()
    {
        for (auto& layer : layers)
        {
            if (layer.backend)
            {
                runtime::detail::UnmountAll(*layer.backend);
            }
        }
        layers.clear();
        if (cache)
        {
            cache->Clear();
        }
    }
};

void AssetSource::SetAndroidInitContext(AndroidInitContext context) noexcept
{
    runtime::detail::SetAndroidInitContext(context);
}

AssetSource::AssetSource(AssetLimits limits) : m_state(std::make_unique<State>(limits)) {}

AssetSource::~AssetSource() = default;

AssetSource::AssetSource(AssetSource&& other) noexcept = default;
AssetSource& AssetSource::operator=(AssetSource&& other) noexcept = default;

// A regular leaf can still escape a loose mod through a linked parent directory.
std::optional<std::filesystem::path>
AssetSource::ResolveLooseFile(const std::filesystem::path& root, std::string_view path)
{
    if (!core::fs::IsSafeRelativePath(path))
    {
        return std::nullopt;
    }
    std::error_code ec;
    auto target = root;
    for (const auto& part : std::filesystem::path(path))
    {
        if (!std::filesystem::is_directory(core::os::LinkStatus(target, ec)))
        {
            return std::nullopt;
        }
        target /= part;
    }
    return std::filesystem::is_regular_file(core::os::LinkStatus(target, ec))
               ? std::optional(target)
               : std::nullopt;
}

std::optional<std::string> AssetSource::NormalizePath(std::string_view path)
{
    if (path.empty() || IsSeparator(path.front()) || IsSeparator(path.back()))
    {
        return std::nullopt;
    }

    std::vector<std::string_view> components;
    std::string_view remaining = path;
    while (!remaining.empty())
    {
        const std::string_view::const_iterator sep = std::ranges::find_if(remaining, IsSeparator);
        const auto len = static_cast<std::size_t>(sep - remaining.begin());
        const std::string_view part = remaining.substr(0U, len);
        remaining.remove_prefix(
            std::min<std::size_t>(static_cast<std::size_t>(remaining.size()), len + 1U));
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
    return std::format("emi/{}/{}", core::string::LowerAscii(*normalized), entry);
}

bool AssetSource::HasStream() const noexcept
{
    return m_state && std::ranges::any_of(m_state->layers, [](const auto& layer)
                                          { return layer.source != nullptr; });
}

bool AssetSource::MountStream(std::unique_ptr<IAssetSource> source, MountPriority priority)
{
    if (!m_state || !source || m_state->MountCount() >= m_state->limits.max_mounts)
    {
        return false;
    }
    State::Layer layer{};
    layer.source = std::move(source);
    m_state->AddLayer(std::move(layer), priority);
    return true;
}

bool AssetSource::Mount(const std::filesystem::path& path, MountPriority priority,
                        std::string* error_out)
{
    if (!m_state || path.empty())
    {
        runtime::detail::SetError(error_out, "mount path is empty");
        return false;
    }
    if (m_state->MountCount() >= m_state->limits.max_mounts)
    {
        runtime::detail::SetError(error_out, "mount limit exceeded");
        return false;
    }
#ifdef ENHANCED_PK4
    if (IsPackFilePath(path) && core::fs::IsRegularFile(path))
    {
        auto archive = PackArchive::Open(path);
        if (!archive)
        {
            runtime::detail::SetError(error_out, "invalid asset archive");
            return false;
        }
        auto packs = std::make_shared<PackSet>();
        packs->Add(std::move(archive));
        return MountPackSet(std::move(packs), priority, error_out);
    }
#endif
    const bool prepend = priority == MountPriority::Prepend;
    if (!m_state->layers.empty())
    {
        auto& edge = prepend ? m_state->layers.front() : m_state->layers.back();
        if (edge.backend)
        {
            if (!runtime::detail::Mount(*edge.backend, m_state->limits, path, priority, error_out))
            {
                return false;
            }
            m_state->InvalidateOverrides(priority);
            return true;
        }
    }
    runtime::detail::BackendPtr backend = runtime::detail::Create();
    if (!runtime::detail::Mount(*backend, m_state->limits, path, priority, error_out))
    {
        return false;
    }
    State::Layer layer{};
    layer.backend = std::move(backend);
    m_state->AddLayer(std::move(layer), priority);
    return true;
}

#ifdef ENHANCED_PK4
bool AssetSource::MountPackSet(std::shared_ptr<const PackSet> packs, MountPriority priority,
                               std::string* error_out)
{
    if (!m_state || !packs || packs->Archives().empty())
    {
        runtime::detail::SetError(error_out, "pack set is empty");
        return false;
    }
    const std::size_t adding = packs->Archives().size();
    if (adding > m_state->limits.max_mounts ||
        m_state->MountCount() > m_state->limits.max_mounts - adding)
    {
        runtime::detail::SetError(error_out, "mount limit exceeded");
        return false;
    }
    State::Layer layer{.backend = {}, .packs = std::move(packs)};
    m_state->AddLayer(std::move(layer), priority);
    return true;
}
#endif

std::size_t AssetSource::MountEnabledPacks(std::span<const std::filesystem::path> enabled_packs,
                                           std::string* error_out)
{
    std::size_t mounted = 0U;
    for (const auto& pack : enabled_packs)
    {
        if (!pack.empty() && Mount(pack, MountPriority::Prepend, error_out))
        {
            ++mounted;
        }
    }
    return mounted;
}

std::size_t AssetSource::MountModsDirectory(const std::filesystem::path& mods_dir,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::os::LinkStatus(mods_dir, ec);
    if (ec || !std::filesystem::is_directory(status))
    {
        return 0U;
    }

    std::set<std::filesystem::path> packs;
    for (std::filesystem::directory_iterator it(mods_dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto entry_status = core::os::LinkStatus(it->path(), ec);
        if (!ec && std::filesystem::is_regular_file(entry_status) && IsPackFilePath(it->path()))
        {
            packs.insert(it->path());
        }
    }

    std::size_t mounted = 0U;
    // Mount pack archives in sorted order so later packs override earlier ones.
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
    const auto status = core::os::LinkStatus(languages_path, ec);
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
    for (const std::string_view ext : {kPackExtension, kLegacyPackExtension})
    {
        const auto bundled = languages_path / std::format("languages{}", ext);
        if (std::filesystem::is_regular_file(core::os::LinkStatus(bundled, ec)) && !ec)
        {
            any = Mount(bundled, MountPriority::Append, error_out) || any;
            break;
        }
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
    return m_state ? m_state->MountCount() : 0U;
}

bool AssetSource::Exists(std::string_view path) const
{
    const auto normalized =
        m_state && !m_state->layers.empty() ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return false;
    }
    for (const auto& layer : m_state->layers)
    {
        if (layer.source && layer.source->Exists(*normalized))
        {
            return true;
        }
#ifdef ENHANCED_PK4
        if (layer.packs)
        {
            const PackEntry entry = layer.packs->Find(*normalized);
            if (entry == PackEntry::File)
            {
                return true;
            }
            if (entry != PackEntry::Missing)
            {
                return false;
            }
            continue;
        }
#endif
        if (layer.backend && runtime::detail::Exists(*layer.backend, *normalized))
        {
            return true;
        }
    }
    return false;
}

std::optional<std::uint64_t> AssetSource::FileSize(std::string_view path) const
{
    const auto normalized =
        m_state && !m_state->layers.empty() ? NormalizePath(path) : std::nullopt;
    if (!normalized)
    {
        return std::nullopt;
    }
    for (const auto& layer : m_state->layers)
    {
        if (layer.source && layer.source->Exists(*normalized))
        {
            return layer.source->FileSize(*normalized);
        }
#ifdef ENHANCED_PK4
        if (layer.packs)
        {
            const PackEntry entry = layer.packs->Find(*normalized);
            if (entry == PackEntry::File)
            {
                return layer.packs->FileSize(*normalized);
            }
            if (entry != PackEntry::Missing)
            {
                return std::nullopt;
            }
            continue;
        }
#endif
        if (layer.backend)
        {
            if (const auto sz = runtime::detail::FileSize(*layer.backend, *normalized))
            {
                return sz;
            }
        }
    }
    return std::nullopt;
}

std::optional<std::vector<std::uint8_t>> AssetSource::ReadAll(std::string_view path,
                                                              std::size_t max_bytes) const
{
    const auto normalized = NormalizePath(path);
    return normalized && m_state ? ReadNormalized(*normalized, max_bytes, m_state->cache.get())
                                 : std::nullopt;
}

std::optional<std::vector<std::uint8_t>>
AssetSource::ReadNormalized(const std::string& normalized, std::size_t max_bytes,
                            BoundedByteLruCache* cache) const
{
    if (!m_state || m_state->layers.empty())
    {
        return std::nullopt;
    }
    const auto capacity = std::vector<std::uint8_t>{}.max_size();
    const auto effective_limit = std::min<std::uint64_t>(
        m_state->limits.max_file_size, max_bytes == 0U ? capacity : std::min(max_bytes, capacity));
    const bool use_cache = cache && cache->IsEnabled();
    if (use_cache)
    {
        if (const auto cached = cache->Get(normalized); cached && cached->size() <= effective_limit)
        {
            return *cached;
        }
    }

    std::optional<std::vector<std::uint8_t>> result;
    for (const auto& layer : m_state->layers)
    {
        if (layer.source && layer.source->Exists(normalized))
        {
            return layer.source->ReadAll(normalized, static_cast<std::size_t>(effective_limit));
        }
#ifdef ENHANCED_PK4
        if (layer.packs)
        {
            const PackEntry entry = layer.packs->Find(normalized);
            if (entry == PackEntry::File)
            {
                const auto size = layer.packs->FileSize(normalized);
                if (size && *size <= effective_limit)
                {
                    result.emplace(static_cast<std::size_t>(*size));
                    if (layer.packs->Read(normalized, 0,
                                          std::as_writable_bytes(std::span(*result))) !=
                        result->size())
                    {
                        return std::nullopt;
                    }
                }
                break;
            }
            if (entry != PackEntry::Missing)
            {
                break;
            }
            continue;
        }
#endif
        if (layer.backend)
        {
            result = runtime::detail::ReadEntry(*layer.backend, normalized, effective_limit);
            if (result || runtime::detail::Exists(*layer.backend, normalized))
            {
                break;
            }
        }
    }
    if (result && use_cache)
    {
        (void)cache->Put(normalized, *result);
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
    const auto normalized =
        m_state && !m_state->layers.empty() ? NormalizePath(path) : std::nullopt;
    if (!normalized || offset > m_state->limits.max_file_size ||
        out.size() > m_state->limits.max_file_size)
    {
        return std::nullopt;
    }
    for (const auto& layer : m_state->layers)
    {
        if (layer.source && layer.source->Exists(*normalized))
        {
            return layer.source->ReadAt(*normalized, offset, out);
        }
#ifdef ENHANCED_PK4
        if (layer.packs)
        {
            const PackEntry entry = layer.packs->Find(*normalized);
            if (entry == PackEntry::File)
            {
                const auto sz = layer.packs->FileSize(*normalized);
                if (!sz || *sz > m_state->limits.max_file_size || offset > *sz)
                {
                    return std::nullopt;
                }
                if (out.empty())
                {
                    return 0U;
                }
                return layer.packs->Read(*normalized, offset, std::as_writable_bytes(out));
            }
            if (entry != PackEntry::Missing)
            {
                return std::nullopt;
            }
            continue;
        }
#endif
        if (layer.backend)
        {
            if (const auto got = runtime::detail::ReadAt(*layer.backend, m_state->limits,
                                                         *normalized, offset, out))
            {
                return got;
            }
            if (runtime::detail::Exists(*layer.backend, *normalized))
            {
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

std::vector<std::string> AssetSource::Enumerate(std::string_view directory) const
{
    if (!m_state || m_state->layers.empty())
    {
        return {};
    }
    std::string normalized_dir;
    if (!directory.empty())
    {
        const auto normalized = NormalizePath(directory);
        if (!normalized)
        {
            return {};
        }
        normalized_dir = *normalized;
    }
    if (m_state->layers.size() == 1U && m_state->layers.front().backend)
    {
        return runtime::detail::Enumerate(*m_state->layers.front().backend, normalized_dir);
    }
    std::vector<std::string> entries;
    for (const auto& layer : m_state->layers)
    {
        if (layer.source)
        {
            auto listed = layer.source->Enumerate(normalized_dir);
            entries.insert(entries.end(), std::make_move_iterator(listed.begin()),
                           std::make_move_iterator(listed.end()));
        }
#ifdef ENHANCED_PK4
        if (layer.packs)
        {
            if (!normalized_dir.empty())
            {
                const PackEntry entry = layer.packs->Find(normalized_dir);
                if (entry == PackEntry::File || entry == PackEntry::Hidden)
                {
                    break;
                }
            }
            auto listed = layer.packs->Enumerate(normalized_dir);
            entries.insert(entries.end(), std::make_move_iterator(listed.begin()),
                           std::make_move_iterator(listed.end()));
            continue;
        }
#endif
        if (layer.backend)
        {
            auto listed = runtime::detail::Enumerate(*layer.backend, normalized_dir);
            entries.insert(entries.end(), std::make_move_iterator(listed.begin()),
                           std::make_move_iterator(listed.end()));
        }
    }
    std::ranges::sort(entries);
    const auto [first, last] = std::ranges::unique(entries);
    entries.erase(first, last);
    return entries;
}

std::optional<std::vector<std::uint8_t>> AssetSource::FindEmiOverride(std::string_view archive,
                                                                      std::size_t entry,
                                                                      std::size_t max_bytes) const
{
    const auto exact_archive = NormalizePath(archive);
    if (!exact_archive)
    {
        return std::nullopt;
    }
    const std::string lower_key =
        std::format("emi/{}/{}", core::string::LowerAscii(*exact_archive), entry);
    if (auto bytes = ReadAll(lower_key, max_bytes))
    {
        return bytes;
    }
    const std::string exact_key = std::format("emi/{}/{}", *exact_archive, entry);
    if (exact_key != lower_key)
    {
        return ReadAll(exact_key, max_bytes);
    }
    return std::nullopt;
}

std::unique_ptr<psx::IDiscSource> WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc,
                                                           const runtime::Game& game,
                                                           std::shared_ptr<const AssetSource> vfs,
                                                           bool vanilla)
{
    return WrapDiscWithEmiOverrides(
        std::move(disc), [game]() -> const Game& { return game; }, std::move(vfs), vanilla);
}

std::unique_ptr<psx::IDiscSource>
WrapDiscWithEmiOverrides(std::unique_ptr<psx::IDiscSource> disc,
                         std::function<const Game&()> current_game,
                         std::shared_ptr<const AssetSource> vfs, bool vanilla)
{
    if (vanilla || !disc || !vfs || !current_game || !current_game().resolve_asset)
    {
        return disc;
    }
    return std::make_unique<VFSEmiDiscDecorator>(std::move(disc), std::move(current_game),
                                                 std::move(vfs));
}

} // namespace runtime

namespace runtime::detail
{
void SetError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
}

std::optional<std::string> ResolveMountUTF8(const std::filesystem::path& path,
                                            std::string* error_out)
{
    std::error_code ec;
    const auto status = core::os::LinkStatus(path, ec);
    if (ec || std::filesystem::is_symlink(status) ||
        (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)))
    {
        SetError(error_out,
                 std::format(R"(cannot mount "{}": missing, symlink, or unsupported type)",
                             core::fs::PathUTF8(path)));
        return std::nullopt;
    }
    const std::filesystem::path canonical = std::filesystem::canonical(path, ec);
    if (ec)
    {
        SetError(error_out,
                 std::format(R"(cannot resolve mount path "{}")", core::fs::PathUTF8(path)));
        return std::nullopt;
    }
    return core::fs::PathUTF8(canonical);
}
} // namespace runtime::detail
