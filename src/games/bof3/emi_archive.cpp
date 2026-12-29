#include "compat/psx/cdrom/disc.h"
#include "engine/core/math/endian.h"
#include "games/bof3/emi.h"

#ifdef PORT_HAS_EMI_CODEC
  #include <content/retail/emi.hpp>

  #include <exception>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{
#ifdef PORT_HAS_EMI_CODEC
static_assert(content::retail::emi_sector_size == psx::kSectorSize);

bool ParseEmiToc(std::span<const std::uint8_t> archive, std::vector<EmiTocEntry>& out_entries)
{
    out_entries.clear();
    if (!std::in_range<std::uint32_t>(archive.size()))
    {
        return false;
    }
    try
    {
        const auto toc = content::retail::parse_emi(std::as_bytes(archive));
        out_entries.reserve(toc.entries.size());
        for (const auto& entry : toc.entries)
        {
            out_entries.push_back({entry.size, entry.ram_ptr, entry.first_word, entry.file_type,
                                   static_cast<std::uint32_t>(entry.offset)});
        }
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}
#else
namespace
{
constexpr std::uint32_t kEmiSectorRoundMask = psx::kSectorSize - 1U;
constexpr std::size_t kEmiTagOffset = 8U;
constexpr std::size_t kEmiTocEntryBytes = 16U;
constexpr std::size_t kEmiOffLoadArg = 4U;
constexpr std::size_t kEmiOffFirstWord = 8U;
constexpr std::size_t kEmiOffType = 12U;
constexpr std::string_view kEmiTag = "MATH_TBL";
}

bool ParseEmiToc(std::span<const std::uint8_t> archive, std::vector<EmiTocEntry>& out_entries)
{
    out_entries.clear();
    if (archive.size() < psx::kSectorSize)
    {
        return false;
    }
    const std::string_view tag(reinterpret_cast<const char*>(archive.data() + kEmiTagOffset),
                               kEmiTag.size());
    if (tag != kEmiTag)
    {
        return false;
    }
    const std::uint32_t count = core::endian::ReadLe32(archive.data());
    constexpr std::uint32_t kMaxEntries = (psx::kSectorSize / kEmiTocEntryBytes) - 1U;
    if (count == 0U || count > kMaxEntries)
    {
        return false;
    }
    out_entries.reserve(count);
    std::uint64_t sector = 1ULL;
    for (std::uint32_t i = 1U; i <= count; ++i)
    {
        const std::uint8_t* row =
            archive.data() + (static_cast<std::size_t>(i) * kEmiTocEntryBytes);
        EmiTocEntry e{};
        e.size = core::endian::ReadLe32(row);
        e.load_arg = core::endian::ReadLe32(row + kEmiOffLoadArg);
        e.first_word = core::endian::ReadLe32(row + kEmiOffFirstWord);
        e.type = core::endian::ReadLe16(row + kEmiOffType);
        const std::uint64_t data_offset = sector * psx::kSectorSize;
        const std::uint64_t nsecs =
            (static_cast<std::uint64_t>(e.size) + kEmiSectorRoundMask) / psx::kSectorSize;
        if (data_offset > archive.size() || e.size > archive.size() - data_offset ||
            data_offset > std::numeric_limits<std::uint32_t>::max())
        {
            out_entries.clear();
            return false;
        }
        e.data_offset = static_cast<std::uint32_t>(data_offset);
        out_entries.push_back(e);
        sector += nsecs;
    }
    return true;
}
#endif

namespace
{
enum class EntryType : std::uint8_t
{
    VRAM = 3,
    VabHeader = 6,
    VabBody = 7,
    SequencePackage = 10,
};

constexpr std::string_view kSepMagic = "pQES";
constexpr std::size_t kSepHeader = 6U;
constexpr std::size_t kSeqHeader = 13U;
constexpr std::size_t kSeqCount = 4U;
constexpr std::size_t kTempoOffset = 4U;
constexpr std::size_t kTempoBytes = 3U;
constexpr std::uint32_t kMinuteUs = 60'000'000U;
constexpr std::uint32_t kMinBpm = 40U;
constexpr std::uint32_t kMaxBpm = 240U;

bool ValidateSequenceSlot(std::span<const std::uint8_t> original,
                          std::span<const std::uint8_t> replacement, std::size_t slot,
                          std::size_t& pos)
{
    if (original.size() - pos < kSeqHeader ||
        core::endian::ReadBe16(original.data() + pos) != slot ||
        !std::ranges::equal(original.subspan(pos, kTempoOffset),
                            replacement.subspan(pos, kTempoOffset)))
    {
        return false;
    }
    const auto size =
        core::endian::ReadBe32(original.data() + pos + kSeqHeader - sizeof(std::uint32_t));
    if (size > original.size() - pos - kSeqHeader)
    {
        return false;
    }
    const auto end = pos + kSeqHeader + size;
    pos += kTempoOffset;
    if (!std::ranges::equal(original.subspan(pos, kTempoBytes),
                            replacement.subspan(pos, kTempoBytes)))
    {
        const auto tempo = core::endian::ReadBe32(replacement.data() + pos) >> 8U;
        if (tempo < kMinuteUs / kMaxBpm || tempo > kMinuteUs / kMinBpm)
        {
            return false;
        }
    }
    pos += kTempoBytes;
    if (!std::ranges::equal(original.subspan(pos, end - pos), replacement.subspan(pos, end - pos)))
    {
        return false;
    }
    pos = end;
    return true;
}
}

// The decoder trusts sequence lengths, running status and control flow. Only
// the three-byte initial tempo can change, independently in each retail slot.
bool ValidateEmiAsset(std::span<const std::uint8_t> original,
                      std::span<const std::uint8_t> replacement)
{
    if (original.size() != replacement.size())
    {
        return false;
    }
    if (original.size() < kSepMagic.size() ||
        !std::ranges::equal(kSepMagic, original.first(kSepMagic.size())))
    {
        return true;
    }
    if (original.size() < kSepHeader ||
        core::endian::ReadBe16(original.data() + kSepMagic.size()) != 0 ||
        !std::ranges::equal(original.first(kSepHeader), replacement.first(kSepHeader)))
    {
        return false;
    }
    std::size_t pos = kSepHeader;
    for (std::size_t slot = 0; slot < kSeqCount; ++slot)
    {
        if (!ValidateSequenceSlot(original, replacement, slot, pos))
        {
            return false;
        }
    }
    return pos == original.size();
}

bool ResolveEmiAsset(std::string_view path, std::size_t entry,
                     std::span<const std::uint8_t> archive, std::uint32_t& offset,
                     std::uint32_t& size)
{
    std::vector<EmiTocEntry> toc;
    if (!path.starts_with("BIN/") || !path.ends_with(".EMI") || !ParseEmiToc(archive, toc) ||
        entry >= toc.size())
    {
        return false;
    }
    const auto& row = toc[entry];
    constexpr std::size_t kAdpcmBlockBytes = 16;
    constexpr std::string_view kVabMagic = "pBAV";
    const auto paired_header = [&](const EmiTocEntry& header)
    {
        return header.type == std::to_underlying(EntryType::VabHeader) &&
               header.load_arg == row.load_arg && header.size >= kVabMagic.size() &&
               std::ranges::equal(archive.subspan(header.data_offset, kVabMagic.size()), kVabMagic);
    };
    switch (row.type)
    {
    case std::to_underlying(EntryType::VRAM):
        if (row.size % psx::kSectorSize != 0)
        {
            return false;
        }
        break;
    case std::to_underlying(EntryType::SequencePackage):
        if (row.size < kSepMagic.size() ||
            !std::ranges::equal(kSepMagic, archive.subspan(row.data_offset, kSepMagic.size())) ||
            std::ranges::count_if(toc, paired_header) != 1)
        {
            return false;
        }
        break;
    case std::to_underlying(EntryType::VabBody):
        if (row.size % kAdpcmBlockBytes != 0 || std::ranges::count_if(toc, paired_header) != 1)
        {
            return false;
        }
        break;
    default:
        return false;
    }
    offset = row.data_offset;
    size = row.size;
    return size != 0;
}

bool ResolveEmiAssetAbi(const char* path, std::size_t path_len, std::size_t entry,
                        const std::uint8_t* archive, std::size_t archive_size,
                        std::uint32_t* out_offset, std::uint32_t* out_size) noexcept
{
    if ((path_len > 0U && path == nullptr) || (archive_size > 0U && archive == nullptr) ||
        out_offset == nullptr || out_size == nullptr)
    {
        return false;
    }
    return ResolveEmiAsset(path != nullptr ? std::string_view(path, path_len) : std::string_view{},
                           entry, {archive, archive_size}, *out_offset, *out_size);
}

bool ValidateEmiAssetAbi(const std::uint8_t* original, std::size_t original_size,
                         const std::uint8_t* replacement, std::size_t replacement_size) noexcept
{
    if ((original_size > 0U && original == nullptr) ||
        (replacement_size > 0U && replacement == nullptr))
    {
        return false;
    }
    return ValidateEmiAsset({original, original_size}, {replacement, replacement_size});
}

namespace
{
bool ApplyVemiOverrides(std::vector<EmiTocEntry>& toc,
                        std::span<const EmiEntryReplacement> overrides,
                        std::vector<std::span<const std::uint8_t>>& payloads, std::string& error)
{
    std::vector<bool> seen(toc.size(), false);
    for (const EmiEntryReplacement& patch : overrides)
    {
        if (patch.entry >= toc.size())
        {
            error = std::format("EMI entry {} out of range (count={})", patch.entry, toc.size());
            return false;
        }
        if (seen[patch.entry])
        {
            error = std::format("duplicate VEMI override for entry {}", patch.entry);
            return false;
        }
        if (!std::in_range<std::uint32_t>(patch.bytes.size()))
        {
            error = std::format("VEMI entry {} exceeds 32-bit EMI size limit", patch.entry);
            return false;
        }
        seen[patch.entry] = true;
        payloads[patch.entry] = patch.bytes;
        toc[patch.entry].size = static_cast<std::uint32_t>(patch.bytes.size());
    }
    return true;
}

bool PackVirtualEmi(std::span<const EmiTocEntry> toc,
                    std::span<const std::span<const std::uint8_t>> payloads,
                    std::vector<std::uint8_t>& out_archive, std::string& error)
{
    constexpr std::size_t kTocEntryBytes = 16U;
    constexpr std::size_t kOffLoadArg = 4U;
    constexpr std::size_t kOffFirstWord = 8U;
    constexpr std::size_t kOffType = 12U;
    constexpr std::uint32_t kSectorMask = psx::kSectorSize - 1U;
    constexpr std::string_view kHeaderTag = "MATH_TBL";

    std::size_t total_bytes = psx::kSectorSize;
    for (const auto& payload : payloads)
    {
        const std::size_t padded = (payload.size() + kSectorMask) & ~std::size_t{kSectorMask};
        if (padded > std::numeric_limits<std::uint32_t>::max() - total_bytes)
        {
            error = "synthesized VEMI archive exceeds 32-bit size limit";
            return false;
        }
        total_bytes += padded;
    }

    out_archive.assign(total_bytes, 0U);
    core::endian::WriteInt<std::uint32_t, false>(out_archive.data(),
                                                 static_cast<std::uint32_t>(toc.size()));
    std::ranges::copy(kHeaderTag, reinterpret_cast<char*>(out_archive.data() + kOffFirstWord));

    std::size_t write_offset = psx::kSectorSize;
    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        std::uint8_t* const row = out_archive.data() + ((i + 1U) * kTocEntryBytes);
        core::endian::WriteInt<std::uint32_t, false>(row, toc[i].size);
        core::endian::WriteInt<std::uint32_t, false>(row + kOffLoadArg, toc[i].load_arg);
        core::endian::WriteInt<std::uint32_t, false>(row + kOffFirstWord, toc[i].first_word);
        core::endian::WriteInt<std::uint16_t, false>(row + kOffType, toc[i].type);

        if (!payloads[i].empty())
        {
            std::ranges::copy(payloads[i],
                              out_archive.begin() + static_cast<std::ptrdiff_t>(write_offset));
        }
        write_offset += (payloads[i].size() + kSectorMask) & ~std::size_t{kSectorMask};
    }
    return true;
}
} // namespace

bool BuildVirtualEmi(std::span<const std::uint8_t> base_archive,
                     std::span<const EmiEntryReplacement> overrides,
                     std::vector<std::uint8_t>& out_archive, std::string& error)
{
    out_archive.clear();
    error.clear();

    std::vector<EmiTocEntry> toc;
    if (!ParseEmiToc(base_archive, toc) || toc.empty())
    {
        error = "invalid base EMI archive";
        return false;
    }

    std::vector<std::span<const std::uint8_t>> payloads(toc.size());
    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        payloads[i] = base_archive.subspan(toc[i].data_offset, toc[i].size);
    }
    if (!ApplyVemiOverrides(toc, overrides, payloads, error))
    {
        return false;
    }
    return PackVirtualEmi(toc, payloads, out_archive, error);
}

}
