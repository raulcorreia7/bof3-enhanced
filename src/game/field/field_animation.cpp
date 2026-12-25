#include "game/field/field_assets.h"

#include "base/math/endian.h"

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
            core::ReadLe16(table.data() + (frame * kOffsetWord)) != cursor)
        {
            return false;
        }
        cursor += 1 + (kCell * table[cursor]);
    }
    return cursor <= table.size();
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
    const auto offsets = static_cast<std::size_t>(core::ReadLe16(source.data()));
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
        const auto next = static_cast<std::size_t>(core::ReadLe16(source.data() + at));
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

bool ValidateFieldAnimations(Bytes original, Bytes replacement)
{
    constexpr std::size_t kArenaBytes = 0x10000;
    if (original.size() != replacement.size() || original.size() < kDirectoryWord ||
        original.size() > kArenaBytes)
    {
        return false;
    }
    const auto directory = static_cast<std::size_t>(core::ReadLe32(original.data()));
    if (directory < kDirectoryWord || directory % kDirectoryWord != 0 ||
        directory > original.size() ||
        !std::ranges::equal(original.first(directory), replacement.first(directory)))
    {
        return false;
    }
    auto first = directory;
    for (auto at = kDirectoryWord; at < directory; at += kDirectoryWord)
    {
        const auto next = static_cast<std::size_t>(core::ReadLe32(original.data() + at));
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
