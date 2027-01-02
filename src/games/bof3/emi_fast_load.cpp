#include "compat/psx/bus/address_space.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/cache_pool.h"
#include "engine/platform/os/cpu.h"
#include "games/bof3/emi.h"
#include "games/bof3/hooks.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

extern "C"
{
#include "area/area.h"
#include "audio/audio.h"
#include "audio/bank.h"
#include "compat/psx/psyq/libcd.h"
#include "engine/slus/slus.h"
#include "games/bof3/port.h"
#include "hooks/overlay.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "slus/sound.h" // NOLINT(misc-include-cleaner)
#include "sys/cd.h"
#include "sys/cd_format.h"
#include "sys/emi.h"
#include "sys/lz77.h"

#include <libgpu.h>
#include <libsnd.h>
#include <libspu.h>
#include <match/bss_aliases.h>
#include <platform/mem.h>
}

namespace
{
constexpr std::size_t kEmiMagicOffset = 8U;
constexpr std::size_t kEmiTocRowBytes = 16U;
constexpr std::size_t kEmiOffLoadArg = 4U;
constexpr std::size_t kEmiOffFirstWord = 8U;
constexpr std::size_t kEmiOffType = 12U;
constexpr std::size_t kMaxCacheBytesDefault = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCacheBytesMedium = 32ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCacheBytesLow = 16ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCacheEntriesDefault = 512U;
constexpr std::size_t kMaxCacheEntriesMedium = 256U;
constexpr std::size_t kMaxCacheEntriesLow = 128U;

struct CacheBudget
{
    std::size_t max_bytes = kMaxCacheBytesDefault;
    std::size_t max_entries = kMaxCacheEntriesDefault;
};

[[nodiscard]] CacheBudget CurrentCacheBudget() noexcept
{
    const std::size_t scale = core::math::SystemRamCacheTierScale(core::os::SystemRamMiB());
    if (scale == 1U)
    {
        return {kMaxCacheBytesLow, kMaxCacheEntriesLow};
    }
    if (scale == 2U)
    {
        return {kMaxCacheBytesMedium, kMaxCacheEntriesMedium};
    }
    return {kMaxCacheBytesDefault, kMaxCacheEntriesDefault};
}

constexpr std::size_t kMaxVramTileX = 0x3E9U;
constexpr std::size_t kMaxVramTileY = 0x1F5U;
constexpr std::int16_t kVramTileDim = 0x20;
constexpr std::uint32_t kLz77BaseDistance = 0x800U;
constexpr std::uint32_t kLz77LiteralBase = 0x20U;
constexpr std::size_t kLz77ShortLiteralLen = 16U;
constexpr std::size_t kLz77ShortMatchLen = 15U;
constexpr std::size_t kLz77MinMatchLen = 3U;
constexpr std::uint32_t kLz77DistShift = 3U;
constexpr std::uint32_t kVramTypeShift = 24U;
constexpr std::uint32_t kVramRowShift = 16U;
constexpr std::uint32_t kVramCountShift = 8U;
constexpr std::uint32_t kVramTypeMask = 0x3FU;
constexpr std::uint32_t kVramRowMask = 0x1FU;
constexpr std::uint32_t kVramTileRowMask = 0x3FU;
constexpr std::uint32_t kVramTileShift = 5U;
constexpr std::uint8_t kAudioOnlyFlag = 0x20U;
constexpr std::uint8_t kPendingSeqFlag = 0x40U;
constexpr std::uint8_t kEmptyRingState = 0xFFU;
constexpr std::uint8_t kEmiStateFinishing = 2U;
[[maybe_unused]] constexpr std::uint8_t kEmiStateReady = 3U;
constexpr std::uint64_t kHashMixGolden = 0x9E3779B97F4A7C15ULL;
constexpr unsigned kHashEntryShift = 17U;
constexpr unsigned kHashSizeShift = 9U;
constexpr std::uint16_t kBankFlagSeqLoaded = 2U;
constexpr std::uint8_t kSeqVolume = 100U;
constexpr short kSepVoiceCount = 4;

struct CacheKey
{
    std::uint32_t archive_lba = 0U;
    std::uint32_t entry_index = 0U;
    std::uint32_t compressed_size = 0U;
    std::uint64_t content_hash = 0U;
    std::uint64_t epoch = 0U;

    bool operator==(const CacheKey& other) const noexcept = default;
};

struct CacheKeyHash
{
    std::size_t operator()(const CacheKey& k) const noexcept
    {
        auto h = static_cast<std::size_t>(k.content_hash);
        h ^= static_cast<std::size_t>(k.epoch) * kHashMixGolden;
        h ^= (static_cast<std::size_t>(k.archive_lba) << 1U);
        h ^= (static_cast<std::size_t>(k.entry_index) << kHashEntryShift);
        h ^= (static_cast<std::size_t>(k.compressed_size) << kHashSizeShift);
        return h;
    }
};

struct DecodedArchive
{
    CacheKey key{};
    std::vector<std::uint8_t> bytes;
};

class DecodedArchiveCache
{
public:
    void Clear() noexcept
    {
        m_index.clear();
        m_pool.Clear();
        m_bytes = 0U;
    }

    void SyncEpoch(std::uint64_t epoch) noexcept
    {
        if (m_epoch != epoch)
        {
            Clear();
            m_epoch = epoch;
        }
    }

