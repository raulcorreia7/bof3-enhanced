#include "games/bof3/field/field_assets.h"

#include "compat/psx/cdrom/disc.h"
#include "engine/core/math/endian.h"
#include "games/bof3/emi.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
using Bytes = std::span<const std::uint8_t>;

constexpr std::uint32_t kBundle = 0x80104000U;
constexpr std::uint32_t kAreaScripts = 0x800D3800U;
constexpr std::uint32_t kScenes = 0x800E3800U;
constexpr std::uint32_t kBattleGrid = 0x80032000U;
constexpr std::uint32_t kEncounters = 0x800E4000U;
constexpr std::size_t kMapHeader = 0x30;
constexpr std::size_t kSceneHeader = sizeof(std::uint32_t);
constexpr std::size_t kSceneSize = 8;
constexpr std::size_t kLowNibble = 0x0F;

std::optional<std::uint32_t> AreaNumber(std::string_view path)
{
    constexpr auto kPrefix = std::string_view("BIN/WORLD00/AREA");
    constexpr std::size_t kDigits = 3;
    constexpr std::size_t kSuffix = 4;
    constexpr std::uint32_t kAreasPerWorld = 38;
    constexpr std::uint32_t kLastWorld = 4;
    if (path.size() != kPrefix.size() + kDigits + kSuffix)
    {
        return {};
    }
    const auto digits = path.substr(kPrefix.size(), kDigits);
    std::uint32_t area = 0;
    const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), area);
    const auto world = std::min(area / kAreasPerWorld, kLastWorld);
    if (result.ptr != digits.data() + digits.size() || area >= kFieldAreas ||
        path != std::format("BIN/WORLD{:02}/AREA{:03}.EMI", world, area))
    {
        return {};
    }
    return area;
}

Bytes DataAt(Bytes archive, std::span<const EmiTocEntry> toc, std::uint32_t address)
{
    const auto match = [address](const EmiTocEntry& row)
    { return row.type == 0 && row.load_arg == address; };
    const auto it = std::ranges::find_if(toc, match);
    return it != toc.end() && std::ranges::count_if(toc, match) == 1
               ? archive.subspan(it->data_offset, it->size)
               : Bytes{};
}

bool Same(Bytes original, Bytes edit, std::size_t first, std::size_t last)
{
    return std::ranges::equal(original.subspan(first, last - first),
                              edit.subspan(first, last - first));
}

// Retail field readers recognize these groups. Unknown bytes may survive a round trip.
bool CellCode(std::uint8_t code)
{
    constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 13> kCodes = {{
        {0x00, 0x00},
        {0x10, 0x11},
        {0x20, 0x30},
        {0x50, 0x55},
        {0x70, 0x7F},
        {0x80, 0x88},
        {0xA0, 0xA4},
        {0xA6, 0xA7},
        {0xAE, 0xAF},
        {0xB0, 0xB8},
        {0xC0, 0xC0},
        {0xF0, 0xF0},
        {0xFD, 0xFD},
    }};
    return std::ranges::any_of(kCodes, [code](auto range)
                               { return code >= range.first && code <= range.second; });
}

std::size_t Section(Bytes map, std::size_t field)
{
    return sizeof(std::uint32_t) *
           static_cast<std::size_t>(core::endian::ReadLe16(map.data() + field));
}

// The low twelve descriptor bits select a 16x16 block or a page-local UV record.
bool TileReference(Bytes map, std::uint32_t word)
{
    constexpr std::uint32_t kMode = 0xF00;
    constexpr std::uint32_t kQuad = 0x800;
    constexpr std::uint32_t kPageShift = 28;
    constexpr std::uint32_t kPageMask = 3;
    constexpr std::size_t kFirstRect = 0x04;
    constexpr std::size_t kTableStride = 4;
    constexpr std::size_t kLastQuadEnd = 0x20;
    constexpr std::size_t kRectBytes = 4;
    constexpr std::size_t kQuadBytes = 8;
    constexpr std::uint32_t kRectIndex = 0xFF;
    constexpr std::uint32_t kQuadIndex = 0x7FF;
    if ((word & kMode) == 0)
    {
        return true;
    }
    const auto page = (word >> kPageShift) & kPageMask;
    const auto record = kFirstRect + (page * kTableStride);
    const auto rects = Section(map, record);
    const auto quads = Section(map, record + 2);
    const auto end = Section(map, page == kPageMask ? kLastQuadEnd : record + kTableStride);
    if (rects > quads || quads > end || end > map.size())
    {
        return false;
    }
    return (word & kQuad) == 0 ? (word & kRectIndex) < (quads - rects) / kRectBytes
                               : (word & kQuadIndex) < (end - quads) / kQuadBytes;
}

