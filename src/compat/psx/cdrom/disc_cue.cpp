#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/memory.h"
#include "engine/core/memory/raii.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kModeOffset = 15;
constexpr std::uint8_t kCueMode2 = 2;
constexpr std::array<std::uint8_t, 7> kPrimaryDescriptor = {1, 'C', 'D', '0', '0', '1', 1};
constexpr std::uint32_t kRootRecordOffset = 156;

constexpr std::uint32_t kRecordLba = 2;
constexpr std::uint32_t kRecordSize = 10;
constexpr std::uint32_t kRecordNameLength = 32;
constexpr std::uint32_t kRecordName = 33;
constexpr std::string_view kFilePrefix = "FILE ";
constexpr std::size_t kMaxFindCacheEntries = 4096U;
constexpr std::size_t kPathScratchBytes = 512U;

using File = core::memory::UniqueFile;
using RawSector = std::array<std::uint8_t, kRawSectorSize>;

std::optional<DiscFile> RecordExtent(const std::uint8_t* record,
                                     std::uint32_t total_sectors) noexcept
{
    const DiscFile file{.lba = core::endian::ReadLe32(record + kRecordLba),
                        .size = core::endian::ReadLe32(record + kRecordSize)};
    if (file.lba >= total_sectors ||
        file.size > std::uint64_t{total_sectors - file.lba} * kSectorSize)
    {
        return std::nullopt;
    }
    return file;
}

bool ValidRecord(const std::uint8_t* record, std::uint32_t remaining)
{
    const auto length = record[0];
    return length <= remaining && length > kRecordName &&
           record[kRecordNameLength] <= length - kRecordName;
}

std::string_view RecordNameInto(const std::uint8_t* record, core::memory::Arena& arena) noexcept
{
    const auto* name = reinterpret_cast<const char*>(record + kRecordName);
    return NormalizeDiscPathInto({name, record[kRecordNameLength]}, arena);
}

class CueDiscImage final : public IDiscSource
{
public:
    CueDiscImage(std::filesystem::path image, core::fs::MappedFile mapped, File track,
                 std::uint32_t total_sectors, std::uint32_t stride, DiscCatalog catalog)
        : m_image(std::move(image)), m_mapped(std::move(mapped)), m_track(std::move(track)),
          m_total_sectors(total_sectors), m_stride(stride)
    {
        if (stride == kSectorSize)
        {
            for (const auto& file : catalog.files)
            {
                if (file.raw_xa)
                {
                    m_unavailable.push_back({file.lba, file.size / kXaSectorSize});
                }
            }
        }
    }

    explicit CueDiscImage(std::unique_ptr<IDiscSource> source)
        : m_image(source->Cue()), m_total_sectors(source->TotalSectors()),
          m_source(std::move(source))
    {
    }

