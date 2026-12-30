#include "engine/ui/sfnt_validate.h"

#include "engine/core/math/endian.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace ui
{
namespace
{

constexpr std::uint32_t MakeTag(char a, char b, char c, char d) noexcept
{
    return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) << 24U) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 16U) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 8U) |
           static_cast<std::uint32_t>(static_cast<std::uint8_t>(d));
}

constexpr std::uint32_t kTagTtcf = MakeTag('t', 't', 'c', 'f');
constexpr std::uint32_t kTagTrueType = 0x00010000U;
constexpr std::uint32_t kTagOtto = MakeTag('O', 'T', 'T', 'O');
constexpr std::uint32_t kTagTrue = MakeTag('t', 'r', 'u', 'e');
constexpr std::uint32_t kTagTyp1 = MakeTag('t', 'y', 'p', '1');

constexpr std::uint32_t kTagHead = MakeTag('h', 'e', 'a', 'd');
constexpr std::uint32_t kTagHhea = MakeTag('h', 'h', 'e', 'a');
constexpr std::uint32_t kTagMaxp = MakeTag('m', 'a', 'x', 'p');
constexpr std::uint32_t kTagCmap = MakeTag('c', 'm', 'a', 'p');
constexpr std::uint32_t kTagHmtx = MakeTag('h', 'm', 't', 'x');
constexpr std::uint32_t kTagLoca = MakeTag('l', 'o', 'c', 'a');
constexpr std::uint32_t kTagGlyf = MakeTag('g', 'l', 'y', 'f');
constexpr std::uint32_t kTagCff = MakeTag('C', 'F', 'F', ' ');
constexpr std::uint32_t kTagCff2 = MakeTag('C', 'F', 'F', '2');

constexpr std::uint32_t kHeadMagic = 0x5F0F3CF5U;
constexpr std::uint32_t kMaxTtcFonts = 64U;
constexpr std::uint16_t kMaxTables = 64U;
constexpr std::size_t kTableRecordSize = 16U;
constexpr std::size_t kHeadMinBytes = 54U;
constexpr std::size_t kHheaMinBytes = 36U;
constexpr std::size_t kMaxpMinBytes = 6U;

struct TableSlice
{
    std::uint32_t offset = 0U;
    std::uint32_t length = 0U;
    bool present = false;
};

[[nodiscard]] constexpr bool InBounds(std::size_t total, std::size_t offset,
                                      std::size_t length) noexcept
{
    return offset <= total && length <= total - offset;
}

[[nodiscard]] std::uint16_t ReadU16(std::span<const std::uint8_t> bytes,
                                    std::size_t offset) noexcept
{
    return core::endian::ReadBe16(bytes.data() + offset);
}

[[nodiscard]] std::uint32_t ReadU32(std::span<const std::uint8_t> bytes,
                                    std::size_t offset) noexcept
{
    return core::endian::ReadBe32(bytes.data() + offset);
}

[[nodiscard]] bool IsValidScaler(std::uint32_t scaler) noexcept
{
    return scaler == kTagTrueType || scaler == kTagOtto || scaler == kTagTrue || scaler == kTagTyp1;
}