    [[nodiscard]] const std::vector<std::uint8_t>* Find(const CacheKey& key)
    {
        const auto it = m_index.find(key);
        if (it == m_index.end())
        {
            return nullptr;
        }
        m_pool.Touch(it->second);
        return &m_pool.At(it->second).bytes;
    }

    void Put(const CacheKey& key, std::vector<std::uint8_t> decoded)
    {
        const CacheBudget budget = CurrentCacheBudget();
        if (decoded.size() > budget.max_bytes)
        {
            return;
        }
        if (const auto existing = m_index.find(key); existing != m_index.end())
        {
            m_pool.Touch(existing->second);
            return;
        }
        while (!m_pool.Empty() &&
               (m_bytes + decoded.size() > budget.max_bytes || m_pool.Size() >= budget.max_entries))
        {
            const std::uint32_t victim = m_pool.SelectVictim();
            if (victim == core::cache::CachePool<DecodedArchive>::kInvalid)
            {
                break;
            }
            const DecodedArchive& evicted = m_pool.At(victim);
            m_bytes -= evicted.bytes.size();
            m_index.erase(evicted.key);
            m_pool.Erase(victim);
        }
        const std::size_t byte_count = decoded.size();
        const std::uint32_t id = m_pool.EmplaceFront(DecodedArchive{key, std::move(decoded)});
        m_index.emplace(key, id);
        m_bytes += byte_count;
    }

    void Put(const CacheKey& key, std::span<const std::uint8_t> decoded)
    {
        Put(key, std::vector<std::uint8_t>(decoded.begin(), decoded.end()));
    }

private:
    std::uint64_t m_epoch = 0ULL;
    std::size_t m_bytes = 0U;
    core::cache::CachePool<DecodedArchive> m_pool;
    ankerl::unordered_dense::map<CacheKey, std::uint32_t, CacheKeyHash> m_index;
};

DecodedArchiveCache s_cache;
bof3::FastEmiStats s_stats;

struct ParsedEntry
{
    std::uint32_t size = 0U;
    std::uint32_t load_arg = 0U;
    std::uint32_t first_word = 0U;
    std::uint16_t type = 0U;
    std::uint32_t start_lba = 0U;
};

bool IsKnownEntryType(std::uint16_t type) noexcept
{
    switch (type)
    {
    case EMI_ENTRY_COPY:
    case EMI_ENTRY_PACKED:
    case EMI_ENTRY_QUEUED:
    case EMI_ENTRY_GRAPHICS:
    case EMI_ENTRY_VAB_HEADER:
    case EMI_ENTRY_VAB_BODY:
    case EMI_ENTRY_SE:
    case EMI_ENTRY_SEQUENCE_COPY:
    case EMI_ENTRY_SEQUENCE:
        return true;
    default:
        return false;
    }
}

bool IsGuestRamRange(std::uint32_t addr, std::size_t size) noexcept
{
    constexpr std::uint64_t kRamStart = psx::kRamBase;
    constexpr std::uint64_t kRamEnd = kRamStart + psx::kRamSize;
    const std::uint64_t start = addr;
    return start >= kRamStart && start <= kRamEnd && size <= (kRamEnd - start);
}

std::size_t GuestRamCapacityFrom(std::uint32_t addr) noexcept
{
    constexpr std::uint64_t kRamStart = psx::kRamBase;
    constexpr std::uint64_t kRamEnd = kRamStart + psx::kRamSize;
    const std::uint64_t start = addr;
    if (start < kRamStart || start >= kRamEnd)
    {
        return 0U;
    }
    return static_cast<std::size_t>(kRamEnd - start);
}

bool ReadSectorPayload(psx::IDiscSource& disc, std::uint32_t lba,
                       std::array<std::uint8_t, psx::kRawSectorSize>& raw,
                       std::span<std::uint8_t> out, std::size_t copy_bytes)
{
    const auto view = disc.SectorView(lba, raw);
    if (view.size() < psx::kSectorDataOffset + psx::kSectorSize)
    {
        return false;
    }
    const auto payload = view.subspan(psx::kSectorDataOffset, psx::kSectorSize);
    std::memcpy(out.data(), payload.data(), copy_bytes);
    return true;
}

struct PayloadSlice
{
    std::size_t offset = 0U;
    std::size_t size = 0U;
};

struct PayloadSlab
{
    std::vector<std::uint8_t> bytes;
    std::vector<PayloadSlice> slices;