bool ValidCells(Bytes original, Bytes edit, std::size_t cells, std::size_t grid,
                std::size_t descriptors)
{
    const auto codes = kMapHeader + (cells * sizeof(std::uint32_t));
    for (std::size_t i = 0; i < cells; ++i)
    {
        if (original[codes + i] != edit[codes + i] && !CellCode(edit[codes + i]))
        {
            return false;
        }
        const auto at = grid + (i * sizeof(std::uint16_t));
        const auto tile = core::endian::ReadLe16(edit.data() + at);
        if (tile != 0 && tile >= descriptors &&
            tile != core::endian::ReadLe16(original.data() + at))
        {
            return false;
        }
    }
    return true;
}

bool ValidTiles(Bytes original, Bytes edit, std::size_t start, std::size_t end)
{
    for (std::size_t at = start; at < end; at += sizeof(std::uint32_t))
    {
        const auto word = core::endian::ReadLe32(edit.data() + at);
        if (word != core::endian::ReadLe32(original.data() + at) && !TileReference(original, word))
        {
            return false;
        }
    }
    return true;
}

bool ValidateBundle(Bytes original, Bytes edit, std::size_t cells)
{
    constexpr std::size_t kCodeField = 0x14;
    constexpr std::size_t kGridField = 0x02;
    constexpr std::size_t kRectField = 0x04;
    constexpr std::size_t kHeightField = 0x2A;
    constexpr std::size_t kWord = sizeof(std::uint32_t);
    const auto aligned = [](std::size_t v) { return (v + kWord - 1) & ~(kWord - 1); };
    const auto codes = kMapHeader + (cells * kWord);
    const auto grid = Section(original, kGridField);
    const auto grid_end = grid + (cells * sizeof(std::uint16_t));
    const auto tiles = aligned(grid_end);
    const auto rects = Section(original, kRectField);
    const auto heights = Section(original, kHeightField);
    if (codes != Section(original, kCodeField) || grid != aligned(codes + cells) || tiles > rects ||
        rects > heights || heights > original.size() ||
        (heights != original.size() && heights + cells != original.size()))
    {
        return false;
    }
    // Only signed corner heights, codes, tile references and optional cell heights are mutable.
    return Same(original, edit, 0, kMapHeader) && Same(original, edit, codes + cells, grid) &&
           Same(original, edit, grid_end, tiles) && Same(original, edit, rects, heights) &&
           ValidCells(original, edit, cells, grid, (rects - tiles) / kWord) &&
           ValidTiles(original, edit, tiles, rects);
}

bool ValidateGrid(Bytes original, Bytes edit, std::size_t cells)
{
    constexpr std::size_t kBytes = 5000;
    if (original.size() != kBytes || cells > 2 * kBytes ||
        !Same(original, edit, (cells + 1) / 2, kBytes))
    {
        return false;
    }
    return cells % 2 == 0 || (original[cells / 2] & kLowNibble) == (edit[cells / 2] & kLowNibble);
}

bool ValidateEncounters(Bytes original, Bytes edit)
{
    constexpr std::size_t kBlock = 0x488;
    constexpr std::size_t kEnemies = 8;
    constexpr std::size_t kRows = 8;
    constexpr std::size_t kStride = kEnemies + 1;
    constexpr std::uint8_t kEmpty = 0xFF;
    if (original.size() != kBlock || !Same(original, edit, kRows * kStride, kBlock))
    {
        return false;
    }
    for (std::size_t row = 0; row < kRows; ++row)
    {
        const auto legal = [](std::uint8_t slot) { return slot < kEnemies || slot == kEmpty; };
        if (!std::ranges::all_of(edit.subspan(row * kStride, kEnemies), legal))
        {
            return false;
        }
    }
    return true;
}

bool ValidSceneTable(Bytes table)
{
    constexpr std::size_t kMaxRecords = 255;
    if (table.size() < kSceneHeader)
    {
        return false;
    }
    const auto count = core::endian::ReadLe32(table.data());
    return count <= kMaxRecords && kSceneHeader + (count * kSceneSize) == table.size();
}

