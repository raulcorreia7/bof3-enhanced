#include "games/bof3/text/text_table.h"

#include "engine/core/math/endian.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
TextTable BuildSlots(std::vector<std::pair<std::size_t, std::size_t>>& starts, std::size_t size)
{
    std::ranges::sort(starts);
    TextTable slots(starts.size());
    for (std::size_t begin = 0; begin < starts.size();)
    {
        const auto [offset, first] = starts[begin];
        auto end = begin + 1;
        while (end < starts.size() && starts[end].first == offset)
        {
            ++end;
        }
        const auto stop = end == starts.size() ? size : starts[end].first;
        while (begin < end)
        {
            slots[starts[begin].second] = {offset, stop - offset, first};
            ++begin;
        }
    }
    return slots;
}

}

std::optional<TextTable> IndexMessages(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 2)
    {
        return std::nullopt;
    }
    const std::size_t header = core::endian::ReadLe16(bytes.data());
    if (header < 2 || header % 2 != 0 || header > bytes.size())
    {
        return std::nullopt;
    }
    std::vector<std::pair<std::size_t, std::size_t>> starts;
    starts.reserve(header / 2);
    for (std::size_t pos = 0; pos < header; pos += 2)
    {
        const auto offset = core::endian::ReadLe16(bytes.data() + pos);
        if (offset < header || offset > bytes.size())
        {
            return std::nullopt;
        }
        starts.emplace_back(offset, pos / 2);
    }
    return BuildSlots(starts, bytes.size());
}

std::optional<std::vector<TextTable>> IndexResources(std::span<const std::uint8_t> bytes)
{
    constexpr std::size_t kHeader = 8;
    if (bytes.size() < kHeader || core::endian::ReadLe32(bytes.data()) != kHeader)
    {
        return std::nullopt;
    }
    const std::size_t split = core::endian::ReadLe32(bytes.data() + sizeof(std::uint32_t));
    if (split <= kHeader || split >= bytes.size() || split % sizeof(std::uint32_t) != 0)
    {
        return std::nullopt;
    }
    std::vector<TextTable> groups;
    for (const auto& [start, stop] : {std::pair{kHeader, split}, std::pair{split, bytes.size()}})
    {
        auto table = IndexMessages(bytes.subspan(start, stop - start));
        if (!table)
        {
            return std::nullopt;
        }
        for (auto& slot : *table)
        {
            slot.offset += start;
        }
        groups.push_back(std::move(*table));
    }
    return groups;
}
}
