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
namespace
{
constexpr std::uint32_t kEmiSectorRoundMask = psx::kSectorSize - 1U;
constexpr std::size_t kEmiTagOffset = 8U;
constexpr std::size_t kEmiTocEntryBytes = 16U;
constexpr std::size_t kEmiOffLoadArg = 4U;
constexpr std::size_t kEmiOffFirstWord = 8U;
constexpr std::size_t kEmiOffType = 12U;
constexpr std::size_t kMaxEmiEntries = (psx::kSectorSize / kEmiTocEntryBytes) - 1U;
constexpr std::string_view kEmiTag = "MATH_TBL";
}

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
    if (count == 0U || count > kMaxEmiEntries)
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

std::span<const std::uint8_t> IEMI::Payload(std::size_t entry) const noexcept
{
    const auto toc = Toc();
    const auto bytes = Bytes();
    if (entry >= toc.size() || toc[entry].data_offset > bytes.size() ||
        toc[entry].size > bytes.size() - toc[entry].data_offset)
    {
        return {};
    }
    return bytes.subspan(toc[entry].data_offset, toc[entry].size);
}

EMI::EMI(std::span<const std::uint8_t> bytes) : m_bytes(bytes)
{
    if (!ParseEmiToc(bytes, m_toc))
    {
        m_bytes = {};
    }
}

namespace
{
bool ResolveAsset(const IEMI& archive, std::size_t entry, std::uint32_t& offset,
                  std::uint32_t& size)
{
    enum class EntryType : std::uint8_t
    {
        Vram = 3,
        VabHeader = 6,
        VabBody = 7,
    };

    const auto toc = archive.Toc();
    if (entry >= toc.size())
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
               std::ranges::equal(archive.Bytes().subspan(header.data_offset, kVabMagic.size()),
                                  kVabMagic);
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

bool PackVirtualEmi(std::span<EmiTocEntry> toc,
                    std::span<const std::span<const std::uint8_t>> payloads,
                    std::vector<std::uint8_t>& out_archive, std::string& error)
{
    std::uint64_t total_bytes = psx::kSectorSize;
    for (EmiTocEntry& entry : toc)
    {
        const auto padded =
            (std::uint64_t{entry.size} + kEmiSectorRoundMask) & ~std::uint64_t{kEmiSectorRoundMask};
        if (padded > std::numeric_limits<std::uint32_t>::max() - total_bytes)
        {
            error = "synthesized VEMI archive exceeds 32-bit size limit";
            return false;
        }
        entry.data_offset = static_cast<std::uint32_t>(total_bytes);
        total_bytes += padded;
    }

    out_archive.assign(static_cast<std::size_t>(total_bytes), 0U);
    core::WriteInt<std::uint32_t, false>(out_archive.data(),
                                         static_cast<std::uint32_t>(toc.size()));
    std::ranges::copy(kEmiTag, reinterpret_cast<char*>(out_archive.data() + kEmiTagOffset));

    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        const EmiTocEntry& entry = toc[i];
        std::uint8_t* const row = out_archive.data() + ((i + 1U) * kEmiTocEntryBytes);
        core::WriteInt<std::uint32_t, false>(row, entry.size);
        core::WriteInt<std::uint32_t, false>(row + kEmiOffLoadArg, entry.load_arg);
        core::WriteInt<std::uint32_t, false>(row + kEmiOffFirstWord, entry.first_word);
        core::WriteInt<std::uint16_t, false>(row + kEmiOffType, entry.type);

        std::ranges::copy(payloads[i], out_archive.data() + entry.data_offset);
    }
    return true;
}
} // namespace

bool ResolveEmiAsset(std::string_view path, std::size_t entry,
                     std::span<const std::uint8_t> archive, std::uint32_t& offset,
                     std::uint32_t& size)
{
    return path.starts_with("BIN/") && path.ends_with(".EMI") &&
           ResolveAsset(EMI(archive), entry, offset, size);
}

bool VEMI::Build(const IEMI& base, std::span<const EmiEntryReplacement> overrides,
                 std::string& error)
{
    error.clear();
    const auto base_toc = base.Toc();
    if (base_toc.empty() || base_toc.size() > kMaxEmiEntries)
    {
        error = "invalid base EMI archive";
        return false;
    }

    std::vector<EmiTocEntry> toc(base_toc.begin(), base_toc.end());
    std::vector<std::span<const std::uint8_t>> payloads(toc.size());
    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        payloads[i] = base.Payload(i);
        if (payloads[i].size() != toc[i].size)
        {
            error = std::format("invalid base EMI payload for entry {}", i);
            return false;
        }
    }
    std::vector<std::uint8_t> bytes;
    if (!ApplyVemiOverrides(toc, overrides, payloads, error) ||
        !PackVirtualEmi(toc, payloads, bytes, error))
    {
        return false;
    }
    m_bytes = std::move(bytes);
    m_toc = std::move(toc);
    return true;
}

std::vector<std::uint8_t> VEMI::TakeBytes() &&
{
    m_toc.clear();
    return std::exchange(m_bytes, {});
}

bool BuildVirtualEmi(std::span<const std::uint8_t> base_archive,
                     std::span<const EmiEntryReplacement> overrides,
                     std::vector<std::uint8_t>& out_archive, std::string& error)
{
    VEMI archive;
    if (!archive.Build(EMI(base_archive), overrides, error))
    {
        out_archive.clear();
        return false;
    }
    out_archive = std::move(archive).TakeBytes();
    return true;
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