bool HasClut(Bytes scenes, std::uint16_t selector)
{
    constexpr std::size_t kClut = 2;
    for (std::size_t i = kSceneHeader; i < scenes.size(); i += kSceneSize)
    {
        if (core::endian::ReadLe16(scenes.data() + i + kClut) == selector)
        {
            return true;
        }
    }
    return false;
}

bool ValidateScenes(Bytes original, Bytes edit)
{
    constexpr std::size_t kClut = 2;
    constexpr std::size_t kPage = 4;
    constexpr std::size_t kV = 5;
    constexpr std::size_t kMode = 6;
    constexpr std::size_t kScript = 7;
    constexpr std::array<std::uint8_t, 4> kPages = {7, 9, 11, 13};
    constexpr std::uint8_t kMaxMode = 4;
    constexpr std::uint8_t kVStep = 8;
    if (!Same(original, edit, 0, kSceneHeader))
    {
        return false;
    }
    for (std::size_t i = kSceneHeader; i < original.size(); i += kSceneSize)
    {
        const auto row = edit.subspan(i, kSceneSize);
        if (!Same(original, edit, i, i + kClut) || row[kScript] != original[i + kScript] ||
            !std::ranges::contains(kPages, row[kPage]) || row[kV] % kVStep != 0 ||
            row[kMode] == 0 || row[kMode] > kMaxMode ||
            !HasClut(original, core::endian::ReadLe16(row.data() + kClut)))
        {
            return false;
        }
    }
    return true;
}
} // namespace

bool ResolveFieldAsset(psx::IDiscSource& disc, std::string_view path, std::size_t entry,
                       Bytes archive, Bytes replacement, runtime::CheckedAsset& result)
{
    const auto area = AreaNumber(path);
    std::vector<EmiTocEntry> toc;
    if (!area || !ParseEmiToc(archive, toc) || entry >= toc.size())
    {
        return false;
    }
    const auto& row = toc[entry];
    const auto original = DataAt(archive, toc, row.load_arg);
    const auto map = DataAt(archive, toc, kBundle);
    const auto scenes = DataAt(archive, toc, kScenes);
    if (row.type != 0 || row.size == 0 || original.size() != replacement.size() ||
        map.size() < kMapHeader || map[0] == 0 || map[1] == 0 || !ValidSceneTable(scenes))
    {
        return false;
    }
    const auto cells = static_cast<std::size_t>(map[0]) * map[1];
    result = {.offset = row.data_offset, .size = row.size};
    switch (row.load_arg)
    {
    case kBundle:
        return ValidateBundle(original, replacement, cells);
    case kAreaScripts:
        return ValidateFieldAnimations(original, replacement);
    case kScenes:
        return ValidateScenes(original, replacement);
    case kBattleGrid:
        return ValidateGrid(original, replacement, cells);
    case kEncounters:
        return ValidateEncounters(original, replacement);
    case kFieldSetupProgram:
        return ResolveFieldSetup(disc, *area, {map[0], map[1], scenes}, original, replacement,
                                 result);
    default:
        return false;
    }
}

bool ResolveFieldAssetAbi(psx::IDiscSource* disc, const char* path, std::size_t path_len,
                          std::size_t entry, const std::uint8_t* archive, std::size_t archive_size,
                          const std::uint8_t* replacement, std::size_t replacement_size,
                          std::uint32_t* out_offset, std::uint32_t* out_size,
                          bool (*append_native)(void* user, std::uint32_t key,
                                                const std::uint8_t* bytes,
                                                std::size_t size) noexcept,
                          void* native_user) noexcept
{
    if (disc == nullptr || (path_len > 0U && path == nullptr) ||
        (archive_size > 0U && archive == nullptr) ||
        (replacement_size > 0U && replacement == nullptr) || out_offset == nullptr ||
        out_size == nullptr)
    {
        return false;
    }
    runtime::CheckedAsset local{};
    if (!ResolveFieldAsset(*disc,
                           path != nullptr ? std::string_view(path, path_len) : std::string_view{},
                           entry, {archive, archive_size}, {replacement, replacement_size}, local))
    {
        return false;
    }
    *out_offset = local.offset;
    *out_size = local.size;
    for (const psx::NativeAsset& asset : local.native)
    {
        if (append_native == nullptr ||
            !append_native(native_user, asset.key, asset.bytes.data(), asset.bytes.size()))
        {
            return false;
        }
    }
    return true;
}
} // namespace bof3
