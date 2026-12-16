#include "engine/asset_mount.h"

#include "console/cdrom/disc.h"

#include "engine/asset_source.h"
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

namespace engine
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

struct VirtualArchive
{
    std::string path;
    std::uint32_t orig_lba = 0U;
    std::uint32_t virtual_lba = 0U;
    std::vector<std::uint8_t> bytes;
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
                std::vector<PayloadRange> ranges, std::vector<VirtualArchive> virtual_archives,
                const machine::NativeHookSeamOps* native_hooks)
        : m_source(std::move(source)), m_entries(std::move(entries)), m_ranges(std::move(ranges)),
          m_virtual(std::move(virtual_archives)), m_native_hooks(native_hooks)
    {
        for (const auto& va : m_virtual)
        {
            const auto sectors = static_cast<std::uint32_t>(va.bytes.size() / psx::kSectorSize);
            m_virtual_end_lba = std::max(m_virtual_end_lba, va.virtual_lba + sectors);
        }
    }

    ~ArchiveView() override
    {
        if (m_slot_lbas_bound && m_native_hooks != nullptr &&
            m_native_hooks->clear_emi_slot_lbas != nullptr)
        {
            m_native_hooks->clear_emi_slot_lbas();
        }
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (!m_virtual.empty())
        {
            const std::string canonical = psx::NormalizeDiscPath(path);
            for (const auto& va : m_virtual)
            {
                if (va.path == canonical)
                {
                    return psx::DiscFile{
                        .lba = va.virtual_lba,
                        .size = static_cast<std::uint32_t>(va.bytes.size()),
                    };
                }
            }
        }
        return m_source->Find(path);
    }

    std::optional<psx::DiscFile> TimingExtent(std::string_view path) override
    {
        return m_source->TimingExtent(path);
    }

    [[nodiscard]] std::string_view DataSerial() const override { return m_source->DataSerial(); }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_source->Cue(); }

    [[nodiscard]] std::uint32_t TotalSectors() const override
    {
        return std::max(m_source->TotalSectors(), m_virtual_end_lba);
    }

    [[nodiscard]] psx::DiscCacheStats CacheStats() const override { return m_source->CacheStats(); }

    [[nodiscard]] std::string Describe() const override { return m_source->Describe(); }

    void BindSlotLbas(std::span<const std::uint32_t> slots) override
    {
        if (m_virtual.empty())
        {
            m_source->BindSlotLbas(slots);
            m_valid = BindRanges(*m_source, m_entries, m_ranges);
            return;
        }
        std::vector<std::uint32_t> patched(slots.begin(), slots.end());
        ClearBoundSlotLbas();
        for (std::size_t i = 0U; i < patched.size(); ++i)
        {
            RemapSlot(static_cast<std::uint32_t>(i), patched[i]);
        }
        m_source->BindSlotLbas(patched);
        m_valid = BindRanges(*m_source, m_entries, m_ranges);
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, psx::kRawSectorSize> scratch) override
    {
        if (!m_valid)
        {
            return {};
        }
        if (const auto v_payload = VirtualSectorPayload(lba); !v_payload.empty())
        {
            psx::ComposeSector(lba, v_payload, scratch.data());
            return scratch;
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
        if (!m_valid || raw == nullptr)
        {
            return false;
        }
        if (const auto v_payload = VirtualSectorPayload(lba); !v_payload.empty())
        {
            psx::ComposeSector(lba, v_payload, raw);
            return true;
        }
        if (!m_source->ReadSector(lba, raw))
        {
            return false;
        }
        std::ranges::copy(Replacement(lba), raw + psx::kSectorDataOffset);
        return true;
    }

private:
    void ClearBoundSlotLbas() const noexcept
    {
        if (m_native_hooks != nullptr && m_native_hooks->clear_emi_slot_lbas != nullptr)
        {
            m_native_hooks->clear_emi_slot_lbas();
        }
    }

    void RemapSlot(std::uint32_t slot, std::uint32_t& lba) noexcept
    {
        for (const auto& va : m_virtual)
        {
            if (lba != va.orig_lba)
            {
                continue;
            }
            lba = va.virtual_lba;
            if (m_native_hooks != nullptr && m_native_hooks->set_emi_slot_lba != nullptr)
            {
                m_native_hooks->set_emi_slot_lba(slot, va.virtual_lba);
                m_slot_lbas_bound = true;
            }
            return;
        }
    }

    [[nodiscard]] std::span<const std::uint8_t> VirtualSectorPayload(std::uint32_t lba) const
    {
        for (const auto& va : m_virtual)
        {
            const auto sectors = static_cast<std::uint32_t>(va.bytes.size() / psx::kSectorSize);
            if (lba >= va.virtual_lba && lba - va.virtual_lba < sectors)
            {
                const auto offset =
                    static_cast<std::size_t>(lba - va.virtual_lba) * psx::kSectorSize;
                return std::span(va.bytes).subspan(offset, psx::kSectorSize);
            }
        }
        return {};
    }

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
    std::vector<VirtualArchive> m_virtual;
    const machine::NativeHookSeamOps* m_native_hooks = nullptr;
    std::uint32_t m_virtual_end_lba = 0U;
    bool m_slot_lbas_bound = false;
    bool m_valid = true;
};

struct Archive
{
    std::string_view path;
    std::uint32_t lba = 0U;
    std::optional<std::vector<std::uint8_t>> data;
};