    bool Initialize()
    {
        RawSector scratch{};
        const auto raw = SectorView(kVolumeDescriptorLba, scratch);
        if (raw.size() != kRawSectorSize || raw[kModeOffset] != kCueMode2 ||
            !std::ranges::equal(raw.first(kSectorSync.size()), kSectorSync) ||
            std::memcmp(raw.data() + kSectorDataOffset, kPrimaryDescriptor.data(),
                        kPrimaryDescriptor.size()) != 0)
        {
            return false;
        }
        constexpr std::size_t kSubheaderCopyBytes = 4;
        const auto payload = raw.subspan(kRawSectorSize - kXaSectorSize);
        if (m_stride == kXaSectorSize &&
            !std::ranges::equal(payload.first(kSubheaderCopyBytes),
                                payload.subspan(kSubheaderCopyBytes, kSubheaderCopyBytes)))
        {
            return false;
        }
        const auto* root = raw.data() + kSectorDataOffset + kRootRecordOffset;
        m_root_dir = RecordExtent(root, m_total_sectors);
        return ValidRecord(root, kSectorSize - kRootRecordOffset) && m_root_dir &&
               m_root_dir->size != 0U;
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        core::memory::StackArena<kPathScratchBytes> path_arena;
        std::string fallback;
        std::string_view key = NormalizeDiscPathInto(path, path_arena.Get());
        if (key.empty() && !path.empty())
        {
            fallback = NormalizeDiscPath(path);
            key = fallback;
        }
        if (m_stride == kSectorSize && (key.ends_with(".STR") || key.ends_with(".XA")))
        {
            return std::nullopt;
        }
        if (const auto cached = m_find_cache.find(key); cached != m_find_cache.end())
        {
            return cached->second;
        }

        std::optional<DiscFile> at = m_root_dir;
        std::string_view rest = key;
        while (at && !rest.empty())
        {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1U);
        }
        if (m_find_cache.size() < kMaxFindCacheEntries)
        {
            m_find_cache.emplace(fallback.empty() ? std::string(key) : std::move(fallback), at);
        }
        return at;
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        if (lba >= m_total_sectors)
        {
            return {};
        }
        if (m_source)
        {
            return m_source->SectorView(lba, scratch);
        }
        if (Unavailable(lba))
        {
            return {};
        }
        const auto offset = static_cast<std::uint64_t>(lba) * m_stride;
        if (m_mapped.IsOpen())
        {
            const auto data = m_mapped.Bytes().subspan(static_cast<std::size_t>(offset), m_stride);
            if (m_stride == kRawSectorSize)
            {
                return data;
            }
            ComposeSector(lba, data, scratch.data());
            return scratch;
        }
        if (!core::fs::SeekFile(m_track.get(), static_cast<std::int64_t>(offset)))
        {
            return {};
        }
        if (m_stride == kRawSectorSize)
        {
            if (std::fread(scratch.data(), m_stride, 1U, m_track.get()) != 1U)
            {
                return {};
            }
            return scratch;
        }
        std::array<std::uint8_t, kXaSectorSize> payload{};
        if (std::fread(payload.data(), m_stride, 1U, m_track.get()) != 1U)
        {
            return {};
        }
        ComposeSector(lba, std::span(payload).first(m_stride), scratch.data());
        return scratch;
    }

    bool ReadSectorsPayload(std::uint32_t start_lba, std::span<std::uint8_t> out) override
    {
        if (out.empty())
        {
            return true;
        }
        if (m_source)
        {
            return m_source->ReadSectorsPayload(start_lba, out);
        }
        const std::uint64_t sectors = (out.size() + (kSectorSize - 1U)) / kSectorSize;
        if (start_lba >= m_total_sectors || sectors > (m_total_sectors - start_lba))
        {
            return false;
        }
        if (!m_unavailable.empty())
        {
            for (std::uint64_t s = 0U; s < sectors; ++s)
            {
                if (Unavailable(start_lba + static_cast<std::uint32_t>(s)))
                {
                    return false;
                }
            }
        }
        if (m_mapped.IsOpen())
        {
            const auto bytes = m_mapped.Bytes();
            const std::uint64_t base_off = static_cast<std::uint64_t>(start_lba) * m_stride;
            if (m_stride == kSectorSize)
            {
                std::memcpy(out.data(), bytes.data() + base_off, out.size());
                return true;
            }
            const std::size_t payload_off =
                (m_stride == kRawSectorSize) ? kSectorDataOffset : (kSectorDataOffset - 16U);
            std::size_t written = 0U;
            for (std::uint64_t s = 0U; s < sectors; ++s)
            {
                const std::size_t chunk = std::min<std::size_t>(kSectorSize, out.size() - written);
                const std::size_t src_off =
                    static_cast<std::size_t>(base_off + (s * m_stride)) + payload_off;
                std::memcpy(out.data() + written, bytes.data() + src_off, chunk);
                written += chunk;
            }
            return true;
        }
        if (m_stride == kSectorSize && m_track != nullptr)
        {
            const auto base_off = static_cast<std::int64_t>(start_lba) * kSectorSize;
            return core::fs::SeekFile(m_track.get(), base_off) &&
                   std::fread(out.data(), 1U, out.size(), m_track.get()) == out.size();
        }
        return IDiscSource::ReadSectorsPayload(start_lba, out);
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr)
        {
            return false;
        }
        const std::span<std::uint8_t, kRawSectorSize> out(raw, kRawSectorSize);
        const std::span<const std::uint8_t> view = SectorView(lba, out);
        if (view.size() != kRawSectorSize)
        {
            return false;
        }
        if (view.data() != raw)
        {
            core::memory::MemoryCopy(raw, view.data(), kRawSectorSize);
        }
        return true;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_image; }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_total_sectors; }

    [[nodiscard]] std::string Describe() const override
    {
        return m_source ? m_source->Describe() : "disc image " + m_image.string();
    }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector scratch{};
        core::memory::StackArena<kPathScratchBytes> entry_arena;
        auto remaining = directory.size;
        for (auto lba = directory.lba; remaining != 0U; ++lba)
        {
            const auto raw = SectorView(lba, scratch);
            if (raw.empty())
            {
                return std::nullopt;
            }

            const auto bytes = std::min(remaining, kSectorSize);
            remaining -= bytes;
            const std::uint8_t* records = raw.data() + kSectorDataOffset;
            for (std::uint32_t pos = 0; pos < bytes && records[pos] != 0; pos += records[pos])
            {
                if (!ValidRecord(records + pos, bytes - pos))
                {
                    return std::nullopt;
                }
                core::memory::ArenaScope scope(entry_arena.Get());
                if (RecordNameInto(records + pos, entry_arena.Get()) == name)
                {
                    return RecordExtent(records + pos, m_total_sectors);
                }
            }
        }
        return std::nullopt;
    }

    std::filesystem::path m_image;
    core::fs::MappedFile m_mapped;
    File m_track;

    struct Extent
    {
        std::uint32_t start;
        std::uint32_t sectors;
    };

    [[nodiscard]] bool Unavailable(std::uint32_t lba) const
    {
        const auto next = std::ranges::upper_bound(m_unavailable, lba, {}, &Extent::start);
        if (next == m_unavailable.begin())
        {
            return false;
        }
        const auto& extent = *std::prev(next);
        return lba - extent.start < extent.sectors;
    }

    std::uint32_t m_total_sectors = 0;
    std::uint32_t m_stride = kRawSectorSize;
    std::vector<Extent> m_unavailable;
    std::unique_ptr<IDiscSource> m_source;
    std::optional<DiscFile> m_root_dir;
    core::memory::StringMap<std::optional<DiscFile>> m_find_cache;
};

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue)
{
    constexpr std::uintmax_t kMaxCueBytes = std::uintmax_t{64} * 1024U;
    std::error_code ec;
    if (std::filesystem::file_size(cue, ec) > kMaxCueBytes || ec)
    {
        return std::nullopt;
    }
    const auto bytes = core::fs::ReadFileBytes(cue);
    if (!bytes || std::ranges::find(*bytes, 0U) != bytes->end())
    {
        return std::nullopt;
    }
    const std::string text(bytes->begin(), bytes->end());
    for (const std::string_view line : core::string::SplitTrimmed(text, '\n'))
    {
        if (!core::string::StartsWithIgnoreCaseAscii(line, kFilePrefix))
        {
            continue;
        }
        const std::size_t open = line.find('"');
        const std::size_t close =
            open == std::string_view::npos ? std::string_view::npos : line.find('"', open + 1);
        if (close == std::string_view::npos)
        {
            return std::nullopt;
        }
        return cue.parent_path() / std::string(line.substr(open + 1, close - open - 1));
    }
    return std::nullopt;
}

