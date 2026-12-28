#include "compat/psx/cdrom/disc.h"
#include "engine/core/math/endian.h"
#include "games/bof3/field/field_assets.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace bof3
{
namespace
{
using Bytes = std::span<const std::uint8_t>;

constexpr std::uint32_t kAreaLoads = 0x8017F974U;
constexpr std::uint32_t kFirstAreaModule = 52;
constexpr std::uint8_t kEnd = 0xFF;
constexpr std::uint8_t kBranch = 0xF0;
constexpr unsigned kTypeShift = 4;
constexpr std::size_t kHalfPair = 4;

struct Record
{
    std::uint8_t size;
    std::uint8_t position;
    bool scene;
    bool facing;
};

// s_ScriptOpcodeLengths and the coordinate offsets in Area_RunSetupRecord's handlers.
// Position zero denotes a record with no movable actor.
constexpr std::array<Record, 15> kActors = {{
    {17, 6, true, true},
    {16, 6, true, true},
    {19, 6, true, true},
    {18, 6, true, true},
    {17, 6, true, true},
    {18, 5, true, true},
    {16, 4, false, true},
    {17, 5, true, true},
    {12, 4, true, true},
    {13, 4, true, true},
    {14, 1, false, true},
    {14, 1, false, true},
    {2, 0, false, false},
    {4, 0, false, false},
    {7, 2, false, false},
}};
// Branch tests, switch labels and delimiters are entirely immutable.
constexpr std::array<std::uint8_t, 16> kControlSize = {3, 3, 0, 0, 2, 1, 2, 1,
                                                       1, 2, 1, 0, 0, 1, 1, 1};

struct Stream
{
    std::size_t start;
    std::size_t limit;
};

// Two sectors supply the executable header and the g_AreaLoads word. Even a
// 200-area pack need not read the entire executable for every placement edit.
std::optional<std::uint32_t> AreaLoad(psx::IDiscSource& disc, std::uint32_t area)
{
    constexpr auto kMagic = std::string_view("PS-X EXE");
    constexpr std::size_t kAddress = 0x18;
    const auto file = disc.Find("SLUS_004.22");
    if (!file || file->size < psx::kSectorSize)
    {
        return {};
    }
    std::array<std::uint8_t, psx::kRawSectorSize> scratch{};
    const auto header = disc.SectorView(file->lba, scratch);
    if (header.size() < psx::kSectorDataOffset + psx::kSectorSize ||
        !std::ranges::equal(kMagic, header.subspan(psx::kSectorDataOffset, kMagic.size())))
    {
        return {};
    }
    const auto base = core::endian::ReadLe32(header.data() + psx::kSectorDataOffset + kAddress);
    if (base > kAreaLoads)
    {
        return {};
    }
    const auto at = psx::kSectorSize + (kAreaLoads - base) + (area * sizeof(std::uint32_t));
    const auto sector = at / psx::kSectorSize;
    if (at > file->size - sizeof(std::uint32_t) || at % sizeof(std::uint32_t) != 0 ||
        sector > std::numeric_limits<std::uint32_t>::max() - file->lba)
    {
        return {};
    }
    const auto row = disc.SectorView(file->lba + static_cast<std::uint32_t>(sector), scratch);
    return core::endian::TryReadLe32(row, psx::kSectorDataOffset + (at % psx::kSectorSize));
}

std::optional<Stream> SetupRegion(psx::IDiscSource& disc, std::uint32_t area, Bytes program)
{
    if (core::endian::TryReadLe32(program) != kFirstAreaModule + area)
    {
        return {};
    }
    const auto load = AreaLoad(disc, area).value_or(0) - kFieldSetupProgram;
    const auto setup = core::endian::TryReadLe32(program, load).value_or(0) - kFieldSetupProgram;
    constexpr auto kWord = sizeof(std::uint32_t);
    if (load >= program.size() || setup < kWord || setup >= load || setup % kWord != 0)
    {
        return {};
    }
    return Stream{setup, load};
}

std::optional<std::uint8_t> SceneSection(Bytes table, std::uint16_t id)
{
    constexpr std::size_t kHeader = 4;
    constexpr std::size_t kSceneBytes = 8;
    constexpr std::size_t kSection = 7;
    for (std::size_t at = kHeader; at + kSceneBytes <= table.size(); at += kSceneBytes)
    {
        if (core::endian::ReadLe16(table.data() + at) == id)
        {
            return table[at + kSection];
        }
    }
    return {};
}

// The actor's original script indices must address the same section after a skin change.
bool CompatibleScene(Bytes table, Bytes before, Bytes after)
{
    const auto source = core::endian::ReadBe16(before.data() + 1);
    const auto target = core::endian::ReadBe16(after.data() + 1);
    if (source == target)
    {
        return true;
    }
    const auto old_section = SceneSection(table, source);
    return old_section && old_section == SceneSection(table, target);
}

bool ValidAxis(Bytes before, Bytes after, std::uint8_t extent)
{
    // A blocker on a half cell also marks the adjacent cell. Keep a nonzero
    // retail half flag byte-for-byte until the actor crosses to a whole cell.
    const auto last = after[1] + static_cast<unsigned>(after[0] != 0);
    return last < extent &&
           (after[0] == before[0] || after[0] == static_cast<unsigned>(before[0] == 0));
}

bool ValidPosition(FieldMap map, Bytes before, Bytes after)
{
    return std::ranges::equal(before, after) ||
           (ValidAxis(before.first(2), after.first(2), map.width) &&
            ValidAxis(before.last(2), after.last(2), map.height));
}

bool ValidActor(FieldMap map, Record actor, Bytes before, Bytes after)
{
    constexpr std::uint8_t kFacingMask = 0x0F;
    constexpr std::uint8_t kFacings = 8;
    constexpr std::size_t kSceneEnd = 3;
    if (!actor.position)
    {
        return std::ranges::equal(before, after);
    }
    if (before[0] != after[0] && (!actor.facing || (after[0] & kBranch) != (before[0] & kBranch) ||
                                  (after[0] & kFacingMask) >= kFacings))
    {
        return false;
    }
    if (actor.scene && !CompatibleScene(map.scenes, before, after))
    {
        return false;
    }
    const auto pos = actor.position;
    const auto start = actor.scene ? kSceneEnd : 1;
    return std::ranges::equal(before.subspan(start, pos - start),
                              after.subspan(start, pos - start)) &&
           ValidPosition(map, before.subspan(pos, kHalfPair), after.subspan(pos, kHalfPair)) &&
           std::ranges::equal(before.subspan(pos + kHalfPair), after.subspan(pos + kHalfPair));
}

std::optional<std::size_t> RecordSize(FieldMap map, Bytes before, Bytes after)
{
    const auto op = before.front();
    const auto type = static_cast<std::size_t>(op >> kTypeShift);
    const auto size =
        op < kBranch ? kActors[type].size : kControlSize[static_cast<std::size_t>(op - kBranch)];
    if (size == 0 || size > before.size())
    {
        return {};
    }
    const bool valid = op < kBranch
                           ? ValidActor(map, kActors[type], before.first(size), after.first(size))
                           : std::ranges::equal(before.first(size), after.first(size));
    return valid ? std::optional<std::size_t>(size) : std::nullopt;
}

// GameLocale is a twelve-byte record. Keep the trigger, span, orientation, padding
// and every conditional choice intact. A destination includes its entry flags.
constexpr std::size_t kTarget = 2;
constexpr std::size_t kTargetX = 4;
constexpr std::size_t kTargetY = 6;
constexpr std::size_t kOrientation = 8;
constexpr std::size_t kSpan = 9;
constexpr std::size_t kFacing = 10;

bool UsableExit(FieldMap map, std::uint32_t area, Bytes row)
{
    constexpr auto kHalfMask = 0x7FU;
    constexpr auto kFractionBits = 8;
    constexpr auto kDirectionMask = 0x0FU;
    constexpr auto kFacings = 8;
    const auto target = core::endian::ReadLe16(row.data() + kTarget);
    const auto x = core::endian::ReadLe16(row.data() + kTargetX);
    const auto y = core::endian::ReadLe16(row.data() + kTargetY);
    const auto width = row[kOrientation] == 0 ? row[kSpan] : 1;
    const auto height = row[kOrientation] == 1 ? row[kSpan] : 1;
    if (row[kOrientation] > 1 || row[kSpan] == 0 || row[0] + width > map.width ||
        row[1] + height > map.height || target >= kFieldAreas ||
        (row[kFacing] & kDirectionMask) >= kFacings || ((x | y) & kHalfMask) != 0)
    {
        return false;
    }
    // A cross-area destination must be an exact copy of a retail tuple. For a
    // local target we can also check it against this archive's map dimensions.
    return target != area ||
           (x <= ((map.width - 1) << kFractionBits) && y <= ((map.height - 1) << kFractionBits));
}

bool RetailDestination(FieldMap map, std::uint32_t area, Bytes exits, Bytes edit)
{
    while (!exits.empty())
    {
        const auto donor = exits.first(kFieldExitBytes);
        if (donor[kFacing] == edit[kFacing] &&
            std::ranges::equal(donor.subspan(kTarget, kOrientation - kTarget),
                               edit.subspan(kTarget, kOrientation - kTarget)) &&
            UsableExit(map, area, donor))
        {
            return true;
        }
        exits = exits.subspan(kFieldExitBytes);
    }
    return false;
}

bool ValidExitRows(FieldMap map, std::uint32_t area, Bytes exits, Bytes edit)
{
    for (std::size_t i = 0; i < exits.size(); i += kFieldExitBytes)
    {
        const auto source = exits.subspan(i, kFieldExitBytes);
        const auto row = edit.subspan(i, kFieldExitBytes);
        if (std::ranges::equal(source, row))
        {
            continue;
        }
        if (!UsableExit(map, area, source) ||
            !std::ranges::equal(source.first(kTarget), row.first(kTarget)) ||
            source[kOrientation] != row[kOrientation] || source[kSpan] != row[kSpan] ||
            source.back() != row.back() || !RetailDestination(map, area, exits, row))
        {
            return false;
        }
    }
    return true;
}

bool ResolveExits(FieldMap map, std::uint32_t area, Stream stream, Bytes original, Bytes edit,
                  runtime::CheckedAsset& result)
{
    constexpr std::size_t kExitTable = 0x20;
    constexpr std::size_t kLastExit = 0x30;
    const auto before = original.first(stream.start);
    const auto after = edit.first(stream.start);
    if (std::ranges::equal(before, after))
    {
        return true;
    }
    if (stream.limit + kLastExit >= original.size())
    {
        return false;
    }
    const auto table =
        core::endian::ReadLe32(original.data() + stream.limit + kExitTable) - kFieldSetupProgram;
    const auto bytes = (original[stream.limit + kLastExit] + 1U) * kFieldExitBytes;
    constexpr auto kWord = sizeof(std::uint32_t);
    // Eight retail pointers are null and three alias the setup stream.
    if (table < kWord || table % kWord != 0 || table > before.size() ||
        bytes > before.size() - table ||
        !std::ranges::equal(before.first(table), after.first(table)) ||
        !std::ranges::equal(before.subspan(table + bytes), after.subspan(table + bytes)) ||
        !ValidExitRows(map, area, before.subspan(table, bytes), after.subspan(table, bytes)))
    {
        return false;
    }
    result.native.push_back({kFieldAreas + area, after.subspan(table, bytes)});
    return true;
}

} // namespace

BattleEntries FieldBattleEntries(psx::IDiscSource& disc, std::uint32_t area, Bytes program)
{
    const auto stream = SetupRegion(disc, area, program);
    if (!stream || area >= kFieldAreas)
    {
        return {};
    }
    Bytes bytes = program.subspan(stream->start, stream->limit - stream->start);
    for (const auto& asset : disc.NativeAssets())
    {
        if (asset.key == area)
        {
            bytes = asset.bytes;
            break;
        }
    }

    // Story branches can contain other casts or a second copy of the same role.
    // Inspect only record boundaries. Executing a branch would alter the save.
    constexpr std::size_t kBattleActor = 7;
    BattleEntries result{};
    while (!bytes.empty() && bytes.front() != kEnd)
    {
        const auto size = RecordSize({}, bytes, bytes);
        if (!size)
        {
            return {};
        }
        const auto record = bytes.first(*size);
        if (record.front() >> kTypeShift == kBattleActor && record.back() < result.size())
        {
            auto& target = result[record.back()];
            const auto pos = kActors[kBattleActor].position;
            const auto axis = [](Bytes pair)
            { return static_cast<std::uint16_t>(pair[1] * 2U + (pair[0] != 0)); };
            target = {core::endian::ReadBe16(record.data() + 1), axis(record.subspan(pos)),
                      axis(record.subspan(pos + 2))};
        }
        bytes = bytes.subspan(*size);
    }
    return bytes.empty() ? BattleEntries{} : result;
}

bool ResolveFieldSetup(psx::IDiscSource& disc, std::uint32_t area, FieldMap map, Bytes original,
                       Bytes replacement, runtime::CheckedAsset& result)
{
    const auto stream = SetupRegion(disc, area, original);
    if (!stream || replacement.size() != original.size())
    {
        return false;
    }
    auto at = stream->start;
    while (at < stream->limit && original[at] != kEnd)
    {
        const auto length = RecordSize(map, original.subspan(at, stream->limit - at),
                                       replacement.subspan(at, stream->limit - at));
        if (!length)
        {
            return false;
        }
        at += *length;
    }
    if (at == stream->limit || !std::ranges::equal(original.subspan(at), replacement.subspan(at)))
    {
        return false;
    }
    if (!ResolveExits(map, area, *stream, original, replacement, result))
    {
        return false;
    }
    const auto size = at - stream->start + 1;
    const auto setup = replacement.subspan(stream->start, size);
    if (!std::ranges::equal(original.subspan(stream->start, size), setup))
    {
        result.native.push_back({area, setup});
    }
    return true;
}
} // namespace bof3
