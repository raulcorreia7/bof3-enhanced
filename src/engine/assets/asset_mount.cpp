#include "engine/assets/asset_mount.h"

#include "console/cdrom/disc.h"
#include "console/cdrom/disc_catalog.h"

#include "engine/assets/asset_source.h"
#include "engine/settings/paths.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include <picosha2.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr std::size_t kMaxEntries = 2048;
constexpr std::size_t kMaxArchive = 8UZ * 1024 * 1024;
constexpr std::size_t kMaxPayload = 512UZ * 1024;
constexpr std::size_t kMaxBatchBytes = 128UZ * 1024 * 1024;
constexpr std::string_view kManifest = "assets/entries.toml";

struct AssetManifestEntry
{
    AssetReplacement target;
    std::string file;
};

std::vector<AssetManifestEntry> ParseSources(std::string_view text)
{
    constexpr std::size_t kEntryFields = 4;
    const auto parsed = toml::parse(text);
    if (!parsed || parsed.table().size() != 1)
    {
        return {};
    }
    const auto* rows = parsed["entries"].as_array();
    if (!rows || rows->empty() || rows->size() > kMaxEntries)
    {
        return {};
    }
    std::vector<AssetManifestEntry> sources;
    for (const auto& node : *rows)
    {
        const auto* row = node.as_table();
        if (!row || row->size() != kEntryFields)
        {
            return {};
        }
        auto& source = sources.emplace_back();
        source.file = (*row)["file"].value_or("");
        source.target.archive = (*row)["archive"].value_or("");
        source.target.sha256 = (*row)["sha256"].value_or("");
        const auto index = (*row)["entry"].value_exact<std::int64_t>();
        if (!source.file.starts_with("assets/") || !index || !std::in_range<std::size_t>(*index))
        {
            return {};
        }
        source.target.entry = static_cast<std::size_t>(*index);
    }
    return sources;
}

struct PayloadRange
{
    std::size_t index;
    std::uint32_t offset;
    std::uint64_t first_sector;
};

bool BindRanges(psx::IDiscSource& source, std::span<const AssetReplacement> entries,
                std::vector<PayloadRange>& ranges)
{
    for (auto& range : ranges)
    {
        const auto file = source.Find(entries[range.index].archive);
        if (!file || range.offset > file->size ||
            entries[range.index].bytes.size() > file->size - range.offset)
        {
            return false;
        }
        range.first_sector =
            static_cast<std::uint64_t>(file->lba) + range.offset / psx::kSectorSize;
    }
    std::ranges::sort(ranges, {}, &PayloadRange::first_sector);
    std::uint64_t end = 0;
    for (const auto& range : ranges)
    {
        if (range.first_sector < end)
        {
            return false;
        }
        end = range.first_sector +
              (entries[range.index].bytes.size() + psx::kSectorSize - 1U) / psx::kSectorSize;
        if (end - 1U > std::numeric_limits<std::uint32_t>::max())
        {
            return false;
        }
    }
    return true;
}

class ArchiveView final : public psx::IDiscSource
{
public:
    ArchiveView(std::unique_ptr<psx::IDiscSource> source, std::vector<AssetReplacement> entries,
                std::vector<PayloadRange> ranges, std::vector<psx::NativeAsset> native)
        : m_source(std::move(source)), m_entries(std::move(entries)), m_ranges(std::move(ranges)),
          m_native(std::move(native))
    {
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        return m_source->Find(path);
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
        return m_valid ? std::span(m_native) : std::span<const psx::NativeAsset>{};
    }

    void BindSlotLbas(std::span<const std::uint32_t> slots) override
    {
        m_source->BindSlotLbas(slots);
        m_valid = BindRanges(*m_source, m_entries, m_ranges);
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, psx::kRawSectorSize> scratch) override
    {
        if (!m_valid)
        {
            return {};
        }
        const auto data = m_source->SectorView(lba, scratch);
        const auto payload = Replacement(lba);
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
        if (!m_valid || raw == nullptr || !m_source->ReadSector(lba, raw))
        {
            return false;
        }
        std::ranges::copy(Replacement(lba), raw + psx::kSectorDataOffset);
        return true;
    }

private:
    [[nodiscard]] std::span<const std::uint8_t> Replacement(std::uint32_t lba) const
    {
        const auto next = std::ranges::upper_bound(m_ranges, lba, {}, &PayloadRange::first_sector);
        if (next == m_ranges.begin())
        {
            return {};
        }
        const auto& range = *std::prev(next);
        const auto offset = (lba - range.first_sector) * psx::kSectorSize;
        const auto& bytes = m_entries[range.index].bytes;
        if (offset >= bytes.size())
        {
            return {};
        }
        const auto tail = std::span(bytes).subspan(static_cast<std::size_t>(offset));
        return tail.first(std::min<std::size_t>(psx::kSectorSize, tail.size()));
    }

    std::unique_ptr<psx::IDiscSource> m_source;
    const std::vector<AssetReplacement> m_entries;
    std::vector<PayloadRange> m_ranges;
    std::vector<psx::NativeAsset> m_native;
    bool m_valid = true;
};

struct Archive
{
    std::string_view path;
    std::optional<std::vector<std::uint8_t>> data;
};

bool ResolveRange(const runtime::Game& game, psx::IDiscSource& disc, const AssetReplacement& entry,
                  std::span<const std::uint8_t> archive, runtime::CheckedAsset& result)
{
    if (game.resolve_asset(entry.archive, entry.entry, archive, result.offset, result.size))
    {
        return true;
    }
    return game.resolve_checked_asset &&
           game.resolve_checked_asset(disc, entry.archive, entry.entry, archive, entry.bytes,
                                      result);
}

