#include "console/cdrom/disc.h"
#include "game/emi.h"

#include "base/endian.h"
#include "runtime/game.h"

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

namespace game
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
    const std::uint32_t count = core::ReadLe32(archive.data());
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
        e.size = core::ReadLe32(row);
        e.load_arg = core::ReadLe32(row + kEmiOffLoadArg);
        e.first_word = core::ReadLe32(row + kEmiOffFirstWord);
        e.type = core::ReadLe16(row + kEmiOffType);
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

bool ResolveEmiAsset(std::string_view path, std::size_t entry,
                     std::span<const std::uint8_t> archive, std::uint32_t& offset,
                     std::uint32_t& size)
{
    enum class EntryType : std::uint8_t
    {
        Vram = 3,
        VabHeader = 6,
        VabBody = 7,
    };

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
    case std::to_underlying(EntryType::Vram):
        if (row.size % psx::kSectorSize != 0)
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
    core::WriteInt<std::uint32_t, false>(out_archive.data(),
                                         static_cast<std::uint32_t>(toc.size()));
    std::ranges::copy(kHeaderTag, reinterpret_cast<char*>(out_archive.data() + kOffFirstWord));

    std::size_t write_offset = psx::kSectorSize;
    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        std::uint8_t* const row = out_archive.data() + ((i + 1U) * kTocEntryBytes);
        core::WriteInt<std::uint32_t, false>(row, toc[i].size);
        core::WriteInt<std::uint32_t, false>(row + kOffLoadArg, toc[i].load_arg);
        core::WriteInt<std::uint32_t, false>(row + kOffFirstWord, toc[i].first_word);
        core::WriteInt<std::uint16_t, false>(row + kOffType, toc[i].type);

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

bool BuildVirtualArchive(std::span<const std::uint8_t> base_archive,
                         std::span<const machine::ArchiveEntryOverride> overrides,
                         std::vector<std::uint8_t>& out_archive, std::string& error)
{
    std::vector<EmiEntryReplacement> mapped;
    mapped.reserve(overrides.size());
    for (const auto& item : overrides)
    {
        mapped.push_back(EmiEntryReplacement{.entry = item.entry, .bytes = item.bytes});
    }
    return BuildVirtualEmi(base_archive, mapped, out_archive, error);
}

}