bool Resolve(const machine::Game& game, psx::IDiscSource& disc, const AssetReplacement& entry,
             Archive& archive, std::uint32_t& offset, std::uint32_t& orig_size, std::string& error)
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
        archive.lba = file->lba;
        archive.data = disc.ReadFile(entry.archive);
    }
    const auto& data = archive.data;
    orig_size = 0U;
    const bool allow_resize = game.build_virtual_archive != nullptr;
    if (!data || !game.resolve_asset(entry.archive, entry.entry, *data, offset, orig_size) ||
        offset % psx::kSectorSize != 0 || offset > data->size() ||
        orig_size > data->size() - offset || (!allow_resize && orig_size != entry.bytes.size()))
    {
        error = "invalid entry, type or size";
        return false;
    }
    if (picosha2::hash256_hex_string(std::span(*data).subspan(offset, orig_size)) != entry.sha256)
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

bool ValidateAssetReplacement(const machine::Game& game, psx::IDiscSource& disc,
                              const AssetReplacement& entry, std::string& error)
{
    std::uint32_t offset = 0;
    std::uint32_t orig_size = 0;
    Archive archive;
    return Resolve(game, disc, entry, archive, offset, orig_size, error);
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

bool MountAssets(const machine::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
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

struct ArchiveBatch
{
    std::uint32_t orig_lba = 0U;
    std::vector<std::uint8_t> base_bytes;
    std::vector<PayloadRange> in_place;
    std::vector<machine::ArchiveEntryOverride> overrides;
    bool needs_virtual = false;
};

bool CollectArchiveBatches(
    const machine::Game& game, psx::IDiscSource& disc, std::span<const AssetReplacement> entries,
    const std::map<std::pair<std::string_view, std::size_t>, std::size_t>& ordered,
    std::map<std::string_view, ArchiveBatch>& batches, std::string& identity, std::string& error)
{
    Archive archive;
    for (const auto& [key, index] : ordered)
    {
        const auto& entry = entries[index];
        std::uint32_t offset = 0U;
        std::uint32_t orig_size = 0U;
        if (!Resolve(game, disc, entry, archive, offset, orig_size, error))
        {
            error = std::format("{} entry {}: {}", key.first, key.second, error);
            return false;
        }
        auto& batch = batches[key.first];
        if (batch.base_bytes.empty() && archive.data)
        {
            batch.orig_lba = archive.lba;
            batch.base_bytes = *archive.data;
        }
        batch.in_place.push_back({index, offset, 0U});
        batch.overrides.push_back({.entry = entry.entry, .bytes = entry.bytes});
        batch.needs_virtual = batch.needs_virtual || (entry.bytes.size() != orig_size);
        identity += std::format("{}:{}:{}\n", key.first, key.second,
                                picosha2::hash256_hex_string(entry.bytes));
    }
    return true;
}

bool SynthesizeArchiveMounts(const machine::Game& game, std::uint32_t total_sectors,
                             std::map<std::string_view, ArchiveBatch>& batches,
                             std::vector<PayloadRange>& ranges,
                             std::vector<VirtualArchive>& virtual_archives, std::string& error)
{
    std::uint32_t next_virtual_lba = total_sectors;
    for (auto& [path, batch] : batches)
    {
        if (!batch.needs_virtual)
        {
            ranges.insert(ranges.end(), batch.in_place.begin(), batch.in_place.end());
            continue;
        }
        std::vector<std::uint8_t> vemi_bytes;
        if (game.build_virtual_archive == nullptr ||
            !game.build_virtual_archive(batch.base_bytes, batch.overrides, vemi_bytes, error))
        {
            error = std::format("{}: {}", path, error.empty() ? "VEMI build failed" : error);
            return false;
        }
        const auto sectors = static_cast<std::uint32_t>(vemi_bytes.size() / psx::kSectorSize);
        if (next_virtual_lba == 0U || next_virtual_lba >= psx::kCdLbaLimit ||
            sectors > psx::kCdLbaLimit - next_virtual_lba)
        {
            error = std::format("{}: VEMI archive exceeds the CD seek address range", path);
            return false;
        }
        virtual_archives.push_back(VirtualArchive{
            .path = std::string(path),
            .orig_lba = batch.orig_lba,
            .virtual_lba = next_virtual_lba,
            .bytes = std::move(vemi_bytes),
        });
        next_virtual_lba += sectors;
    }
    return true;
}

bool BuildArchiveMounts(
    const machine::Game& game, psx::IDiscSource& disc, std::span<const AssetReplacement> entries,
    const std::map<std::pair<std::string_view, std::size_t>, std::size_t>& ordered,
    std::vector<PayloadRange>& ranges, std::vector<VirtualArchive>& virtual_archives,
    std::string& identity, std::string& error)
{
    std::map<std::string_view, ArchiveBatch> batches;
    return CollectArchiveBatches(game, disc, entries, ordered, batches, identity, error) &&
           SynthesizeArchiveMounts(game, disc.TotalSectors(), batches, ranges, virtual_archives,
                                   error);
}

bool MountAssets(const machine::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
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
    std::vector<PayloadRange> ranges;
    std::vector<VirtualArchive> virtual_archives;
    std::string identity;
    if (!BuildArchiveMounts(game, *disc, entries, ordered, ranges, virtual_archives, identity,
                            error))
    {
        return false;
    }
    if (!BindRanges(*disc, entries, ranges))
    {
        error = "overlapping or invalid asset ranges";
        return false;
    }
    fingerprint = picosha2::hash256_hex_string(identity);
    disc = std::make_unique<ArchiveView>(std::move(disc), std::move(entries), std::move(ranges),
                                         std::move(virtual_archives), game.native_hooks);
    return true;
}
}