std::unique_ptr<IDiscSource> OpenTrack(const std::filesystem::path& image,
                                       const std::filesystem::path& bin,
                                       std::uint32_t stride = kRawSectorSize,
                                       DiscCatalog catalog = {})
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(bin, ec);
    const auto sectors = bytes / stride;
    if (ec || bytes % stride != 0U || sectors <= kVolumeDescriptorLba ||
        sectors > std::numeric_limits<std::uint32_t>::max())
    {
        return nullptr;
    }

    core::fs::MappedFile mapped = core::fs::MappedFile::Open(bin, /*sequential=*/true);
    File track;
    if (mapped.IsOpen() && mapped.Size() != bytes)
    {
        return nullptr;
    }
    if (!mapped.IsOpen())
    {
        track = core::fs::OpenFile(bin, "rb");
        if (!track)
        {
            return nullptr;
        }
    }
    auto disc =
        std::make_unique<CueDiscImage>(image, std::move(mapped), std::move(track),
                                       static_cast<std::uint32_t>(sectors), stride, catalog);
    if (!disc->Initialize())
    {
        return nullptr;
    }
    return disc;
}

}

std::unique_ptr<IDiscSource> OpenSectorImage(std::unique_ptr<IDiscSource> source)
{
    if (!source)
    {
        return nullptr;
    }
    auto disc = std::make_unique<CueDiscImage>(std::move(source));
    if (!disc->Initialize())
    {
        return nullptr;
    }
    return disc;
}

std::unique_ptr<IDiscSource> OpenDiscImage(const std::filesystem::path& path, DiscCatalog catalog)
{
    const auto bin = FirstTrackFile(path);
    for (const auto stride : {kRawSectorSize, kXaSectorSize, kSectorSize})
    {
        if (auto disc = OpenTrack(path, bin ? *bin : path, stride, catalog))
        {
            if (stride == kSectorSize)
            {
                core::Log::Warn("disc", "2048-byte ISO has no XA headers or CD audio. Streamed "
                                        "audio and movies are unavailable.");
            }
            return disc;
        }
    }
    return nullptr;
}

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue)
{
    const auto bin = FirstTrackFile(cue);
    return bin ? OpenTrack(cue, *bin) : nullptr;
}

std::unique_ptr<IDiscSource> OpenBinImage(const std::filesystem::path& bin)
{
    return OpenTrack(bin, bin);
}

}