[[nodiscard]] bool ValidateCmapTable(std::span<const std::uint8_t> bytes, TableSlice cmap) noexcept
{
    if (!cmap.present || cmap.length < 4U)
    {
        return false;
    }
    const std::size_t base = cmap.offset;
    const std::size_t len = cmap.length;
    const std::uint16_t num_subtables = ReadU16(bytes, base + 2U);
    if (num_subtables == 0U || !InBounds(len, 4U, std::size_t{num_subtables} * 8U))
    {
        return false;
    }

    for (std::uint16_t i = 0U; i < num_subtables; ++i)
    {
        const std::size_t rec_off = base + 4U + (std::size_t{i} * 8U);
        const std::uint32_t sub_off = ReadU32(bytes, rec_off + 4U);
        if (!InBounds(len, sub_off, 2U))
        {
            return false;
        }
        const std::size_t sub_abs = base + sub_off;
        const std::uint16_t format = ReadU16(bytes, sub_abs);
        if (format == 0U || format == 2U || format == 4U || format == 6U)
        {
            if (!InBounds(len, sub_off, 4U))
            {
                return false;
            }
            const std::uint16_t sub_len = ReadU16(bytes, sub_abs + 2U);
            if (sub_len < 4U || !InBounds(len, sub_off, sub_len))
            {
                return false;
            }
            if (format == 4U)
            {
                if (sub_len < 14U)
                {
                    return false;
                }
                const std::uint16_t seg_count_x2 = ReadU16(bytes, sub_abs + 6U);
                if (seg_count_x2 < 2U || (seg_count_x2 & 1U) != 0U)
                {
                    return false;
                }
                // endCode[segCount] + reservedPad(2) + startCode[segCount] + idDelta[segCount] +
                // idRangeOffset[segCount] = 16 + 4 * segCountX2 bytes minimum.
                const std::size_t min_fmt4 = 16U + (std::size_t{seg_count_x2} * 4U);
                if (min_fmt4 > sub_len)
                {
                    return false;
                }
            }
        }
        else if (format == 8U || format == 10U || format == 12U || format == 13U)
        {
            if (!InBounds(len, sub_off, 8U))
            {
                return false;
            }
            const std::uint32_t sub_len = ReadU32(bytes, sub_abs + 4U);
            if (sub_len < 8U || !InBounds(len, sub_off, sub_len))
            {
                return false;
            }
        }
        else if (format == 14U)
        {
            if (!InBounds(len, sub_off, 6U))
            {
                return false;
            }
            const std::uint32_t sub_len = ReadU32(bytes, sub_abs + 2U);
            if (sub_len < 6U || !InBounds(len, sub_off, sub_len))
            {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] bool ValidateLocaAndGlyf(std::span<const std::uint8_t> bytes, TableSlice loca,
                                       TableSlice glyf, std::uint16_t num_glyphs,
                                       std::uint16_t index_to_loc_format) noexcept
{
    if (!loca.present || !glyf.present)
    {
        return false;
    }
    const std::size_t entry_count = std::size_t{num_glyphs} + 1U;
    const std::size_t entry_size = index_to_loc_format == 0U ? 2U : 4U;
    if (loca.length < entry_count * entry_size)
    {
        return false;
    }
    std::size_t prev_off = 0U;
    for (std::size_t i = 0U; i < entry_count; ++i)
    {
        const std::size_t off =
            index_to_loc_format == 0U
                ? static_cast<std::size_t>(ReadU16(bytes, loca.offset + (i * 2U))) * 2U
                : static_cast<std::size_t>(ReadU32(bytes, loca.offset + (i * 4U)));
        if (off > glyf.length || off < prev_off)
        {
            return false;
        }
        prev_off = off;
    }
    return true;
}

[[nodiscard]] bool ValidateSfntFace(std::span<const std::uint8_t> bytes,
                                    std::size_t face_offset) noexcept
{
    if (!InBounds(bytes.size(), face_offset, kMinSfntFontBytes))
    {
        return false;
    }
    const std::uint32_t scaler = ReadU32(bytes, face_offset);
    if (!IsValidScaler(scaler))
    {
        return false;
    }
    const std::uint16_t num_tables = ReadU16(bytes, face_offset + 4U);
    if (num_tables == 0U || num_tables > kMaxTables)
    {
        return false;
    }
    const std::size_t dir_offset = face_offset + kMinSfntFontBytes;
    if (!InBounds(bytes.size(), dir_offset, std::size_t{num_tables} * kTableRecordSize))
    {
        return false;
    }

    TableSlice head{};
    TableSlice hhea{};
    TableSlice maxp{};
    TableSlice cmap{};
    TableSlice hmtx{};
    TableSlice loca{};
    TableSlice glyf{};
    TableSlice cff{};
    TableSlice cff2{};

    for (std::uint16_t i = 0U; i < num_tables; ++i)
    {
        const std::size_t rec = dir_offset + (std::size_t{i} * kTableRecordSize);
        const std::uint32_t tag = ReadU32(bytes, rec);
        const std::uint32_t offset = ReadU32(bytes, rec + 8U);
        const std::uint32_t length = ReadU32(bytes, rec + 12U);
        if (!InBounds(bytes.size(), offset, length))
        {
            return false;
        }
        const TableSlice slice{.offset = offset, .length = length, .present = true};
        switch (tag)
        {
        case kTagHead:
            head = slice;
            break;
        case kTagHhea:
            hhea = slice;
            break;
        case kTagMaxp:
            maxp = slice;
            break;
        case kTagCmap:
            cmap = slice;
            break;
        case kTagHmtx:
            hmtx = slice;
            break;
        case kTagLoca:
            loca = slice;
            break;
        case kTagGlyf:
            glyf = slice;
            break;
        case kTagCff:
            cff = slice;
            break;
        case kTagCff2:
            cff2 = slice;
            break;
        default:
            break;
        }
    }

    if (!head.present || head.length < kHeadMinBytes ||
        ReadU32(bytes, head.offset + 12U) != kHeadMagic)
    {
        return false;
    }
    const std::uint16_t index_to_loc_format = ReadU16(bytes, head.offset + 50U);
    if (index_to_loc_format > 1U)
    {
        return false;
    }
    if (!hhea.present || hhea.length < kHheaMinBytes)
    {
        return false;
    }
    const std::uint16_t num_hmetrics = ReadU16(bytes, hhea.offset + 34U);
    if (!maxp.present || maxp.length < kMaxpMinBytes)
    {
        return false;
    }
    const std::uint16_t num_glyphs = ReadU16(bytes, maxp.offset + 4U);
    if (num_glyphs == 0U)
    {
        return false;
    }
    if (!hmtx.present || hmtx.length < std::size_t{num_hmetrics} * 4U)
    {
        return false;
    }
    if (!ValidateCmapTable(bytes, cmap))
    {
        return false;
    }

    if (loca.present || glyf.present || scaler != kTagOtto)
    {
        return ValidateLocaAndGlyf(bytes, loca, glyf, num_glyphs, index_to_loc_format);
    }
    return (cff.present && cff.length > 0U) || (cff2.present && cff2.length > 0U);
}

} // namespace

bool ValidateSfntFont(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < kMinSfntFontBytes || bytes.size() > kMaxSfntFontBytes)
    {
        return false;
    }
    const std::uint32_t tag = ReadU32(bytes, 0U);
    if (tag == kTagTtcf)
    {
        const std::uint32_t num_fonts = ReadU32(bytes, 8U);
        if (num_fonts == 0U || num_fonts > kMaxTtcFonts)
        {
            return false;
        }
        const std::size_t offsets_bytes = std::size_t{num_fonts} * 4U;
        if (!InBounds(bytes.size(), kMinSfntFontBytes, offsets_bytes))
        {
            return false;
        }
        for (std::uint32_t i = 0U; i < num_fonts; ++i)
        {
            const std::uint32_t face_offset =
                ReadU32(bytes, kMinSfntFontBytes + (std::size_t{i} * 4U));
            if (!ValidateSfntFace(bytes, face_offset))
            {
                return false;
            }
        }
        return true;
    }
    return ValidateSfntFace(bytes, 0U);
}

} // namespace ui