    [[nodiscard]] std::span<const std::uint8_t> At(std::size_t idx) const noexcept
    {
        const PayloadSlice s = slices[idx];
        return std::span<const std::uint8_t>(bytes).subspan(s.offset, s.size);
    }
};

std::size_t EntryPayloadBytes(const ParsedEntry& entry, bool sector_aligned) noexcept
{
    const std::uint64_t sector_count =
        (static_cast<std::uint64_t>(entry.size) + (psx::kSectorSize - 1U)) / psx::kSectorSize;
    return sector_aligned ? (static_cast<std::size_t>(sector_count) * psx::kSectorSize)
                          : entry.size;
}

bool ParseAndValidateToc(std::span<const std::uint8_t> toc_sector, std::uint32_t archive_lba,
                         std::vector<ParsedEntry>& entries)
{
    entries.clear();
    if (toc_sector.size() < psx::kSectorSize)
    {
        return false;
    }
    const std::string_view tag(reinterpret_cast<const char*>(toc_sector.data() + kEmiMagicOffset),
                               EMI_MAGIC_SIZE);
    const std::string_view expected(g_EmiHeaderTag, EMI_MAGIC_SIZE);
    if (tag != expected)
    {
        return false;
    }
    const std::uint32_t count = core::endian::ReadLe32(toc_sector.data());
    if (count == 0U || count >= EMI_ARCHIVE_SLOT_COUNT)
    {
        return false;
    }
    entries.reserve(count);
    std::uint32_t next_lba = archive_lba + 1U;
    for (std::uint32_t i = 1U; i <= count; ++i)
    {
        const std::uint8_t* row =
            toc_sector.data() + (static_cast<std::size_t>(i) * kEmiTocRowBytes);
        ParsedEntry entry{};
        entry.size = core::endian::ReadLe32(row);
        entry.load_arg = core::endian::ReadLe32(row + kEmiOffLoadArg);
        entry.first_word = core::endian::ReadLe32(row + kEmiOffFirstWord);
        entry.type = core::endian::ReadLe16(row + kEmiOffType);
        entry.start_lba = next_lba;
        constexpr std::uint32_t kMaxEmiEntryBytes = 4U * 1024U * 1024U;
        if (!IsKnownEntryType(entry.type) || entry.size > kMaxEmiEntryBytes)
        {
            entries.clear();
            return false;
        }
        entries.push_back(entry);
        const std::uint64_t sectors =
            (static_cast<std::uint64_t>(entry.size) + (psx::kSectorSize - 1U)) / psx::kSectorSize;
        if (sectors > std::numeric_limits<std::uint32_t>::max() - next_lba)
        {
            entries.clear();
            return false;
        }
        next_lba += static_cast<std::uint32_t>(sectors);
    }
    return true;
}

bool IsPackedEntry(std::uint16_t type) noexcept
{
    return type == EMI_ENTRY_PACKED || type == EMI_ENTRY_QUEUED;
}

bool IsValidEntryDestination(const ParsedEntry& entry) noexcept
{
    switch (entry.type)
    {
    case EMI_ENTRY_COPY:
        return IsGuestRamRange(entry.load_arg, entry.size);
    case EMI_ENTRY_PACKED:
    case EMI_ENTRY_QUEUED:
        return GuestRamCapacityFrom(entry.load_arg) > 0U;
    case EMI_ENTRY_VAB_HEADER:
        return entry.load_arg < SND_BANK_COUNT;
    case EMI_ENTRY_SE:
        return entry.size <= SND_SE_BANK_BYTES;
    default:
        return true;
    }
}

bool HasValidLz77Header(std::span<const std::uint8_t> bytes) noexcept
{
    return bytes.size() >= LZ77_HEADER_SIZE &&
           core::endian::ReadLe16(bytes.data() + LZ77_MARKER_OFFSET) == LZ77_MARKER;
}

bool PrefetchAndValidateEntries(psx::IDiscSource& disc, std::span<const ParsedEntry> entries,
                                PayloadSlab& slab)
{
    constexpr std::uint32_t kMaxEmiEntryBytes = 4U * 1024U * 1024U;
    slab.bytes.clear();
    slab.slices.clear();
    slab.slices.reserve(entries.size());

    std::size_t total_slab_bytes = 0U;
    std::size_t active_entries = 0U;
    for (const ParsedEntry& entry : entries)
    {
        if ((g_EmiStreamFlags & kAudioOnlyFlag) != 0U && entry.type < EMI_ENTRY_VAB_HEADER)
        {
            break;
        }
        if (entry.size > kMaxEmiEntryBytes || !IsValidEntryDestination(entry))
        {
            return false;
        }
        const bool sector_aligned =
            entry.type == EMI_ENTRY_GRAPHICS || entry.type == EMI_ENTRY_VAB_BODY;
        const std::size_t entry_bytes = EntryPayloadBytes(entry, sector_aligned);
        slab.slices.push_back(PayloadSlice{total_slab_bytes, entry_bytes});
        total_slab_bytes += entry_bytes;
        ++active_entries;
    }

    slab.bytes.resize(total_slab_bytes);
    for (std::size_t i = 0U; i < active_entries; ++i)
    {
        const ParsedEntry& entry = entries[i];
        const PayloadSlice slice = slab.slices[i];
        const std::span<std::uint8_t> dst(slab.bytes.data() + slice.offset, slice.size);
        if (!disc.ReadSectorsPayload(entry.start_lba, dst))
        {
            return false;
        }
        if (IsPackedEntry(entry.type) && !HasValidLz77Header(dst))
        {
            return false;
        }
    }
    return true;
}

void ApplyCopyEntry(const ParsedEntry& entry, std::span<const std::uint8_t> payload)
{
    g_EmiStep = 0U;
    std::uint8_t* dest = MEM_PTR(std::uint8_t, entry.load_arg);
    if (entry.size > 0U)
    {
        std::memcpy(dest, payload.data(), entry.size);
    }
    if (HOOK_EMI_LOAD_ENTRY(entry.load_arg, entry.first_word, entry.size) != 0)
    {
        return;
    }
    if (entry.size > psx::kSectorSize)
    {
        g_EmiStep = 1U;
        (void)HOOK_EMI_LOAD_ENTRY(entry.load_arg, entry.first_word, psx::kSectorSize);
    }
    g_EmiBytesLeft = 0U;
}

struct DecodedPackedPayload
{
    std::vector<std::uint8_t> bytes;
    std::uint64_t content_hash = 0U;
    bool has_hash = false;
    bool valid = false;
};

bool ApplyPackedEntry(const ParsedEntry& entry, std::uint32_t archive_lba, std::uint32_t slot,
                      std::span<const std::uint8_t> payload, std::uint64_t epoch,
                      DecodedPackedPayload* predecoded)
{
    std::uint8_t* dest = MEM_PTR(std::uint8_t, entry.load_arg);
    const std::size_t cap = GuestRamCapacityFrom(entry.load_arg);
    const bool use_cache = psx::IsAssetCacheEnabled();
    CacheKey key{};
    if (use_cache)
    {
        const std::uint64_t hash = (predecoded != nullptr && predecoded->has_hash)
                                       ? predecoded->content_hash
                                       : core::hash::Fnv1a64(payload);
        key = CacheKey{archive_lba, slot, entry.size, hash, epoch};
        if (const std::vector<std::uint8_t>* hit = s_cache.Find(key))
        {
            if (hit->size() > cap)
            {
                return false;
            }
            if (!hit->empty())
            {
                std::memcpy(dest, hit->data(), hit->size());
            }
            ++s_stats.cache_hits;
            return true;
        }
        ++s_stats.cache_misses;
    }
    if (predecoded != nullptr && predecoded->valid)
    {
        if (predecoded->bytes.size() > cap)
        {
            return false;
        }
        if (!predecoded->bytes.empty())
        {
            std::memcpy(dest, predecoded->bytes.data(), predecoded->bytes.size());
        }
        ++s_stats.lz77_decodes;
        if (use_cache)
        {
            s_cache.Put(key, std::move(predecoded->bytes));
        }
        return true;
    }
    std::size_t written = 0U;
    if (!bof3::DecodeEmiLz77(payload, dest, cap, &written))
    {
        return false;
    }
    ++s_stats.lz77_decodes;
    if (use_cache)
    {
        s_cache.Put(key, std::span<const std::uint8_t>(dest, written));
    }
    return true;
}

constexpr std::size_t kTileRowBytes = static_cast<std::size_t>(kVramTileDim) * 2U;
constexpr std::size_t kMaxCoalesceTiles = 8U;
using TileStripWords =
    std::array<std::uint32_t, (kMaxCoalesceTiles * psx::kSectorSize) / sizeof(std::uint32_t)>;

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
GraphicsTileCoords(std::uint8_t vram_type, std::uint8_t step, std::uint8_t row) noexcept
{
    const std::uint32_t desc = ((static_cast<std::uint32_t>(step) + vram_type) << kVramTypeShift) |
                               (static_cast<std::uint32_t>(row) << kVramRowShift);
    const auto tx = static_cast<std::uint32_t>((desc >> kVramTypeShift) & 0xFFU) << kVramTileShift;
    const auto ty = static_cast<std::uint32_t>((desc >> kVramRowShift) & kVramTileRowMask)
                    << kVramTileShift;
    return {tx, ty};
}

void UploadGraphicsStrip(std::span<const std::uint8_t> payload, std::size_t sector_offset,
                         std::size_t run, std::uint32_t base_x, std::uint32_t base_y,
                         TileStripWords& strip_words)
{
    if (run == 1U)
    {
        g_EmiUploadRect = {static_cast<std::int16_t>(base_x), static_cast<std::int16_t>(base_y),
                           kVramTileDim, kVramTileDim};
        std::memcpy(strip_words.data(), payload.data() + (sector_offset * psx::kSectorSize),
                    psx::kSectorSize);
        LoadImage(&g_EmiUploadRect, strip_words.data());
        return;
    }
    auto* const dst_bytes = reinterpret_cast<std::uint8_t*>(strip_words.data());
    const std::size_t strip_stride = run * kTileRowBytes;
    for (std::size_t r = 0U; r < static_cast<std::size_t>(kVramTileDim); ++r)
    {
        std::uint8_t* dst_row = dst_bytes + (r * strip_stride);
        for (std::size_t k = 0U; k < run; ++k)
        {
            const std::uint8_t* src_row =
                payload.data() + ((sector_offset + k) * psx::kSectorSize) + (r * kTileRowBytes);
            std::memcpy(dst_row + (k * kTileRowBytes), src_row, kTileRowBytes);
        }
    }
    RECT strip_rect{
        static_cast<std::int16_t>(base_x),
        static_cast<std::int16_t>(base_y),
        static_cast<std::int16_t>(run * static_cast<std::size_t>(kVramTileDim)),
        kVramTileDim,
    };
    LoadImage(&strip_rect, strip_words.data());
    g_EmiUploadRect = {
        static_cast<std::int16_t>(base_x + ((run - 1U) * static_cast<std::size_t>(kVramTileDim))),
        static_cast<std::int16_t>(base_y), kVramTileDim, kVramTileDim};
}

std::size_t MeasureGraphicsStripRun(std::uint8_t vram_type, std::uint8_t vram_step,
                                    std::uint8_t vram_row, std::uint8_t entry_count,
                                    std::size_t remaining_sectors, std::size_t base_x,
                                    std::size_t base_y) noexcept
{
    const std::size_t max_run =
        std::min({kMaxCoalesceTiles, remaining_sectors,
                  static_cast<std::size_t>(entry_count > vram_step ? entry_count - vram_step : 1)});
    std::size_t run = 1U;
    while (run < max_run)
    {
        const auto [nx, ny] =
            GraphicsTileCoords(vram_type, static_cast<std::uint8_t>(vram_step + run), vram_row);
        if (ny != base_y || nx != base_x + (run * static_cast<std::size_t>(kVramTileDim)) ||
            nx >= kMaxVramTileX)
        {
            break;
        }
        ++run;
    }
    return run;
}

void ApplyGraphicsEntry(const ParsedEntry& entry, std::span<const std::uint8_t> payload)
{
    const std::uint32_t packed = entry.load_arg;
    const auto vram_type = static_cast<std::uint8_t>((packed >> kVramTypeShift) & kVramTypeMask);
    auto vram_row = static_cast<std::uint8_t>((packed >> kVramRowShift) & kVramRowMask);
    const auto entry_count = static_cast<std::uint8_t>((packed >> kVramCountShift) & kVramTypeMask);
    std::uint8_t vram_step = 0U;
    const std::size_t sector_count = payload.size() / psx::kSectorSize;
    TileStripWords strip_words{};

    for (std::size_t s = 0U; s < sector_count;)
    {
        const auto [base_x, base_y] = GraphicsTileCoords(vram_type, vram_step, vram_row);
        std::size_t run = 1U;
        if (base_x < kMaxVramTileX && base_y < kMaxVramTileY)
        {
            run = MeasureGraphicsStripRun(vram_type, vram_step, vram_row, entry_count,
                                          sector_count - s, base_x, base_y);
            UploadGraphicsStrip(payload, s, run, base_x, base_y, strip_words);
        }
        else
        {
            g_EmiUploadRect = {static_cast<std::int16_t>(base_x), static_cast<std::int16_t>(base_y),
                               kVramTileDim, kVramTileDim};
        }
        s += run;
        vram_step = static_cast<std::uint8_t>(vram_step + run);
        if (vram_step >= entry_count)
        {
            vram_step = 0U;
            ++vram_row;
        }
    }
    g_EmiVRAMType = vram_type;
    g_EmiVRAMRow = vram_row;
    g_EmiVRAMEntryCount = entry_count;
    g_EmiVRAMStep = vram_step;
}

bool ApplyVabHeaderEntry(const ParsedEntry& entry, std::uint32_t slot,
                         std::span<const std::uint8_t> payload)
{
    g_EmiVABSlot = static_cast<std::uint8_t>(slot + 1U);
    const auto bank_index = static_cast<std::uint8_t>(g_EmiBankLinks[entry.load_arg].index);
    if (bank_index >= SND_BANK_COUNT)
    {
        return false;
    }
    g_EmiEntryBank = bank_index;
    const std::uint32_t dest_addr = g_EmiBankLinks[bank_index].word;
    g_EmiLoadArg = dest_addr;
    g_EmiBankLinks[bank_index].state = 0U;
    if (g_SelectionEffectVoices[bank_index] != -1)
    {
        SsUtAllKeyOff(0);
        SsSepClose(g_SelectionEffectVoices[bank_index]);
        g_SelectionEffectVoices[bank_index] = -1;
    }
    if (!IsGuestRamRange(dest_addr, entry.size))
    {
        return false;
    }
    if (entry.size > 0U)
    {
        std::memcpy(MEM_PTR(std::uint8_t, dest_addr), payload.data(), entry.size);
    }
    return true;
}

bool OpenVabSequenceIfLoaded(EMIBank& bank, std::uint8_t bank_idx)
{
    if ((bank.flags & kBankFlagSeqLoaded) != 0U)
    {
        const auto voice = static_cast<std::int8_t>(
            SsSepOpenJ(MEM_PTR(std::uint32_t, bank.sequence_buffer), bank.vab_id, kSepVoiceCount));
        g_SelectionEffectVoices[bank_idx] = voice;
        if (voice == -1)
        {
            g_EmiReadStatus = 2U;
            return false;
        }
        bank.flags &= static_cast<std::uint16_t>(~kBankFlagSeqLoaded);
    }
    if ((g_EmiStreamFlags & kPendingSeqFlag) != 0U && bank_idx == g_EmiPendingSepSlot)
    {
        // NOLINTNEXTLINE(misc-include-cleaner)
        SND_SeqPlay(bank_idx, g_EmiPendingSequence, kSeqVolume, kSeqVolume);
    }
    return true;
}

bool ApplyVabBodyEntry(std::uint32_t slot, std::span<const std::uint8_t> payload)
{
    SpuSetTransferMode(SPU_TRANSFER_BY_DMA);
    const std::uint8_t bank_idx = g_EmiStream.entry_bank;
    if (bank_idx >= SND_BANK_COUNT)
    {
        return false;
    }
    EMIBank& bank = g_EmiBanks[bank_idx];
    constexpr std::uint32_t kVabHeaderMinBytes = 32U;
    if (!IsGuestRamRange(bank.vab_header, kVabHeaderMinBytes))
    {
        g_EmiReadStatus = 2U;
        g_EmiStream.state = 0U;
        return false;
    }
    SsVabClose(bank.vab_id);
    if (SsVabOpenHeadSticky(MEM_PTR(std::uint8_t, bank.vab_header), bank.vab_id,
                            bank.spu_address) == -1)
    {
        g_EmiReadStatus = 2U;
        g_EmiStream.state = 0U;
        return false;
    }
    g_EmiStream.upload_bank = bank_idx;
    g_EmiSourceIndex = static_cast<std::uint8_t>(slot + 1U);
    g_EmiVABUploadBusy = 1U;
    const short result =
        SsVabTransBodyPartly(const_cast<std::uint8_t*>(payload.data()),
                             static_cast<unsigned long>(payload.size()), bank.vab_id);
    (void)SsVabTransCompleted(SS_WAIT_COMPLETED);
    g_EmiVABUploadBusy = 0U;
    if (result == -1)
    {
        g_EmiReadStatus = 2U;
        return false;
    }
    return result < 0 || OpenVabSequenceIfLoaded(bank, bank_idx);
}

void ApplySeEntry(const ParsedEntry& entry, std::span<const std::uint8_t> payload)
{
    const std::uint8_t bank_idx = g_EmiStream.entry_bank;
    if (bank_idx >= SND_BANK_COUNT || entry.size == 0U)
    {
        return;
    }
    std::uint8_t* dest = PSX_UNPACK_ADDR(std::uint8_t, g_EmiBanks[bank_idx].se_records);
    if (dest == nullptr)
    {
        return;
    }
    std::memcpy(dest, payload.data(), entry.size);
}

void ApplySequenceEntry(const ParsedEntry& entry, std::span<const std::uint8_t> payload)
{
    const std::uint8_t bank_idx = g_EmiStream.entry_bank;
    if (bank_idx >= SND_BANK_COUNT)
    {
        return;
    }
    const std::uint32_t dest_addr = g_EmiBanks[bank_idx].sequence_buffer;
    g_EmiLoadArg = dest_addr;
    g_EmiBanks[bank_idx].flags |= kBankFlagSeqLoaded;
    if (entry.size > 0U && IsGuestRamRange(dest_addr, entry.size))
    {
        std::memcpy(MEM_PTR(std::uint8_t, dest_addr), payload.data(), entry.size);
    }
}

void InitStreamState(std::uint32_t emi_id, std::uint32_t archive_lba,
                     std::span<const std::uint8_t> toc_sector, std::span<const ParsedEntry> entries)
{
    g_EmiMaxLba = std::max(g_EmiMaxLba, g_EmiCurrentLba);
    g_EmiCurrentLba = 0U;
    g_EmiStreamMode = 1U;
    g_EmiRequestedSlotId = emi_id;
    g_EmiRingBase = AREA_WORK;
    g_EmiVABUploadBusy = 0U;
    g_EmiStream.upload_bank = 0U;
    g_EmiStream.ring_index = 1;
    g_EmiStream.ring_slot = 0;
    g_EmiStream.pause_flags = 0;
    for (std::uint32_t i = 0U; i < EMI_CALLBACK_SLOT_COUNT; ++i)
    {
        g_EmiRingStates[i] = kEmptyRingState;
    }
    std::memcpy(MEM_PTR(std::uint8_t, AREA_WORK), toc_sector.data(), psx::kSectorSize);
    g_EmiHeaderEntryCount = MEM_PTR(std::uint32_t, AREA_WORK);
    g_EmiTocCursor.bytes = MEM_PTR(std::uint8_t, AREA_WORK);
    g_EmiStream.slot_sectors[0] = archive_lba;
    for (std::size_t i = 0U; i < entries.size(); ++i)
    {
        g_EmiStream.slot_sectors[i + 1U] = entries[i].start_lba;
    }
}

void FinalizeReadyState(std::uint32_t emi_id)
{
    g_EmiStream.requested_slot = emi_id;
    g_EmiStreamMode = 1U;
    g_EmiStream.state = kEmiStateFinishing;
    g_EmiStream.cd_state = CD_STATE_IDLE;
    g_EmiStreamFlags = 0U;
    g_EmiReadStatus = 0U;
    g_EmiVABUploadBusy = 0U;
    g_EmiBytesLeft = 0U;
    g_EmiStream.upload_bytes_left = 0;
    g_EmiStream.idle_frames = 0U;
}

bool DispatchEntry(const ParsedEntry& entry, std::uint32_t archive_lba, std::uint32_t slot,
                   std::span<const std::uint8_t> payload, std::uint64_t epoch,
                   DecodedPackedPayload* predecoded)
{
    switch (entry.type)
    {
    case EMI_ENTRY_COPY:
        ApplyCopyEntry(entry, payload);
        return true;
    case EMI_ENTRY_PACKED:
    case EMI_ENTRY_QUEUED:
        return ApplyPackedEntry(entry, archive_lba, slot, payload, epoch, predecoded);
    case EMI_ENTRY_GRAPHICS:
        ApplyGraphicsEntry(entry, payload);
        return true;
    case EMI_ENTRY_VAB_HEADER:
        return ApplyVabHeaderEntry(entry, slot, payload);
    case EMI_ENTRY_VAB_BODY:
        return ApplyVabBodyEntry(slot, payload);
    case EMI_ENTRY_SE:
        ApplySeEntry(entry, payload);
        return true;
    case EMI_ENTRY_SEQUENCE_COPY:
    case EMI_ENTRY_SEQUENCE:
        ApplySequenceEntry(entry, payload);
        return true;
    default:
        return false;
    }
}

bool DecodeLz77Literal(std::uint8_t ctrl, const std::uint8_t*& src, const std::uint8_t* end,
                       std::uint8_t* dest, std::size_t dest_cap, std::size_t& out_pos) noexcept
{
    std::size_t len = kLz77LiteralBase - (ctrl & LZ77_CONTROL_LITERAL_LENGTH_MASK);
    if (len == kLz77ShortLiteralLen)
    {
        if (src >= end)
        {
            return false;
        }
        len += *src++;
    }
    if (std::cmp_greater(len, end - src) || len > (dest_cap - out_pos))
    {
        return false;
    }
    std::memcpy(dest + out_pos, src, len);
    src += len;
    out_pos += len;
    return true;
}

bool DecodeLz77Match(std::uint8_t ctrl, const std::uint8_t*& src, const std::uint8_t* end,
                     std::uint8_t* dest, std::size_t dest_cap, std::size_t& out_pos) noexcept
{
    if (src >= end)
    {
        return false;
    }
    const std::uint32_t raw_dist =
        (static_cast<std::uint32_t>(ctrl & LZ77_CONTROL_MATCH_DISTANCE_MASK) << kLz77DistShift) |
        static_cast<std::uint32_t>(*src++);
    const std::size_t distance = kLz77BaseDistance - raw_dist;
    if (distance == 0U || distance > out_pos)
    {
        return false;
    }
    auto len = static_cast<std::size_t>(ctrl & LZ77_CONTROL_MATCH_LENGTH_MASK);
    if (len == kLz77ShortMatchLen)
    {
        if (src >= end)
        {
            return false;
        }
        len += *src++;
    }
    const std::size_t copy_len = len + kLz77MinMatchLen;
    if (copy_len > (dest_cap - out_pos))
    {
        return false;
    }
    std::uint8_t* const dst = dest + out_pos;
    if (distance >= copy_len)
    {
        std::memcpy(dst, dst - distance, copy_len);
    }
    else if (distance == 1U)
    {
        std::memset(dst, dst[-1], copy_len);
    }
    else
    {
        std::memcpy(dst, dst - distance, distance);
        std::size_t copied = distance;
        while (copied < copy_len)
        {
            const std::size_t step = std::min(copied, copy_len - copied);
            std::memcpy(dst + copied, dst, step);
            copied += step;
        }
    }
    out_pos += copy_len;
    return true;
}

std::vector<DecodedPackedPayload> PredecodePackedPayloads(std::uint32_t archive_lba,
                                                          std::span<const ParsedEntry> entries,
                                                          const PayloadSlab& payloads,
                                                          std::uint64_t epoch)
{
    std::vector<DecodedPackedPayload> results;

    struct DecodeJob
    {
        std::size_t index = 0U;
        std::size_t capacity = 0U;
        std::uint64_t content_hash = 0U;
        bool has_hash = false;
    };

    std::vector<DecodeJob> jobs;
    const bool use_cache = psx::IsAssetCacheEnabled();
    for (std::size_t i = 0U; i < payloads.slices.size(); ++i)
    {
        const ParsedEntry& entry = entries[i];
        if (!IsPackedEntry(entry.type))
        {
            continue;
        }
        std::uint64_t content_hash = 0U;
        if (use_cache)
        {
            content_hash = core::hash::Fnv1a64(payloads.At(i));
            const auto slot = static_cast<std::uint32_t>(i + 1U);
            const CacheKey key{archive_lba, slot, entry.size, content_hash, epoch};
            if (s_cache.Find(key) != nullptr)
            {
                continue;
            }
        }
        const std::size_t cap = GuestRamCapacityFrom(entry.load_arg);
        if (cap > 0U && cap <= CurrentCacheBudget().max_bytes)
        {
            jobs.push_back(DecodeJob{i, cap, content_hash, use_cache});
        }
    }
    if (jobs.size() < 2U)
    {
        return results;
    }
    results.resize(payloads.slices.size());
    core::jobs::SharedTaskPool().ParallelFor(
        jobs.size(), 1U,
        [&](std::size_t job_idx)
        {
            const DecodeJob& job = jobs[job_idx];
            DecodedPackedPayload& out = results[job.index];
            out.content_hash = job.content_hash;
            out.has_hash = job.has_hash;
            const auto scratch = std::make_unique_for_overwrite<std::uint8_t[]>(job.capacity);
            std::size_t written = 0U;
            if (bof3::DecodeEmiLz77(payloads.At(job.index), scratch.get(), job.capacity, &written))
            {
                out.bytes.assign(scratch.get(), scratch.get() + written);
                out.valid = true;
            }
        });
    return results;
}

bool RunArchiveEntries(std::uint32_t archive_lba, std::span<const ParsedEntry> entries,
                       const PayloadSlab& payloads, std::uint64_t epoch,
                       std::span<DecodedPackedPayload> predecoded)
{
    for (std::size_t i = 0U; i < payloads.slices.size(); ++i)
    {
        const ParsedEntry& entry = entries[i];
        const auto slot = static_cast<std::uint32_t>(i + 1U);
        g_EmiStartSector = entry.start_lba;
        g_EmiBytesLeft = entry.size;
        g_EmiLoadArg = entry.load_arg;
        g_EmiFirstWord = entry.first_word;
        g_EmiStep = 0U;
        g_EmiEntryType = entry.type;
        g_EmiNextSlot = static_cast<std::uint8_t>(slot + 1U);
        HOOK_EMI_NEXT_ENTRY(g_EmiRequestedSlotId, static_cast<std::uint8_t>(slot), entry.type,
                            entry.load_arg, entry.first_word, entry.size);
        DecodedPackedPayload* decoded = i < predecoded.size() ? &predecoded[i] : nullptr;
        if (!DispatchEntry(entry, archive_lba, slot, payloads.At(i), epoch, decoded))
        {
            return false;
        }
    }
    return true;
}

} // namespace