bool Resolve(const runtime::Game& game, psx::IDiscSource& disc, const AssetReplacement& entry,
             Archive& archive, runtime::CheckedAsset& result, std::string& error)
{
    if (entry.archive.empty() || entry.archive != psx::NormalizeDiscPath(entry.archive))
    {
        error = "expected a canonical disc path";
        return false;
    }
    const auto file = disc.Find(entry.archive);
    if (!game.resolve_asset || !file || file->size > kMaxArchive || entry.bytes.empty() ||
        entry.bytes.size() > kMaxPayload)
    {
        error = "unsupported archive or payload size";
        return false;
    }
    if (archive.path != entry.archive)
    {
        archive.path = entry.archive;
        archive.data = disc.ReadFile(entry.archive);
    }
    const auto& data = archive.data;
    const auto& offset = result.offset;
    const auto& size = result.size;
    if (!data || !ResolveRange(game, disc, entry, *data, result) ||
        offset % psx::kSectorSize != 0 || offset > data->size() || size > data->size() - offset ||
        size != entry.bytes.size())
    {
        error = "invalid entry, type or size";
        return false;
    }
    const auto original = std::span(*data).subspan(offset, size);
    if (game.validate_asset && !game.validate_asset(original, entry.bytes))
    {
        error = "unsupported payload change";
        return false;
    }
    if (picosha2::hash256_hex_string(original) != entry.sha256)
    {
        error = "original entry SHA-256 mismatch";
        return false;
    }
    return true;
}

}

bool ReadAssets(const std::filesystem::path& path, std::vector<AssetReplacement>& entries)
{
    constexpr std::size_t kManifestLimit = 512UZ * 1024;
    AssetSource vfs(
        AssetLimits{.max_file_size = std::max(kManifestLimit, kMaxPayload), .max_mounts = 1U});
    if (!vfs.Mount(path, MountPriority::Prepend))
    {
        return false;
    }
    const auto manifest = vfs.ReadAll(kManifest, kManifestLimit);
    if (!manifest || manifest->empty())
    {
        return false;
    }
    const std::string text(manifest->begin(), manifest->end());
    auto sources = ParseSources(text);
    if (sources.empty())
    {
        return false;
    }
    std::vector<AssetReplacement> result;
    std::size_t remaining = kMaxBatchBytes;
    for (auto& source : sources)
    {
        const std::size_t limit = std::min(kMaxPayload, remaining);
        auto bytes = limit > 0 ? vfs.ReadAll(source.file, limit) : std::nullopt;
        if (!bytes || bytes->empty())
        {
            return false;
        }
        remaining -= bytes->size();
        source.target.bytes = std::move(*bytes);
        result.push_back(std::move(source.target));
    }
    entries = std::move(result);
    return true;
}

namespace
{
bool ValidBatch(std::span<const AssetReplacement> entries, std::string& error)
{
    if (entries.empty() || entries.size() > kMaxEntries)
    {
        error = "invalid replacement count";
        return false;
    }
    std::size_t remaining = kMaxBatchBytes;
    for (const auto& entry : entries)
    {
        if (entry.bytes.size() > kMaxPayload || entry.bytes.size() > remaining)
        {
            error = "asset batch exceeds size limit";
            return false;
        }
        remaining -= entry.bytes.size();
    }
    return true;
}
}

bool MountAssets(const runtime::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
                 std::span<const AssetReplacement> entries, std::string& fingerprint,
                 std::string& error)
{
    if (!disc || !ValidBatch(entries, error))
    {
        return false;
    }
    return MountAssets(game, disc, std::vector<AssetReplacement>(entries.begin(), entries.end()),
                       fingerprint, error);
}

bool MountAssets(const runtime::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
                 std::vector<AssetReplacement>&& entries, std::string& fingerprint,
                 std::string& error)
{
    if (!disc || !ValidBatch(entries, error))
    {
        return false;
    }
    std::map<std::pair<std::string_view, std::size_t>, std::size_t> ordered;
    for (std::size_t index = 0; index < entries.size(); ++index)
    {
        const auto& entry = entries[index];
        const auto key = std::pair{std::string_view(entry.archive), entry.entry};
        if (!ordered.emplace(key, index).second)
        {
            error =
                std::format("duplicate replacement for {} entry {}", entry.archive, entry.entry);
            return false;
        }
    }
    Archive archive;
    std::vector<PayloadRange> ranges;
    std::vector<psx::NativeAsset> native;
    std::string identity;
    for (const auto& [key, index] : ordered)
    {
        const auto& entry = entries[index];
        runtime::CheckedAsset result;
        if (!Resolve(game, *disc, entry, archive, result, error))
        {
            error = std::format("{} entry {}: {}", key.first, key.second, error);
            return false;
        }
        native.insert(native.end(), result.native.begin(), result.native.end());
        ranges.push_back({index, result.offset, 0});
        identity += std::format("{}:{}:{}\n", key.first, key.second,
                                picosha2::hash256_hex_string(entry.bytes));
    }
    if (!BindRanges(*disc, entries, ranges))
    {
        error = "overlapping or invalid asset ranges";
        return false;
    }
    fingerprint = picosha2::hash256_hex_string(identity);
    disc = std::make_unique<ArchiveView>(std::move(disc), std::move(entries), std::move(ranges),
                                         std::move(native));
    return true;
}

std::filesystem::path ExecutableDir()
{
    return platform::ExecutableDir();
}

bool IsPortableMode()
{
    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    const std::filesystem::path exe_dir = platform::ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    return platform::ResolveConfigDir(config_name);
}
} // namespace runtime
