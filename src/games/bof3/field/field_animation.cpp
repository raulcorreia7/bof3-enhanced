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
constexpr std::size_t kCellX = 1;
constexpr std::size_t kCellY = 2;
constexpr int kPageExtent = UINT8_MAX + 1;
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

std::size_t FindJoint(Bytes cells, SpriteJoint joint)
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

Bytes DonorPose(Bytes section, const SpriteCompletion& rule)
{
    if (!rule.donor_override.empty())
    {
        return PoseCells(rule.donor_override, 0);
    }
    std::size_t record = 0;
    if (!rule.slot_bytes)
    {
        const auto end = (rule.action + 1U) * kOffsetWord;
        if (section.size() < end || core::endian::ReadLe16(section.data()) < end)
        {
            return {};
        }
        record = core::endian::ReadLe16(section.data() + rule.action * kOffsetWord);
        if (record < end)
        {
            return {};
        }
    }
    if (record + kCounts > section.size() || section[record] <= rule.pose)
    {
        return {};
    }
    const std::size_t table = record + kCounts + kStep * section[record + 1];
    if (table > section.size() || !ValidPoses(section.subspan(table), section[record]))
    {
        return {};
    }
    const auto offset = core::endian::ReadLe16(section.data() + table + rule.pose * kOffsetWord);
    return PoseCells(section, table + offset);
}

struct SpritePose
{
    Bytes active;
    Bytes section;
};

SpritePose ResolvePose(const SpriteCompletion& rule, Bytes scripts, std::uint16_t pose)
{
    std::size_t start = static_cast<std::size_t>(rule.section) * rule.slot_bytes;
    std::size_t end = start + rule.slot_bytes;
    if (!rule.slot_bytes)
    {
        const auto entry = rule.section * kDirectoryWord;
        const auto header = entry + 2 * kDirectoryWord;
        if (scripts.size() < header || core::endian::ReadLe32(scripts.data()) < header)
        {
            return {};
        }
        start = core::endian::ReadLe32(scripts.data() + entry);
        end = core::endian::ReadLe32(scripts.data() + entry + kDirectoryWord);
        if (start < header)
        {
            return {};
        }
    }
    if (start > pose || end <= pose || end > scripts.size())
    {
        return {};
    }
    const Bytes section = scripts.subspan(start, end - start);
    return {PoseCells(section, pose - start), section};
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

// A pose is submitted once at its stable joint. Other joints may already be
// outside the original viewport and have no corresponding GPU packet.
std::size_t CompleteContours(std::span<const SpriteContour> contours, Bytes active,
                             std::span<psx::SpriteCell> cells, std::uint8_t suppress_sides)
{
    const auto origin = FindJoint(active, contours.front().parent);
    if (origin == active.size())
    {
        return 0;
    }
    const auto relative = [active, origin](std::size_t at, std::size_t axis)
    {
        return static_cast<std::int8_t>(active[at + axis]) -
               static_cast<std::int8_t>(active[origin + axis]);
    };
    std::size_t count = 0;
    for (const auto& outline : contours)
    {
        if (outline.side != 0U && (suppress_sides & outline.side) != 0U)
        {
            continue;
        }
        const auto at = FindJoint(active, outline.parent);
        if (at == active.size() ||
            (outline.unless_present && FindJoint(active, *outline.unless_present) != active.size()))
        {
            continue;
        }
        for (auto part : outline.cells)
        {
            if (!part.w || !part.h || part.u + part.w > kPageExtent ||
                part.v + part.h > kPageExtent)
            {
                return 0;
            }
            TrimOverlap(part, active, at);
            if (part.h)
            {
                if (count == cells.size())
                {
                    return 0;
                }
                part.x = static_cast<std::int16_t>(part.x + relative(at, kCellX));
                part.y = static_cast<std::int16_t>(part.y + relative(at, kCellY));
                cells[count++] = part;
            }
        }
    }
    return count;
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

std::size_t CompleteSpritePose(const SpriteCompletion& rule, Bytes scripts, std::uint16_t pose,
                               const psx::SpriteCell& parent, std::span<psx::SpriteCell> cells,
                               std::uint8_t suppress_sides) noexcept
{
    const auto matches = [&](const auto& group)
    {
        const auto key = group.parent;
        return key.u == parent.u && key.v == parent.v && Width(key.size) == parent.w &&
               Height(key.size) == parent.h;
    };
    if (!rule.contours.empty() && matches(rule.contours.front()))
    {
        const auto active = ResolvePose(rule, scripts, pose).active;
        return CompleteContours(rule.contours, active, cells, suppress_sides);
    }
    const auto joint = std::ranges::find_if(rule.groups, matches);
    if (joint == rule.groups.end())
    {
        return 0;
    }
    const auto [active, section] = ResolvePose(rule, scripts, pose);
    const auto at = FindJoint(active, joint->parent);
    if (at == active.size())
    {
        return 0;
    }
    const auto donor = DonorPose(section, rule);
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
        if (size >= kSizeCount || donor[i + 3] + Width(size) > kPageExtent ||
            donor[i + 4] + Height(size) > kPageExtent)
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