namespace bof3
{

bool DecodeEmiLz77(std::span<const std::uint8_t> packed, std::uint8_t* dest, std::size_t dest_cap,
                   std::size_t* out_written) noexcept
{
    if (dest == nullptr || packed.size() < LZ77_HEADER_SIZE ||
        core::endian::ReadLe16(packed.data() + LZ77_MARKER_OFFSET) != LZ77_MARKER)
    {
        return false;
    }
    const std::uint8_t* src = packed.data() + LZ77_HEADER_SIZE;
    const std::uint8_t* const end = packed.data() + packed.size();
    std::size_t out_pos = 0U;
    while (src < end)
    {
        const std::uint8_t ctrl = *src++;
        if (ctrl == LZ77_CONTROL_END)
        {
            if (out_written != nullptr)
            {
                *out_written = out_pos;
            }
            return true;
        }
        const bool ok = (ctrl & LZ77_CONTROL_LITERAL_FLAG) != 0U
                            ? DecodeLz77Literal(ctrl, src, end, dest, dest_cap, out_pos)
                            : DecodeLz77Match(ctrl, src, end, dest, dest_cap, out_pos);
        if (!ok)
        {
            return false;
        }
    }
    return false;
}

void InvalidateFastEmiCache() noexcept
{
    s_cache.Clear();
}

FastEmiStats GetFastEmiStats() noexcept
{
    return s_stats;
}

void ResetFastEmiStats() noexcept
{
    s_stats = {};
}

bool IsCdStreamingBusy() noexcept
{
    if (g_EmiStreamMode != 2U)
    {
        return false;
    }
    constexpr std::size_t kCdSyncResultBytes = 8U;
    std::array<std::uint8_t, kCdSyncResultBytes> sync_result{};
    const bool xa_busy = g_SndXA.emi_service_state != SND_XA_STATE_IDLE;
    const bool cd_active = CdSync(1, sync_result.data()) != CdlNoIntr &&
                           (sync_result[0] & (CdlStatPlay | CdlStatSeek | CdlStatRead)) != 0U;
    return xa_busy || cd_active;
}

int FailFastEmiLoad() noexcept
{
    ++s_stats.fallbacks;
    return 0;
}

} // namespace bof3

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_FastEmiArchiveLoad(std::uint32_t emi_id)
{
    if (!psx::IsFastCdLoadEnabled() || bof3::HookSystem::IsVanillaMode() ||
        psx::IsDeterministicMode() || emi_id >= EMI_SLOT_COUNT || bof3::IsCdStreamingBusy())
    {
        return bof3::FailFastEmiLoad();
    }
    psx::IDiscSource* disc = psx::AttachedDisc();
    if (disc == nullptr)
    {
        return bof3::FailFastEmiLoad();
    }
    const std::uint64_t epoch = psx::DiscAssetEpoch();
    s_cache.SyncEpoch(epoch);
    const std::uint32_t archive_lba = HOOK_EMI_SLOT_LBA(emi_id, g_EmiSlotLbas[emi_id]);
    std::array<std::uint8_t, psx::kRawSectorSize> raw{};
    std::array<std::uint8_t, psx::kSectorSize> toc_sector{};
    std::vector<ParsedEntry> entries;
    PayloadSlab payloads;
    if (!ReadSectorPayload(*disc, archive_lba, raw, toc_sector, psx::kSectorSize) ||
        !ParseAndValidateToc(toc_sector, archive_lba, entries) ||
        !PrefetchAndValidateEntries(*disc, entries, payloads))
    {
        return bof3::FailFastEmiLoad();
    }
    InitStreamState(emi_id, archive_lba, toc_sector, entries);
    std::vector<DecodedPackedPayload> predecoded =
        PredecodePackedPayloads(archive_lba, entries, payloads, epoch);
    if (!RunArchiveEntries(archive_lba, entries, payloads, epoch, predecoded))
    {
        return g_EmiReadStatus != 0U ? 1 : bof3::FailFastEmiLoad();
    }
    FinalizeReadyState(emi_id);
    ++s_stats.loads;
    return 1;
}

// NOLINTEND(readability-identifier-naming)
