#include "compat/psx/gpu/video.h"
#include "engine/core/math/endian.h"
#include "games/bof3/field/field_assets.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace bof3
{
namespace
{
using Bytes = std::span<const std::uint8_t>;

constexpr std::size_t kDirectoryWord = sizeof(std::uint32_t);
constexpr std::size_t kOffsetWord = sizeof(std::uint16_t);
constexpr std::size_t kCounts = 2;
constexpr std::size_t kStep = 2;
constexpr std::size_t kCell = 5;
constexpr std::uint8_t kJump = 0x80;

bool ValidPoses(Bytes table, std::size_t count)
{
    auto cursor = count * kOffsetWord;
    if (cursor > table.size())
    {
        return false;
    }
    for (std::size_t frame = 0; frame < count; ++frame)
    {
        if (cursor >= table.size() ||
            core::endian::ReadLe16(table.data() + (frame * kOffsetWord)) != cursor)
        {
            return false;
        }
        cursor += 1 + (kCell * table[cursor]);
    }
    return cursor <= table.size();
}

// The folded pose contains the complete membranes. Extended poses omit groups
// whose local coordinates exceed a signed byte or the original camera window.
struct Joint
{
    std::uint8_t u;
    std::uint8_t v;
    std::uint8_t size;
};

struct Wing
{
    Joint parent;
    Joint first;
};

constexpr std::array kWings{
    Wing{{160, 216, 5}, {152, 200, 4}}, // crest
    Wing{{8, 224, 1}, {0, 200, 1}}, // outstretched wing
    Wing{{64, 200, 14}, {0, 200, 1}}, // raised wing without its outer joint
    Wing{{64, 232, 6}, {32, 232, 7}}, // lower edge
};

constexpr std::size_t kCellUnit = 8;
constexpr std::size_t kSizesPerRow = 4;
constexpr std::size_t kSizeCount = kSizesPerRow * kSizesPerRow;

constexpr std::uint8_t Width(std::uint8_t size)
{
    return static_cast<std::uint8_t>(kCellUnit * (1 + size % kSizesPerRow));
}

constexpr std::uint8_t Height(std::uint8_t size)
{
    return static_cast<std::uint8_t>(kCellUnit * (1 + size / kSizesPerRow));
}

Bytes PoseCells(Bytes bytes, std::size_t at)
{
    if (at >= bytes.size() || kCell * bytes[at] > bytes.size() - at - 1)
    {
        return {};
    }
    return bytes.subspan(at + 1, kCell * bytes[at]);
}

std::size_t FindJoint(Bytes cells, Joint joint)
{
    for (std::size_t i = 0; i < cells.size(); i += kCell)
    {
        if (cells[i] == joint.size && cells[i + 3] == joint.u && cells[i + 4] == joint.v)
        {
            return i;
        }
    }
    return cells.size();
}

// Section zero contains the transformed actor. Action two, pose five is
// the first complete wing in the animation bank mounted for this area.
Bytes FoldedWings(Bytes section)
{
    constexpr std::size_t kAction = 2;
    constexpr std::size_t kPose = 5;
    constexpr std::size_t kEnd = (kAction + 1) * kOffsetWord;
    if (section.size() < kEnd || core::endian::ReadLe16(section.data()) < kEnd)
    {
        return {};
    }
    const std::size_t record = core::endian::ReadLe16(section.data() + kAction * kOffsetWord);
    if (record < kEnd || record + kCounts > section.size() || section[record] <= kPose)
    {
        return {};
    }
    const std::size_t table = record + kCounts + kStep * section[record + 1];
    if (table > section.size() || !ValidPoses(section.subspan(table), section[record]))
    {
        return {};
    }
    const auto offset = core::endian::ReadLe16(section.data() + table + kPose * kOffsetWord);
    return PoseCells(section, table + offset);
}

// Several authored pieces overlap identical texels in the folded pose. Trim shared
// rows at an open joint so a translucent wing cannot blend its leading edge twice.
void TrimOverlap(psx::SpriteCell& cell, Bytes active, std::size_t parent)
{
    const int x = static_cast<std::int8_t>(active[parent + 1]) + cell.x;
    const int y = static_cast<std::int8_t>(active[parent + 2]) + cell.y;
    for (std::size_t i = 0; i < active.size(); i += kCell)
    {
        if (active[i + 3] != cell.u || active[i] >= kSizeCount || Width(active[i]) < cell.w ||
            static_cast<std::int8_t>(active[i + 1]) != x)
        {
            continue;
        }
        const int rows = active[i + 4] - cell.v;
        if (rows >= 0 && rows < cell.h && rows + Height(active[i]) >= cell.h &&
            static_cast<std::int8_t>(active[i + 2]) == y + rows)
        {
            cell.h = static_cast<std::uint8_t>(rows);
        }
    }
}

bool ValidateRecord(Bytes source, Bytes edit)
{
    if (std::ranges::equal(source, edit))
    {
        return true;
    }
    if (source.size() < kCounts || source[0] == 0 || source[1] == 0 ||
        !std::ranges::equal(source.first(kCounts), edit.first(kCounts)))
    {
        return false;
    }
    const auto poses = source[0];
    const auto table = kCounts + (kStep * source[1]);
    if (table > source.size() || !std::ranges::equal(source.subspan(table), edit.subspan(table)) ||
        !ValidPoses(source.subspan(table), poses))
    {
        return false;
    }
    // Script_AnimStepLoop follows a jump before staging. Some unmodified
    // retail steps also select an empty list past the declared pose offsets.
    for (auto at = kCounts; at < table; at += kStep)
    {
        if ((source[at] != edit[at] || source[at + 1] != edit[at + 1]) &&
            (source[at] >= kJump || edit[at] >= kJump || source[at + 1] >= poses ||
             edit[at + 1] >= poses))
        {
            return false;
        }
    }
    return true;
}

bool ValidateSection(Bytes source, Bytes edit)
{
    if (source.size() < kOffsetWord)
    {
        return false;
    }
    const auto offsets = static_cast<std::size_t>(core::endian::ReadLe16(source.data()));
    if (offsets == 0 || offsets % kOffsetWord != 0 || offsets > source.size() ||
        !std::ranges::equal(source.first(offsets), edit.first(offsets)))
    {
        return false;
    }
    // Several script slots can share a record. Only first occurrences
    // delimit successive records, in order, within this section.
    std::vector<std::uint8_t> seen(source.size() + 1, 0);
    seen[offsets] = 1;
    auto first = offsets;
    for (auto at = kOffsetWord; at < offsets; at += kOffsetWord)
    {
        const auto next = static_cast<std::size_t>(core::endian::ReadLe16(source.data() + at));
        if (next > source.size())
        {
            return false;
        }
        if (seen[next] != 0)
        {
            continue;
        }
        if (next <= first ||
            !ValidateRecord(source.subspan(first, next - first), edit.subspan(first, next - first)))
        {
            return false;
        }
        seen[next] = 1;
        first = next;
    }
    return ValidateRecord(source.subspan(first), edit.subspan(first));
}
} // namespace

psx::SpriteEdges SharedSpriteEdges(const psx::SpriteCell& cell, std::int32_t scale_x,
                                   std::int32_t scale_y, bool mirror) noexcept
{
    // Area_RoundSpriteCoordinate rounds upward for a positive scale and
    // downward for a negative scale. Quantizing the far edge relative to the
    // same origin as its neighbour keeps transparent joins single-covered.
    const auto adjust = [](int start, int span, std::int32_t scale)
    {
        constexpr unsigned kFractionBits = 16U;
        constexpr auto kRemainder = (1LL << kFractionBits) - 1;
        const auto bias = scale >= 0 ? kRemainder : 0;
        const auto edge = [=](int value)
        { return (static_cast<std::int64_t>(value) * scale + bias) >> kFractionBits; };
        return static_cast<std::int8_t>(edge(start + span) - edge(start) - edge(span));
    };
    const auto dx = adjust(cell.x, cell.w, scale_x);
    psx::SpriteEdges edges{.bottom = adjust(cell.y, cell.h, scale_y)};
    if (mirror)
    {
        edges.left = static_cast<std::int8_t>(-dx);
    }
    else
    {
        edges.right = dx;
    }
    return edges;
}

std::size_t CompleteFieldPose(Bytes scripts, std::uint16_t pose, const psx::SpriteCell& parent,
                              std::span<psx::SpriteCell> cells) noexcept
{
    const auto joint = std::ranges::find_if(kWings,
                                            [&](const Wing& wing)
                                            {
                                                const auto key = wing.parent;
                                                return key.u == parent.u && key.v == parent.v &&
                                                       Width(key.size) == parent.w &&
                                                       Height(key.size) == parent.h;
                                            });
    if (joint == kWings.end() || scripts.size() < 2 * kDirectoryWord)
    {
        return 0;
    }
    const std::size_t start = core::endian::ReadLe32(scripts.data());
    const std::size_t end = core::endian::ReadLe32(scripts.data() + kDirectoryWord);
    if (start < 2 * kDirectoryWord || start > pose || end <= pose || end > scripts.size())
    {
        return 0;
    }
    const Bytes section = scripts.subspan(start, end - start);
    const Bytes active = PoseCells(section, pose - start);
    const auto at = FindJoint(active, joint->parent);
    if (at == active.size())
    {
        return 0;
    }
    const auto donor = FoldedWings(section);
    const auto root = FindJoint(donor, joint->parent);
    const auto first = FindJoint(donor, joint->first);
    if (root == donor.size() || first >= root || (root - first) / kCell > cells.size())
    {
        return 0;
    }
    // A group is absent only when its adjacent joint is missing. In the half-open
    // pose the outer joint already owns the extension, so never paint it twice.
    if (FindJoint(active, {donor[root - kCell + 3], donor[root - kCell + 4],
                           donor[root - kCell]}) != active.size())
    {
        return 0;
    }
    std::size_t count = 0;
    for (std::size_t i = root; i > first;)
    {
        i -= kCell;
        const auto size = donor[i];
        if (size >= kSizeCount || donor[i + 3] + Width(size) > 256 ||
            donor[i + 4] + Height(size) > 256)
        {
            return 0;
        }
        // The ordering table draws the cell list in reverse.
        psx::SpriteCell cell{
            .x = static_cast<std::int16_t>(static_cast<std::int8_t>(donor[i + 1]) -
                                           static_cast<std::int8_t>(donor[root + 1])),
            .y = static_cast<std::int16_t>(static_cast<std::int8_t>(donor[i + 2]) -
                                           static_cast<std::int8_t>(donor[root + 2])),
            .u = donor[i + 3],
            .v = donor[i + 4],
            .w = Width(size),
            .h = Height(size),
        };
        TrimOverlap(cell, active, at);
        if (cell.h != 0)
        {
            cells[count++] = cell;
        }
    }
    return count;
}

bool ValidateFieldAnimations(Bytes original, Bytes replacement)
{
    constexpr std::size_t kArenaBytes = 0x10000;
    if (original.size() != replacement.size() || original.size() < kDirectoryWord ||
        original.size() > kArenaBytes)
    {
        return false;
    }
    const auto directory = static_cast<std::size_t>(core::endian::ReadLe32(original.data()));
    if (directory < kDirectoryWord || directory % kDirectoryWord != 0 ||
        directory > original.size() ||
        !std::ranges::equal(original.first(directory), replacement.first(directory)))
    {
        return false;
    }
    auto first = directory;
    for (auto at = kDirectoryWord; at < directory; at += kDirectoryWord)
    {
        const auto next = static_cast<std::size_t>(core::endian::ReadLe32(original.data() + at));
        if (next <= first || next >= original.size() ||
            !ValidateSection(original.subspan(first, next - first),
                             replacement.subspan(first, next - first)))
        {
            return false;
        }
        first = next;
    }
    return ValidateSection(original.subspan(first), replacement.subspan(first));
}
} // namespace bof3
