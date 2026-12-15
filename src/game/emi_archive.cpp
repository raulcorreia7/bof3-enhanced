#include "console/cdrom/disc.h"
#include "game/emi.h"

#ifdef PORT_HAS_EMI_CODEC
#  include <content/retail/emi.hpp>

#  include <exception>
#else
#  include "base/endian.h"

#  include <cstddef>
#  include <limits>
#endif

#include <algorithm>
#include <cstdint>
#include <span>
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
}
